#include "config.hpp"
#include "engine.hpp"
#include "util.hpp"

#include <crmnl/ui/notify.hpp>
#include <crmnl/ui/shell.hpp>
#include <crmnl/ui/theme.hpp>
#include <crmnl/ui/widgets.hpp>

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

static const char* WINDOW_NAME = "crmnl-backup";

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static IDXGISwapChain* g_sc;
static ID3D11RenderTargetView* g_rtv;
static HWND g_hwnd;
static UINT g_resize_w, g_resize_h;
static const int APP_MIN_W = 720, APP_MIN_H = 480;

static Config g_cfg;
static fs::path g_cfg_path;
static fs::path g_base;
static bool g_dirty = false;
static double g_dirty_at = 0.0;
static int g_sel = 0;
static std::vector<bool> g_avail;
static double g_avail_at = -100.0;
static bool g_edit_open = false;
static bool g_log_open = false;
static std::vector<engine::LogLine> g_log;
static size_t g_log_n = 0;
static bool g_log_new = false;
static engine::Phase g_last_phase = engine::Phase::Idle;

static Config g_opened;
static std::string g_opened_path;
static std::unique_ptr<bool[]> g_pick;
static size_t g_pick_n = 0;

static void create_rtv()
{
    ID3D11Texture2D* bb = nullptr;
    g_sc->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb)
    {
        g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
        bb->Release();
    }
}

static void destroy_rtv()
{
    if (g_rtv) g_rtv->Release();
    g_rtv = nullptr;
}

static void destroy_device()
{
    if (g_rtv) g_rtv->Release();
    if (g_sc) g_sc->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    g_rtv = nullptr;
    g_sc = nullptr;
    g_ctx = nullptr;
    g_dev = nullptr;
}

static bool create_device(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_sc,
                                               &g_dev, &got, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_sc, &g_dev,
                                           &got, &g_ctx);
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return true;
    switch (m)
    {
    case WM_NCCALCSIZE:
        if (w)
        {
            if (IsZoomed(h))
            {
                auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(l);
                const int fx = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                const int fy = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                p->rgrc[0].left += fx;
                p->rgrc[0].right -= fx;
                p->rgrc[0].top += fy;
                p->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
    {
        if (IsZoomed(h)) return HTCLIENT;
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &pt);
        RECT rc;
        GetClientRect(h, &rc);
        const int b = 6, c = 20;
        const bool left = pt.x < b, right = pt.x >= rc.right - b, top = pt.y < b, bottom = pt.y >= rc.bottom - b;
        if (pt.x >= rc.right - c && pt.y >= rc.bottom - c) return HTBOTTOMRIGHT;
        if ((left || bottom) && pt.x < c && pt.y >= rc.bottom - c) return HTBOTTOMLEFT;
        if ((left || top) && pt.x < c && pt.y < c) return HTTOPLEFT;
        if ((right || top) && pt.x >= rc.right - c && pt.y < c) return HTTOPRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        return HTCLIENT;
    }
    case WM_NCACTIVATE:
        return DefWindowProcW(h, m, w, -1);
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO:
    {
        auto* mm = reinterpret_cast<MINMAXINFO*>(l);
        mm->ptMinTrackSize.x = APP_MIN_W;
        mm->ptMinTrackSize.y = APP_MIN_H;
        return 0;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED)
        {
            g_resize_w = LOWORD(l);
            g_resize_h = HIWORD(l);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void mark()
{
    g_dirty = true;
    g_dirty_at = ImGui::GetTime();
    g_avail_at = -100.0;
}

static void autosave()
{
    if (!g_dirty || engine::running() || ImGui::GetTime() - g_dirty_at < 0.6) return;
    if (save_config(g_cfg_path, g_cfg)) g_dirty = false;
    else
    {
        g_dirty_at = ImGui::GetTime() + 5.0;
        crmnl::notify::push(crmnl::notify::Type::Error, "couldn't save settings");
    }
}

static void refresh_avail()
{
    if (ImGui::GetTime() - g_avail_at < 3.0 && g_avail.size() == g_cfg.sections.size()) return;
    g_avail_at = ImGui::GetTime();
    g_avail.assign(g_cfg.sections.size(), true);
    std::error_code ec;
    for (size_t i = 0; i < g_cfg.sections.size(); i++)
    {
        const Section& s = g_cfg.sections[i];
        if (!s.src.empty()) g_avail[i] = fs::exists(engine::restore_target(s, g_base), ec);
    }
}

static std::string unique_name(std::string base)
{
    for (auto& ch : base)
        if (ch == '[' || ch == ']') ch = '_';
    if (base.empty()) base = "folder";
    std::string n = base;
    for (int i = 2;; i++)
    {
        bool taken = false;
        for (auto& sec : g_cfg.sections)
            if (sec.name == n) taken = true;
        if (!taken) return n;
        n = base + " " + std::to_string(i);
    }
}

static void add_source(const std::string& path)
{
    if (path.empty()) return;
    Section s;
    s.name = unique_name(util::narrow(fs::path(util::widen(path)).filename().wstring()));
    s.src = util::portable(path);
    g_cfg.sections.push_back(s);
    g_sel = 1 << 30;
    mark();
}

static void reset_log()
{
    engine::clear_log();
    g_log.clear();
    g_log_n = 0;
}

static bool edit(const char* label, std::string& s, const char* hint, float width = 0.f)
{
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", s.c_str());
    bool changed = width > 0.f ? crmnl::ui::input_text_ex(label, buf, sizeof(buf), hint, nullptr, width)
                               : crmnl::ui::input_text(label, buf, sizeof(buf), hint);
    if (changed)
    {
        s = buf;
        mark();
    }
    return changed;
}

static void progress_bar(float frac, bool busy)
{
    using namespace crmnl::ui;
    const Pos p = cursor();
    const float w = card_width(), h = 8.f, r = 4.f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y + h), crmnl::theme::CHECK_BG, r);
    if (busy)
    {
        const float seg = w * 0.25f;
        const float t = std::fmod(static_cast<float>(ImGui::GetTime()) * 0.7f, 1.f);
        const float x0 = p.x - seg + (w + seg) * t;
        dl->PushClipRect(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y + h), true);
        dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x0 + seg, p.y + h), crmnl::theme::ACCENT, r);
        dl->PopClipRect();
    }
    else if (frac > 0.f)
        dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + w * (frac > 1.f ? 1.f : frac), p.y + h), crmnl::theme::ACCENT, r);
    gap(h + 8.f);
}

