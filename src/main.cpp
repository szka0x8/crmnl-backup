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
static const int APP_MIN_W = 860, APP_MIN_H = 560;

static Config g_cfg;
static fs::path g_cfg_path;
static fs::path g_base;
static bool g_dirty = false;
static double g_dirty_at = 0.0;
static int g_sel = 0;
static std::vector<bool> g_avail;
static double g_avail_at = -100.0;
static bool g_edit_open = false;
static bool g_advanced = false;
static bool g_more = false;
static std::vector<engine::LogLine> g_log;
static size_t g_log_n = 0;
static bool g_log_new = false;
static engine::Phase g_last_phase = engine::Phase::Idle;

static Config g_opened;
static std::string g_opened_path;
static std::vector<bool> g_pick;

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
    s.src = path;
    g_cfg.sections.push_back(s);
    g_sel = static_cast<int>(g_cfg.sections.size()) - 1;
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

static void edit_list(std::vector<std::string>& cmds, const char* hint)
{
    using namespace crmnl::ui;
    const float bw = 30.f;
    int remove = -1;
    for (size_t k = 0; k < cmds.size(); k++)
    {
        ImGui::PushID(static_cast<int>(k));
        edit("##cmd", cmds[k], hint, card_width() - bw - crmnl::theme::BTN_GAP);
        same_line();
        if (button("x", bw)) remove = static_cast<int>(k);
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        cmds.erase(cmds.begin() + remove);
        mark();
    }
    if (button("Add command"))
    {
        cmds.emplace_back();
        mark();
    }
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
        case Phase::Extracting: head = "Opening the backup..."; busy = true; break;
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
        case Phase::Zipping: head = "Packing it into one zip..."; busy = true; break;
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

static void section_rows(const char* group, bool custom)
{
    using namespace crmnl::ui;
    int shown = 0;
    for (size_t i = 0; i < g_cfg.sections.size(); i++)
    {
        Section& s = g_cfg.sections[i];
        const bool mine = custom ? (s.group != "files" && s.group != "apps" && s.group != "windows") : s.group == group;
        if (!mine) continue;
        if (!custom && i < g_avail.size() && !g_avail[i]) continue;
        ImGui::PushID(static_cast<int>(i));
        if (checkbox(s.name.c_str(), &s.enabled)) mark();
        if (!s.info.empty()) text(s.info.c_str(), 0.45f);
        else if (custom && !s.src.empty()) text(s.src.c_str(), 0.45f);
        if (custom && i < g_avail.size() && !g_avail[i]) text("not found on this pc", 0.45f);
        ImGui::PopID();
        shown++;
    }
    if (!shown && custom) text("folders and files you add show up here", 0.45f);
}

static void edit_window(void*)
{
    using namespace crmnl::ui;
    if (!g_edit_open) return;
    if (!window_begin("edit", "Edit what gets backed up", &g_edit_open, 760.f, 520.f, 620.f, 420.f, true)) return;
    auto& secs = g_cfg.sections;
    if (g_sel >= static_cast<int>(secs.size())) g_sel = static_cast<int>(secs.size()) - 1;
    if (g_sel < 0) g_sel = 0;
    const bool running = engine::running();

    section_begin("All");
    push_disabled(running);
    std::vector<std::string> names;
    for (auto& sec : secs) names.push_back(sec.name.empty() ? "(no name)" : sec.name);
    list("##sections", &g_sel, names, 10, nullptr, 0.f, "nothing here");
    if (button("Remove") && !secs.empty())
    {
        secs.erase(secs.begin() + g_sel);
        if (g_sel > 0) g_sel--;
        mark();
    }
    same_line();
    if (button("Up") && g_sel > 0)
    {
        std::swap(secs[g_sel], secs[g_sel - 1]);
        g_sel--;
        mark();
    }
    same_line();
    if (button("Down") && g_sel + 1 < static_cast<int>(secs.size()))
    {
        std::swap(secs[g_sel], secs[g_sel + 1]);
        g_sel++;
        mark();
    }
    if (button("Reset everything to defaults"))
    {
        Config d = default_config();
        g_cfg.sections = d.sections;
        g_cfg.close = d.close;
        g_cfg.exclude = d.exclude;
        g_sel = 0;
        mark();
    }
    pop_disabled();
    section_end();

    section_begin("Selected");
    if (secs.empty())
    {
        text("nothing selected", 0.6f);
        section_end();
        window_end();
        return;
    }
    push_disabled(running);
    Section& sec = secs[g_sel];
    ImGui::PushID(g_sel);
    edit("Name", sec.name, "name in the backup");
    edit("Description", sec.info, "shown under the checkbox");
    edit("Source", sec.src, "a folder or a file");
    if (button("Folder"))
    {
        std::string p = util::pick_folder(g_hwnd, sec.src);
        if (!p.empty())
        {
            sec.src = p;
            mark();
        }
    }
    same_line();
    if (button("File"))
    {
        std::string p = util::pick_file(g_hwnd, sec.src);
        if (!p.empty())
        {
            sec.src = p;
            mark();
        }
    }
    checkbox("Advanced", &g_advanced);
    if (g_advanced)
    {
        edit("Only", sec.only, "empty = everything, or: work, notes.txt");
        edit("Skip", sec.skip, "paths inside source: old\\stuff");
        edit("Exclude", sec.exclude, "names anywhere: cache, temp");
        edit("Require", sec.require, "warn if missing: key.pem");
        gap(4.f);
        text("After backup, {dir} = this section's folder", 0.6f);
        ImGui::PushID("run");
        edit_list(sec.run, "reg export ... \"{dir}\\file.reg\" /y");
        ImGui::PopID();
        gap(4.f);
        text("After restore", 0.6f);
        ImGui::PushID("restore");
        edit_list(sec.restore, "reg import \"{dir}\\file.reg\"");
        ImGui::PopID();
    }
    ImGui::PopID();
    pop_disabled();
    section_end();
    window_end();
}

static void tab_backup()
{
    using namespace crmnl::ui;
    const engine::Status st = engine::status();
    const bool running = engine::running();
    refresh_avail();

    section_begin("Back up", true);
    status_block(st, engine::Mode::Backup, "Tick what you want, then hit Back up now");
    if (!running)
    {
        if (button("Back up now"))
        {
            if (g_dirty && save_config(g_cfg_path, g_cfg)) g_dirty = false;
            reset_log();
            engine::start_backup(g_cfg, g_base);
        }
    }
    else if (st.mode == engine::Mode::Backup && button("Cancel")) engine::cancel();
    if (!running && st.mode == engine::Mode::Backup && st.phase == engine::Phase::Done && !st.result.empty())
    {
        same_line();
        if (button("Show it")) util::reveal(st.result);
        text("copy it to a usb stick or the cloud before you reset windows", 0.45f);
    }
    section_end();

    push_disabled(running);
    section_begin("Your files");
    section_rows("files", false);
    section_end();

    section_begin("Apps");
    section_rows("apps", false);
    section_end();

    section_begin("Windows");
    section_rows("windows", false);
    section_end();

    section_begin("Added by you");
    section_rows(nullptr, true);
    gap(4.f);
    if (button("Add folder")) add_source(util::pick_folder(g_hwnd, ""));
    same_line();
    if (button("Add file")) add_source(util::pick_file(g_hwnd, ""));
    same_line();
    if (button("Edit")) g_edit_open = true;
    section_end();

    section_begin("Save to", true);
    edit("Folder", g_cfg.out, "%USERPROFILE%\\Desktop", card_width() - 90.f);
    same_line();
    if (button("Browse", 80.f))
    {
        std::string p = util::pick_folder(g_hwnd, g_cfg.out);
        if (!p.empty())
        {
            g_cfg.out = p;
            mark();
        }
    }
    checkbox("More options", &g_more);
    if (g_more)
    {
        if (checkbox("Pack into one zip", &g_cfg.zip)) mark();
        if (checkbox("Keep the folder too", &g_cfg.keep, g_cfg.zip)) mark();
        edit("Name", g_cfg.name, "backup");
        edit("Wait for these to close", g_cfg.close, "firefox.exe, discord.exe");
        edit("Never copy", g_cfg.exclude, "node_modules, .cache");
    }
    section_end();
    pop_disabled();
}

static void tab_restore()
{
    using namespace crmnl::ui;
    const engine::Status st = engine::status();
    const bool running = engine::running();
    const bool mine = is_mine(st, engine::Mode::Restore);

    section_begin("Restore", true);
    status_block(st, engine::Mode::Restore, "Choose a backup made with crmnl-backup");
    if (!running)
    {
        if (button("Choose backup"))
        {
            std::string p = util::pick_file(g_hwnd, g_cfg.out);
            if (!p.empty())
            {
                reset_log();
                engine::open_backup(util::widen(p));
            }
        }
        same_line();
        if (button("It's a folder"))
        {
            std::string p = util::pick_folder(g_hwnd, g_cfg.out);
            if (!p.empty())
            {
                reset_log();
                engine::open_backup(util::widen(p));
            }
        }
    }
    else if (mine && button("Cancel")) engine::cancel();
    section_end();

    if (g_opened.sections.empty()) return;

    section_begin("Put back", true);
    text(g_opened_path.c_str(), 0.45f);
    gap(4.f);
    push_disabled(running);
    for (size_t i = 0; i < g_opened.sections.size(); i++)
    {
        const Section& s = g_opened.sections[i];
        ImGui::PushID(static_cast<int>(i));
        bool v = g_pick[i];
        if (checkbox(s.name.c_str(), &v)) g_pick[i] = v;
        if (!s.info.empty()) text(s.info.c_str(), 0.45f);
        else if (!s.src.empty()) text(util::narrow(engine::restore_target(s, g_base).wstring()).c_str(), 0.45f);
        ImGui::PopID();
    }
    gap(4.f);
    text("files that already exist get replaced. close your browser first", 0.45f);
    if (button("Restore now")) engine::start_restore(g_pick, g_base);
    pop_disabled();
    section_end();
}

static void tab_log()
{
    using namespace crmnl::ui;
    section_begin("Log", true);
    const Pos avail = content_avail();
    const float h = avail.y - 60.f > 200.f ? avail.y - 60.f : 200.f;
    pane_begin("##log", card_width(), h);
    if (g_log.empty()) text("nothing yet", 0.6f);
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
    gap(4.f);
    if (button("Clear") && !engine::running()) reset_log();
    section_end();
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
    {"Log", tab_log},
};
static const crmnl::ui::Shell s_shell{WINDOW_NAME, ">crmnl", "backup_", s_tabs, 3, badge};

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
            g_pick.assign(g_opened.sections.size(), true);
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
                g_pick.assign(g_opened.sections.size(), true);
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

    using namespace crmnl::theme;
    WIN_W = WIN_H = 100000.f;
    crmnl::theme::MIN_W = static_cast<float>(APP_MIN_W);
    crmnl::theme::MIN_H = static_cast<float>(APP_MIN_H);
    const int w = 1040, h = 700;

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
        crmnl::ui::draw_shell(s_shell, 1.f);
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
    return 0;
}
