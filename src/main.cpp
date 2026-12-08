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

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <cmath>
#include <string>
#include <vector>

namespace fs = std::filesystem;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static IDXGISwapChain* g_sc;
static ID3D11RenderTargetView* g_rtv;
static HWND g_hwnd;

static Config g_cfg;
static fs::path g_cfg_path;
static fs::path g_base;
static bool g_dirty = false;
static int g_sel = 0;
static std::vector<engine::LogLine> g_log;
static size_t g_log_n = 0;
static bool g_log_new = false;
static engine::Phase g_last_phase = engine::Phase::Idle;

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
    case WM_SYSCOMMAND:
        if ((w & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void save()
{
    if (save_config(g_cfg_path, g_cfg))
    {
        g_dirty = false;
        crmnl::notify::push(crmnl::notify::Type::Success, "config saved");
    }
    else crmnl::notify::push(crmnl::notify::Type::Error, "couldn't save config");
}

static void reload()
{
    Config c;
    if (load_config(g_cfg_path, c))
    {
        g_cfg = c;
        g_dirty = false;
        g_sel = 0;
        crmnl::notify::push(crmnl::notify::Type::Info, "config reloaded");
    }
    else crmnl::notify::push(crmnl::notify::Type::Error, "couldn't read config");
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
        g_dirty = true;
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

static std::string status_text(const engine::Status& s)
{
    using engine::Phase;
    switch (s.phase)
    {
    case Phase::Waiting: return "close " + s.waiting_for + " to continue";
    case Phase::Scanning: return s.current.empty() ? "scanning..." : s.current;
    case Phase::Copying: return s.current;
    case Phase::Commands: return "running commands";
    case Phase::Zipping: return "zipping...";
    case Phase::Cancelled: return "cancelled";
    case Phase::Done:
        if (s.failed || s.warnings)
            return "done with " + std::to_string(s.failed) + " failed, " + std::to_string(s.warnings) + " warnings (see log)";
        return "done";
    default: break;
    }
    int on = 0;
    for (auto& sec : g_cfg.sections) on += sec.enabled ? 1 : 0;
    return "ready, " + std::to_string(on) + " sections on";
}

static void tab_backup()
{
    using namespace crmnl::ui;
    const engine::Status st = engine::status();
    const bool running = engine::running();

    section_begin("Run", true);
    text_line(status_text(st).c_str(), st.phase == engine::Phase::Idle ? 0.6f : 1.f);
    const bool busy = st.phase == engine::Phase::Scanning || st.phase == engine::Phase::Zipping || st.phase == engine::Phase::Waiting ||
                      st.phase == engine::Phase::Commands;
    progress_bar(st.bytes_total ? float(double(st.bytes_done) / double(st.bytes_total)) : (st.phase == engine::Phase::Done ? 1.f : 0.f),
                 running && busy);
    kv("Files", (std::to_string(st.files_done) + " / " + std::to_string(st.files_total)).c_str());
    kv("Size", (util::size_str(st.bytes_done) + " / " + util::size_str(st.bytes_total)).c_str());
    kv("Failed", std::to_string(st.failed).c_str());
    gap(4.f);
    if (!running)
    {
        if (button("Start backup"))
        {
            if (g_dirty) save();
            engine::clear_log();
            g_log.clear();
            g_log_n = 0;
            engine::start(g_cfg, g_base);
        }
    }
    else if (button("Cancel")) engine::cancel();
    if (!running && st.phase == engine::Phase::Done && !st.result.empty())
    {
        same_line();
        if (button("Show in explorer")) util::reveal(st.result);
    }
    section_end();

    section_begin("Sections");
    push_disabled(running);
    for (size_t i = 0; i < g_cfg.sections.size(); i++)
    {
        ImGui::PushID(static_cast<int>(i));
        if (checkbox(g_cfg.sections[i].name.c_str(), &g_cfg.sections[i].enabled)) g_dirty = true;
        ImGui::PopID();
    }
    if (g_cfg.sections.empty()) text("no sections yet, add some in the Sections tab", 0.6f);
    pop_disabled();
    section_end();

    section_begin("Output");
    push_disabled(running);
    edit("Folder", g_cfg.out, "%USERPROFILE%\\Desktop");
    if (button("Browse##out"))
    {
        std::string p = util::pick_folder(g_hwnd, g_cfg.out);
        if (!p.empty())
        {
            g_cfg.out = p;
            g_dirty = true;
        }
    }
    edit("Name", g_cfg.name, "backup");
    if (checkbox("Zip it", &g_cfg.zip)) g_dirty = true;
    if (checkbox("Keep folder after zip", &g_cfg.keep, g_cfg.zip)) g_dirty = true;
    edit("Wait for", g_cfg.close, "firefox.exe, discord.exe");
    edit("Exclude everywhere", g_cfg.exclude, ".vs, node_modules");
    gap(4.f);
    if (button("Save")) save();
    same_line();
    if (button("Reload")) reload();
    pop_disabled();
    section_end();
}

static void tab_sections()
{
    using namespace crmnl::ui;
    const bool running = engine::running();
    auto& secs = g_cfg.sections;
    if (g_sel >= static_cast<int>(secs.size())) g_sel = static_cast<int>(secs.size()) - 1;
    if (g_sel < 0) g_sel = 0;

    section_begin("Sections");
    push_disabled(running);
    std::vector<std::string> names;
    std::vector<unsigned char> marks;
    for (auto& s : secs)
    {
        names.push_back(s.name.empty() ? "(no name)" : s.name);
        marks.push_back(s.enabled ? 1 : 0);
    }
    list("##sections", &g_sel, names, 12, marks.data(), 0.f, "no sections");
    if (button("Add"))
    {
        Section s;
        s.name = "new" + std::to_string(secs.size() + 1);
        secs.push_back(s);
        g_sel = static_cast<int>(secs.size()) - 1;
        g_dirty = true;
    }
    same_line();
    if (button("Remove") && !secs.empty())
    {
        secs.erase(secs.begin() + g_sel);
        if (g_sel > 0) g_sel--;
        g_dirty = true;
    }
    same_line();
    if (button("Up") && g_sel > 0)
    {
        std::swap(secs[g_sel], secs[g_sel - 1]);
        g_sel--;
        g_dirty = true;
    }
    same_line();
    if (button("Down") && g_sel + 1 < static_cast<int>(secs.size()))
    {
        std::swap(secs[g_sel], secs[g_sel + 1]);
        g_sel++;
        g_dirty = true;
    }
    gap(4.f);
    if (button("Save")) save();
    same_line();
    if (button("Reload")) reload();
    pop_disabled();
    section_end();

    section_begin("Edit");
    if (secs.empty())
    {
        text("nothing selected", 0.6f);
        section_end();
        return;
    }
    push_disabled(running);
    Section& s = secs[g_sel];
    ImGui::PushID(g_sel);
    edit("Name", s.name, "folder name in the backup");
    if (checkbox("Enabled", &s.enabled)) g_dirty = true;
    edit("Source", s.src, "C:\\folder, %APPDATA%\\..., or a file");
    if (button("Folder"))
    {
        std::string p = util::pick_folder(g_hwnd, s.src);
        if (!p.empty())
        {
            s.src = p;
            g_dirty = true;
        }
    }
    same_line();
    if (button("File"))
    {
        std::string p = util::pick_file(g_hwnd, s.src);
        if (!p.empty())
        {
            s.src = p;
            g_dirty = true;
        }
    }
    edit("Only", s.only, "empty = everything, or: a, b, file.txt");
    edit("Skip", s.skip, "paths inside source: sub\\folder, other");
    edit("Exclude", s.exclude, "names anywhere: node_modules, .vs");
    edit("Require", s.require, "warn if missing: key.pem");

    gap(4.f);
    text("Commands, {dir} = this section's folder", 0.6f);
    const float bw = 30.f;
    int remove = -1;
    for (size_t k = 0; k < s.run.size(); k++)
    {
        ImGui::PushID(static_cast<int>(k));
        edit("##cmd", s.run[k], "reg export ... \"{dir}\\file.reg\" /y", card_width() - bw - crmnl::theme::BTN_GAP);
        same_line();
        if (button("x", bw)) remove = static_cast<int>(k);
        ImGui::PopID();
    }
    if (remove >= 0)
    {
        s.run.erase(s.run.begin() + remove);
        g_dirty = true;
    }
    if (button("Add command"))
    {
        s.run.emplace_back();
        g_dirty = true;
    }
    ImGui::PopID();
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
    if (button("Clear") && !engine::running())
    {
        engine::clear_log();
        g_log.clear();
        g_log_n = 0;
    }
    section_end();
}

static const char* badge(ImU32* col)
{
    if (engine::running())
    {
        *col = crmnl::theme::DOT_ON;
        return "backing up";
    }
    if (g_dirty)
    {
        *col = crmnl::theme::DOT_WARN;
        return "unsaved";
    }
    return nullptr;
}

static const crmnl::ui::Tab s_tabs[] = {
    {"Backup", tab_backup},
    {"Sections", tab_sections},
    {"Log", tab_log},
};
static const crmnl::ui::Shell s_shell{"crmnl-backup", ">crmnl", "backup_", s_tabs, 3, badge};

static void poll()
{
    size_t before = g_log.size();
    g_log_n = engine::log_since(g_log_n, g_log);
    if (g_log.size() != before) g_log_new = true;

    const engine::Status st = engine::status();
    if (st.phase != g_last_phase)
    {
        if (st.phase == engine::Phase::Done)
        {
            if (st.failed || st.warnings)
                crmnl::notify::push(crmnl::notify::Type::Error, "backup done, %llu failed, %d warnings", (unsigned long long)st.failed,
                                    st.warnings);
            else crmnl::notify::push(crmnl::notify::Type::Success, "backup done");
            FLASHWINFO fi{sizeof(fi), g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&fi);
        }
        else if (st.phase == engine::Phase::Cancelled) crmnl::notify::push(crmnl::notify::Type::Info, "backup cancelled");
        g_last_phase = st.phase;
    }

    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S) && !engine::running()) save();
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
    if (!load_config(g_cfg_path, g_cfg)) save_config(g_cfg_path, g_cfg);

    crmnl::theme::WIN_W = 920.f;
    crmnl::theme::WIN_H = 620.f;
    const int margin = 24;
    RECT rc{0, 0, static_cast<LONG>(crmnl::theme::WIN_W) + margin * 2, static_cast<LONG>(crmnl::theme::WIN_H) + margin * 2};
    const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wnd_proc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW),
                   nullptr, nullptr, L"crmnl_backup", nullptr};
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"crmnl-backup", style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
                           nullptr, nullptr, inst, nullptr);

    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_hwnd, 20, &dark, sizeof(dark));
    COLORREF caption = RGB(14, 14, 14);
    DwmSetWindowAttribute(g_hwnd, 35, &caption, sizeof(caption));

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
    crmnl::ui::set_font_reset(ImGui_ImplDX11_InvalidateDeviceObjects);
    crmnl::ui::load_style();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    const float clear[4] = {14 / 255.f, 14 / 255.f, 14 / 255.f, 1.f};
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

        crmnl::ui::fonts_prepare();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        poll();
        crmnl::ui::draw_shell(s_shell, 1.f);
        crmnl::notify::draw(crmnl::ui::shell_anchor());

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