static bool is_mine(const engine::Status& st, engine::Mode mode)
{
    if (mode == engine::Mode::Restore) return st.mode == engine::Mode::Restore || st.mode == engine::Mode::Open;
    return st.mode == mode;
}

static std::string percent(const engine::Status& st)
{
    if (!st.bytes_total) return {};
    return " " + std::to_string(static_cast<int>(100.0 * double(st.bytes_done) / double(st.bytes_total))) + "%";
}

static void status_block(const engine::Status& st, engine::Mode mode, const char* idle)
{
    using namespace crmnl::ui;
    using engine::Phase;
    const bool mine = is_mine(st, mode);
    const bool restore = mode == engine::Mode::Restore;
    std::string head = idle, sub;
    bool busy = false;
    float frac = 0.f;

    if (mine)
    {
        switch (st.phase)
        {
        case Phase::Waiting: head = "Close " + st.waiting_for + " to continue"; busy = true; break;
        case Phase::Extracting:
            head = "Opening the backup..." + percent(st);
            frac = st.bytes_total ? float(double(st.bytes_done) / double(st.bytes_total)) : 0.f;
            busy = !st.bytes_total;
            break;
        case Phase::Scanning: head = "Looking at your files..."; busy = true; break;
        case Phase::Copying:
            head = (restore ? "Putting your files back..." : "Copying your files...") + percent(st);
            sub = st.current;
            frac = st.bytes_total ? float(double(st.bytes_done) / double(st.bytes_total)) : 0.f;
            break;
        case Phase::Commands:
            head = restore ? "Applying settings and reinstalling apps..." : "Saving settings...";
            sub = st.current;
            busy = true;
            break;
        case Phase::Zipping:
            head = "Packing it into one zip..." + percent(st);
            frac = st.bytes_total ? float(double(st.bytes_done) / double(st.bytes_total)) : 0.f;
            busy = !st.bytes_total;
            break;
        case Phase::Opened: head = "Pick what to put back"; break;
        case Phase::Failed: head = "Something went wrong, check the Log tab"; break;
        case Phase::Cancelled: head = "Cancelled"; break;
        case Phase::Done:
            frac = 1.f;
            head = restore ? "Done! Restart your PC so every setting shows up" : "Done! Your backup is ready";
            if (st.failed || st.warnings)
                sub = std::to_string(st.failed) + " files couldn't be copied, " + std::to_string(st.warnings) + " warnings, see the Log tab";
            break;
        default: break;
        }
    }

    text_line(head.c_str(), 1.f);
    text_line(sub.c_str(), 0.45f);
    progress_bar(frac, busy && engine::running());
}

static bool in_group(const Section& s, const char* group)
{
    if (group) return s.group == group;
    return s.group != "files" && s.group != "apps" && s.group != "windows";
}

static void group_combo(const char* label, const char* group)
{
    std::vector<const char*> items;
    std::vector<bool*> values;
    for (size_t i = 0; i < g_cfg.sections.size(); i++)
    {
        Section& s = g_cfg.sections[i];
        if (!in_group(s, group)) continue;
        if (group && i < g_avail.size() && !g_avail[i]) continue;
        items.push_back(s.name.c_str());
        values.push_back(&s.enabled);
    }
    if (items.empty()) return;
    if (crmnl::ui::multi_combo(label, items.data(), values.data(), static_cast<int>(items.size()))) mark();
}

static std::vector<size_t> custom_indices()
{
    std::vector<size_t> out;
    for (size_t i = 0; i < g_cfg.sections.size(); i++)
        if (in_group(g_cfg.sections[i], nullptr)) out.push_back(i);
    return out;
}

static void edit_window(void*)
{
    using namespace crmnl::ui;
    if (!g_edit_open) return;
    if (!window_begin("edit", "Added by you", &g_edit_open, 720.f, 480.f, 600.f, 400.f, true)) return;
    auto& secs = g_cfg.sections;
    const auto idx = custom_indices();
    if (g_sel >= static_cast<int>(idx.size())) g_sel = static_cast<int>(idx.size()) - 1;
    if (g_sel < 0) g_sel = 0;
    const bool running = engine::running();

    section_begin("List");
    push_disabled(running);
    std::vector<std::string> names;
    for (size_t i : idx) names.push_back(secs[i].name.empty() ? "(no name)" : secs[i].name);
    list("##custom", &g_sel, names, 10, nullptr, 0.f, "nothing added yet");
    if (button("Remove") && !idx.empty())
    {
        secs.erase(secs.begin() + static_cast<long>(idx[g_sel]));
        if (g_sel > 0) g_sel--;
        mark();
    }
    same_line();
    if (button("Up") && g_sel > 0)
    {
        std::swap(secs[idx[g_sel]], secs[idx[g_sel - 1]]);
        g_sel--;
        mark();
    }
    same_line();
    if (button("Down") && g_sel + 1 < static_cast<int>(idx.size()))
    {
        std::swap(secs[idx[g_sel]], secs[idx[g_sel + 1]]);
        g_sel++;
        mark();
    }
    pop_disabled();
    section_end();

    section_begin("Selected");
    if (idx.empty())
    {
        text("add a folder or file first", 0.6f);
        section_end();
        window_end();
        return;
    }
    push_disabled(running);
    Section& sec = secs[idx[g_sel]];
    ImGui::PushID(static_cast<int>(idx[g_sel]));
    edit("Name", sec.name, "name in the backup");
    edit("Source", sec.src, "a folder or a file");
    if (button("Folder"))
    {
        std::string p = util::pick_folder(g_hwnd, sec.src);
        if (!p.empty())
        {
            sec.src = util::portable(p);
            mark();
        }
    }
    same_line();
    if (button("File"))
    {
        std::string p = util::pick_file(g_hwnd, sec.src);
        if (!p.empty())
        {
            sec.src = util::portable(p);
            mark();
        }
    }
    std::error_code ec;
    const fs::path root = engine::restore_target(sec, g_base);
    if (!root.empty() && fs::is_directory(root, ec))
    {
        gap(6.f);
        text("Leave out", 0.8f);
        std::vector<std::string> skips = split_list(sec.skip);
        static int skip_sel = 0;
        if (skip_sel >= static_cast<int>(skips.size())) skip_sel = static_cast<int>(skips.size()) - 1;
        if (skip_sel < 0) skip_sel = 0;
        list("##skip", &skip_sel, skips, 4, nullptr, 0.f, "nothing, the whole folder gets backed up");

        auto leave_out = [&](const std::string& picked) {
            if (picked.empty()) return;
            fs::path rel = fs::path(util::widen(picked)).lexically_relative(root);
            std::wstring r = rel.wstring();
            if (r.empty() || r == L"." || r.rfind(L"..", 0) == 0)
            {
                crmnl::notify::push(crmnl::notify::Type::Error, "pick something inside %s", sec.name.c_str());
                return;
            }
            skips.push_back(util::narrow(r));
        };
        const size_t before = skips.size();
        bool removed = false;
        ImGui::PushID("skip");
        if (button("Folder"))
            for (auto& x : util::pick_many(g_hwnd, true, util::narrow(root.wstring()))) leave_out(x);
        same_line();
        if (button("File"))
            for (auto& x : util::pick_many(g_hwnd, false, util::narrow(root.wstring()))) leave_out(x);
        same_line();
        if (button("Remove") && !skips.empty())
        {
            skips.erase(skips.begin() + skip_sel);
            removed = true;
        }
        ImGui::PopID();
        if (removed || skips.size() != before)
        {
            std::string joined;
            for (auto& x : skips) joined += (joined.empty() ? "" : ", ") + x;
            sec.skip = joined;
            mark();
        }
    }
    ImGui::PopID();
    pop_disabled();
    section_end();
    window_end();
}

static void set_picks(size_t n)
{
    g_pick = std::make_unique<bool[]>(n);
    for (size_t i = 0; i < n; i++) g_pick[i] = true;
    g_pick_n = n;
}

static void tab_backup()
{
    using namespace crmnl::ui;
    const engine::Status st = engine::status();
    const bool running = engine::running();
    refresh_avail();

    section_begin("Backup", true);
    push_disabled(running);
    group_combo("Your files", "files");
    group_combo("App configs", "apps");
    group_combo("Windows", "windows");
    group_combo("Added by you", nullptr);
    if (button("Add folder"))
        for (auto& p : util::pick_many(g_hwnd, true)) add_source(p);
    same_line();
    if (button("Add file"))
        for (auto& p : util::pick_many(g_hwnd, false)) add_source(p);
    if (!custom_indices().empty())
    {
        same_line();
        if (button("Edit")) g_edit_open = true;
    }
    gap(6.f);
    text("Save to", 0.8f);
    if (button("Browse", 80.f))
    {
        std::string p = util::pick_folder(g_hwnd, g_cfg.out);
        if (!p.empty())
        {
            g_cfg.out = p;
            mark();
        }
    }
    same_line();
    {
        char buf[1024];
        snprintf(buf, sizeof(buf), "%s", g_cfg.out.c_str());
        if (input_bar("##out", buf, sizeof(buf), "%USERPROFILE%\\Desktop", nullptr, card_width() - 80.f - crmnl::theme::BTN_GAP))
        {
            g_cfg.out = buf;
            mark();
        }
    }
    pop_disabled();
    gap(10.f);

    status_block(st, engine::Mode::Backup, "Pick what you want, then hit Back up now");
    bool row = false;
    if (!running)
    {
        if (button("Back up now"))
        {
            if (g_dirty && save_config(g_cfg_path, g_cfg)) g_dirty = false;
            reset_log();
            engine::start_backup(g_cfg, g_base);
        }
        row = true;
    }
    else if (st.mode == engine::Mode::Backup)
    {
        if (button("Cancel")) engine::cancel();
        row = true;
    }
    if (!running && st.mode == engine::Mode::Backup && st.phase == engine::Phase::Done && !st.result.empty())
    {
        if (row) same_line();
        if (button("Show it")) util::reveal(st.result);
        row = true;
    }
    if (!g_log.empty())
    {
        if (row) same_line();
        if (button("Log")) g_log_open = true;
    }
    section_end();
}

static void tab_restore()
{
    using namespace crmnl::ui;
    const engine::Status st = engine::status();
    const bool running = engine::running();

    section_begin("Restore", true);
    push_disabled(running);
    if (button("Choose backup"))
    {
        std::string p = util::pick_file(g_hwnd, g_cfg.out);
        if (!p.empty())
        {
            reset_log();
            engine::open_backup(util::widen(p));
        }
    }
    if (!g_opened.sections.empty() && g_pick_n == g_opened.sections.size())
    {
        text(g_opened_path.c_str(), 0.45f);
        std::vector<const char*> items;
        std::vector<bool*> values;
        for (size_t i = 0; i < g_opened.sections.size(); i++)
        {
            items.push_back(g_opened.sections[i].name.c_str());
            values.push_back(&g_pick[i]);
        }
        multi_combo("Put back", items.data(), values.data(), static_cast<int>(items.size()));
    }
    pop_disabled();
    gap(10.f);

    status_block(st, engine::Mode::Restore, "Choose a backup made with crmnl-backup");
    bool row = false;
    if (running && is_mine(st, engine::Mode::Restore))
    {
        if (button("Cancel")) engine::cancel();
        row = true;
    }
    else if (!running && !g_opened.sections.empty())
    {
        if (button("Restore now"))
        {
            std::vector<bool> pick(g_pick_n);
            for (size_t i = 0; i < g_pick_n; i++) pick[i] = g_pick[i];
            engine::start_restore(pick, g_base);
        }
        row = true;
    }
    if (!g_log.empty())
    {
        if (row) same_line();
        if (button("Log")) g_log_open = true;
    }
    section_end();
}

static void log_window(void*)
{
    using namespace crmnl::ui;
    if (!g_log_open) return;
    if (!window_begin("log", "Log", &g_log_open, 640.f, 420.f, 420.f, 260.f, false)) return;
    const Pos avail = content_avail();
    pane_begin("##log", avail.x, avail.y);
    for (auto& l : g_log)
    {
        if (l.level == engine::Level::Info) text(l.text.c_str(), 0.6f);
        else text(("! " + l.text).c_str(), 1.f);
    }
    if (g_log_new)
    {
        ImGui::SetScrollHereY(1.f);
        g_log_new = false;
    }
    pane_end();
    window_end();
}

static const char* badge(ImU32* col)
{
    if (!engine::running()) return nullptr;
    *col = crmnl::theme::DOT_ON;
    const auto m = engine::status().mode;
    return m == engine::Mode::Backup ? "backing up" : m == engine::Mode::Restore ? "restoring" : "opening";
}

static const crmnl::ui::Tab s_tabs[] = {
    {"Backup", tab_backup},
    {"Restore", tab_restore},
};
static const crmnl::ui::Tab s_tabs_restore[] = {
    {"Restore", tab_restore},
    {"Backup", tab_backup},
};
static const crmnl::ui::Shell s_shell{WINDOW_NAME, ">crmnl", "backup_", s_tabs, 2, badge};
static const crmnl::ui::Shell s_shell_restore{WINDOW_NAME, ">crmnl", "backup_", s_tabs_restore, 2, badge};
static bool g_from_backup = false;

static void poll()
{
    size_t before = g_log.size();
    g_log_n = engine::log_since(g_log_n, g_log);
    if (g_log.size() != before) g_log_new = true;

    const engine::Status st = engine::status();
    if (st.phase != g_last_phase)
    {
        using engine::Phase;
        if (st.phase == Phase::Opened)
        {
            g_opened = engine::opened();
            g_opened_path = util::narrow(st.result.wstring());
            set_picks(g_opened.sections.size());
        }
        else if (st.phase == Phase::Done)
        {
            const char* what = st.mode == engine::Mode::Restore ? "restore" : "backup";
            if (st.failed || st.warnings)
                crmnl::notify::push(crmnl::notify::Type::Error, "%s done, %llu failed, %d warnings", what, (unsigned long long)st.failed,
                                    st.warnings);
            else crmnl::notify::push(crmnl::notify::Type::Success, "%s done", what);
            if (st.mode == engine::Mode::Restore)
            {
                g_opened = engine::opened();
                set_picks(g_opened.sections.size());
            }
            FLASHWINFO fi{sizeof(fi), g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&fi);
        }
        else if (st.phase == Phase::Failed) crmnl::notify::push(crmnl::notify::Type::Error, "something went wrong, see log");
        else if (st.phase == Phase::Cancelled) crmnl::notify::push(crmnl::notify::Type::Info, "cancelled");
        g_last_phase = st.phase;
    }
    autosave();
}

static void drag_window()
{
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive()) return;
    ReleaseCapture();
    SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    HANDLE single = CreateMutexW(nullptr, TRUE, L"crmnl-backup-single");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND other = FindWindowW(L"crmnl_backup", nullptr))
        {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    g_base = util::exe_dir();
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    g_cfg_path = argc > 1 ? fs::path(argv[1]) : g_base / L"backup.cfg";
    LocalFree(argv);
    if (!load_config(g_cfg_path, g_cfg))
    {
        g_cfg = default_config();
        save_config(g_cfg_path, g_cfg);
    }
    else if (sync_builtin(g_cfg)) save_config(g_cfg_path, g_cfg);
    std::error_code fec;
    g_from_backup = fs::exists(g_base / L"crmnl-backup.cfg", fec);

    using namespace crmnl::theme;
    WIN_W = WIN_H = 100000.f;
    crmnl::theme::MIN_W = static_cast<float>(APP_MIN_W);
    crmnl::theme::MIN_H = static_cast<float>(APP_MIN_H);
    const int w = 820, h = 560;

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wnd_proc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW),
                   (HBRUSH)GetStockObject(BLACK_BRUSH), nullptr, L"crmnl_backup", nullptr};
    RegisterClassExW(&wc);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, sy = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"crmnl-backup", WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU, sx, sy, w, h,
                             nullptr, nullptr, inst, nullptr);

    int corners = 2;
    DwmSetWindowAttribute(g_hwnd, 33, &corners, sizeof(corners));
    COLORREF border = 0xFFFFFFFE;
    DwmSetWindowAttribute(g_hwnd, 34, &border, sizeof(border));

    if (!create_device(g_hwnd))
    {
        destroy_device();
        UnregisterClassW(wc.lpszClassName, inst);
        return 1;
    }

    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigWindowsMoveFromTitleBarOnly = true;
    ImGui::GetIO().ConfigWindowsResizeFromEdges = false;
    crmnl::ui::set_font_reset(ImGui_ImplDX11_InvalidateDeviceObjects);
    crmnl::ui::load_style();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    crmnl::ui::add_floating(edit_window, &g_edit_open);
    crmnl::ui::add_floating(log_window, &g_log_open);
    if (g_from_backup) engine::open_backup(g_base);

    const ImVec4 bg = ImGui::ColorConvertU32ToFloat4(SIDEBAR);
    const float clear[4] = {bg.x, bg.y, bg.z, 1.f};
    bool alive = true;
    while (alive)
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) alive = false;
        }
        if (!alive) break;
        if (IsIconic(g_hwnd))
        {
            Sleep(50);
            continue;
        }
        if (g_resize_w && g_resize_h)
        {
            destroy_rtv();
            g_sc->ResizeBuffers(0, g_resize_w, g_resize_h, DXGI_FORMAT_UNKNOWN, 0);
            g_resize_w = g_resize_h = 0;
            create_rtv();
        }

        crmnl::ui::fonts_prepare();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        poll();
        crmnl::ui::draw_shell(g_from_backup ? s_shell_restore : s_shell, 1.f);
        drag_window();
        const ImVec2 ds = ImGui::GetIO().DisplaySize;
        crmnl::notify::draw(ImVec2(ds.x - NOTIFY_W - 16.f, ds.y - 16.f));

        ImGui::Render();
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_sc->Present(1, 0);
    }

    engine::shutdown();
    if (g_dirty) save_config(g_cfg_path, g_cfg);

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(g_hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    CoUninitialize();
    if (single) CloseHandle(single);
    return 0;
}
