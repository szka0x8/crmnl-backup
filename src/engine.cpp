#include "engine.hpp"
#include "util.hpp"
#include "zip.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace engine
{
    static const wchar_t* MANIFEST = L"crmnl-backup.cfg";
    static const wchar_t* SELF = L"crmnl-backup.exe";

    static std::mutex s_mtx;
    static Status s_st;
    static std::vector<LogLine> s_log;
    static Config s_opened;
    static fs::path s_opened_root;
    static bool s_opened_temp = false;

    static std::atomic<bool> s_running{false};
    static std::atomic<bool> s_cancel{false};
    static std::thread s_thread;

    static std::atomic<uint64_t> s_bytes_done{0};
    static std::atomic<uint64_t> s_files_done{0};
    static std::atomic<uint64_t> s_failed{0};

    static void log(Level l, const std::string& text)
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_log.push_back({l, text});
        if (l == Level::Warn) s_st.warnings++;
    }

    static void set_phase(Phase p)
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_st.phase = p;
    }

    static void set_current(const std::string& c)
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_st.current = c;
    }

    static void finish(Phase p)
    {
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.phase = p;
            s_st.current.clear();
            s_st.waiting_for.clear();
        }
        s_running = false;
    }

    struct Rules
    {
        std::vector<std::wstring> exclude, skip;
        fs::path out_dir;
        std::wstring out_prefix;
    };

    struct FileJob
    {
        fs::path from, to;
        uint64_t size;
    };

    static std::wstring norm_rel(std::wstring s)
    {
        std::replace(s.begin(), s.end(), L'\\', L'/');
        while (!s.empty() && s.back() == L'/') s.pop_back();
        while (!s.empty() && s.front() == L'/') s.erase(0, 1);
        return util::lower(s);
    }

    static bool in(const std::wstring& v, const std::vector<std::wstring>& l) { return std::find(l.begin(), l.end(), v) != l.end(); }

    static bool reparse(const fs::path& p)
    {
        DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
    }

    static bool own_output(const fs::path& p, const Rules& r)
    {
        if (r.out_prefix.empty()) return false;
        std::error_code ec;
        if (!fs::equivalent(p.parent_path(), r.out_dir, ec)) return false;
        return util::lower(p.filename().wstring()).rfind(r.out_prefix, 0) == 0;
    }

    static void plan_tree(const fs::path& from, const fs::path& to, const fs::path& root, const Rules& r, std::vector<FileJob>& jobs,
                          std::vector<fs::path>& dirs)
    {
        if (s_cancel) return;
        dirs.push_back(to);
        std::error_code ec;
        fs::directory_iterator it(from, fs::directory_options::skip_permission_denied, ec);
        if (ec)
        {
            log(Level::Error, "can't read " + util::narrow(from.wstring()) + " (" + ec.message() + ")");
            s_failed++;
            return;
        }
        for (; it != fs::directory_iterator(); it.increment(ec))
        {
            if (ec || s_cancel) break;
            const fs::path p = it->path();
            if (in(util::lower(p.filename().wstring()), r.exclude)) continue;
            if (reparse(p)) continue;
            if (!r.skip.empty() && in(norm_rel(p.lexically_relative(root).wstring()), r.skip)) continue;
            if (own_output(p, r)) continue;

            std::error_code tec;
            if (it->is_directory(tec)) plan_tree(p, to / p.filename(), root, r, jobs, dirs);
            else if (it->is_regular_file(tec)) jobs.push_back({p, to / p.filename(), it->file_size(tec)});
        }
    }

    static DWORD CALLBACK copy_progress(LARGE_INTEGER, LARGE_INTEGER transferred, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE,
                                        HANDLE, LPVOID user)
    {
        auto* last = static_cast<uint64_t*>(user);
        uint64_t now = (uint64_t)transferred.QuadPart;
        s_bytes_done += now - *last;
        *last = now;
        return s_cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    }

    static void copy_one(const FileJob& j)
    {
        DWORD attr = GetFileAttributesW(j.to.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
            SetFileAttributesW(j.to.c_str(), FILE_ATTRIBUTE_NORMAL);

        uint64_t last = 0;
        BOOL cancel = FALSE;
        if (CopyFileExW(j.from.c_str(), j.to.c_str(), copy_progress, &last, &cancel, 0))
        {
            s_bytes_done += j.size > last ? j.size - last : 0;
            s_files_done++;
            return;
        }
        DWORD err = GetLastError();
        s_bytes_done += j.size > last ? j.size - last : 0;
        if (err == ERROR_REQUEST_ABORTED) return;
        s_failed++;
        log(Level::Error, "failed: " + util::narrow(j.from.wstring()) + " (" + std::system_category().message((int)err) + ")");
    }

    static bool copy_all(std::vector<FileJob>& jobs, std::vector<fs::path>& dirs)
    {
        uint64_t total = 0;
        for (auto& j : jobs) total += j.size;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.files_total = jobs.size();
            s_st.bytes_total = total;
            s_st.phase = Phase::Copying;
        }
        std::error_code ec;
        for (auto& d : dirs) fs::create_directories(d, ec);
        for (auto& j : jobs)
        {
            if (s_cancel) return false;
            set_current(util::narrow(j.from.wstring()));
            copy_one(j);
        }
        return !s_cancel;
    }

    static int exec(const std::wstring& cmd)
    {
        std::wstring line = L"cmd.exe /d /s /c \"" + cmd + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1;
        while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT)
            if (s_cancel)
            {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return (int)code;
    }

    static std::wstring unquote(std::wstring s)
    {
        while (!s.empty() && (s.front() == L' ' || s.front() == L'"')) s.erase(0, 1);
        while (!s.empty() && (s.back() == L' ' || s.back() == L'"')) s.pop_back();
        return s;
    }

    static std::wstring reg_str(HKEY root, const wchar_t* key, const wchar_t* name)
    {
        wchar_t buf[1024];
        DWORD size = sizeof(buf);
        if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
        return buf;
    }

    static void reg_set(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& v)
    {
        RegSetKeyValueW(root, key, name, REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    }

    static const wchar_t* DESKTOP_KEY = L"Control Panel\\Desktop";
    static const wchar_t* COLORS_KEY = L"Control Panel\\Colors";

    static int wallpaper_save(const fs::path& dir)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        const std::wstring path = reg_str(HKEY_CURRENT_USER, DESKTOP_KEY, L"Wallpaper");
        std::wstring copy;
        if (!path.empty() && fs::exists(path, ec))
        {
            copy = L"wallpaper" + fs::path(path).extension().wstring();
            fs::copy_file(path, dir / copy, fs::copy_options::overwrite_existing, ec);
            if (ec) copy.clear();
        }
        std::wstring text = L"path=" + path + L"\n";
        text += L"copy=" + copy + L"\n";
        text += L"style=" + reg_str(HKEY_CURRENT_USER, DESKTOP_KEY, L"WallpaperStyle") + L"\n";
        text += L"tile=" + reg_str(HKEY_CURRENT_USER, DESKTOP_KEY, L"TileWallpaper") + L"\n";
        text += L"color=" + reg_str(HKEY_CURRENT_USER, COLORS_KEY, L"Background") + L"\n";
        const std::string u = util::narrow(text);
        HANDLE f = CreateFileW((dir / L"wallpaper.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) return 1;
        DWORD n = 0;
        WriteFile(f, u.data(), (DWORD)u.size(), &n, nullptr);
        CloseHandle(f);
        return 0;
    }

    static int wallpaper_load(const fs::path& dir)
    {
        HANDLE f = CreateFileW((dir / L"wallpaper.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) return 0;
        std::string raw(4096, '\0');
        DWORD n = 0;
        ReadFile(f, raw.data(), (DWORD)raw.size(), &n, nullptr);
        CloseHandle(f);
        raw.resize(n);

        std::wstring path, copy, style, tile, color;
        size_t pos = 0;
        const std::wstring text = util::widen(raw);
        while (pos < text.size())
        {
            size_t end = text.find(L'\n', pos);
            if (end == std::wstring::npos) end = text.size();
            std::wstring line = text.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == L'\r') line.pop_back();
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring k = line.substr(0, eq), v = line.substr(eq + 1);
            if (k == L"path") path = v;
            else if (k == L"copy") copy = v;
            else if (k == L"style") style = v;
            else if (k == L"tile") tile = v;
            else if (k == L"color") color = v;
        }

        if (!style.empty()) reg_set(HKEY_CURRENT_USER, DESKTOP_KEY, L"WallpaperStyle", style);
        if (!tile.empty()) reg_set(HKEY_CURRENT_USER, DESKTOP_KEY, L"TileWallpaper", tile);
        if (!color.empty())
        {
            reg_set(HKEY_CURRENT_USER, COLORS_KEY, L"Background", color);
            int r = 0, g = 0, b = 0;
            if (swscanf_s(color.c_str(), L"%d %d %d", &r, &g, &b) == 3)
            {
                const int which = COLOR_DESKTOP;
                const COLORREF rgb = RGB(r, g, b);
                SetSysColors(1, &which, &rgb);
            }
        }

        std::error_code ec;
        std::wstring use;
        if (!path.empty() && fs::exists(path, ec)) use = path;
        else if (!copy.empty() && fs::exists(dir / copy, ec))
        {
            fs::path keep_dir = util::expand("%LOCALAPPDATA%\\crmnl-backup");
            fs::create_directories(keep_dir, ec);
            fs::path keep = keep_dir / copy;
            fs::copy_file(dir / copy, keep, fs::copy_options::overwrite_existing, ec);
            if (!ec) use = keep.wstring();
        }
        return SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, use.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) ? 0 : 1;
    }

    static int run_cmd(const std::wstring& cmd)
    {
        if (cmd.rfind(L"@wallpaper-save ", 0) == 0) return wallpaper_save(unquote(cmd.substr(16)));
        if (cmd.rfind(L"@wallpaper-load ", 0) == 0) return wallpaper_load(unquote(cmd.substr(16)));
        return exec(cmd);
    }

    static std::wstring replace_all(std::wstring s, const std::wstring& from, const std::wstring& to)
    {
        for (size_t pos = 0; (pos = s.find(from, pos)) != std::wstring::npos; pos += to.size()) s.replace(pos, from.size(), to);
        return s;
    }

    static void run_list(const Section& sec, const std::vector<std::string>& cmds, const fs::path& dir, const fs::path& root)
    {
        for (auto& r : cmds)
        {
            if (s_cancel) return;
            std::wstring cmd = replace_all(replace_all(util::widen(r), L"{dir}", dir.wstring()), L"{backup}", root.wstring());
            cmd = util::expand(util::narrow(cmd)).wstring();
            set_current(util::narrow(cmd));
            if (run_cmd(cmd) != 0) log(Level::Warn, "[" + sec.name + "] command failed: " + util::narrow(cmd));
        }
    }

    static std::vector<std::wstring> wlist(const std::string& v, bool rel)
    {
        std::vector<std::wstring> out;
        for (auto& x : split_list(v)) out.push_back(rel ? norm_rel(util::widen(x)) : util::lower(util::widen(x)));
        return out;
    }

    static std::vector<std::wstring> running_of(const std::vector<std::wstring>& names)
    {
        std::vector<std::wstring> found;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return found;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe))
            do
            {
                std::wstring exe = util::lower(pe.szExeFile);
                if (in(exe, names) && !in(exe, found)) found.push_back(exe);
            } while (Process32NextW(snap, &pe));
        CloseHandle(snap);
        return found;
    }

    static bool wait_closed(const std::string& list)
    {
        auto names = wlist(list, false);
        for (;;)
        {
            if (s_cancel) return false;
            auto r = running_of(names);
            if (r.empty()) return true;
            std::string joined;
            for (auto& x : r) joined += (joined.empty() ? "" : ", ") + util::narrow(x);
            {
                std::lock_guard<std::mutex> lk(s_mtx);
                s_st.phase = Phase::Waiting;
                s_st.waiting_for = joined;
            }
            Sleep(500);
        }
    }

    fs::path restore_target(const Section& s, const fs::path& base)
    {
        if (s.src.empty()) return {};
        fs::path t = util::expand(s.src);
        return t.is_relative() ? base / t : t;
    }

    static zip::Progress zip_progress()
    {
        zip::Progress p;
        p.start = [](uint64_t total) {
            s_bytes_done = 0;
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.bytes_total = total;
        };
        p.step = [](uint64_t bytes) { s_bytes_done += bytes; };
        p.cancelled = [] { return s_cancel.load(); };
        return p;
    }

    static void backup_work(Config cfg, fs::path base)
    {
        if (!wait_closed(cfg.close)) return finish(Phase::Cancelled);

        const std::string stamp = cfg.name + "-" + util::today();
        const fs::path out_dir = util::expand(cfg.out);
        const fs::path stage = out_dir / util::widen(stamp);
        const fs::path zip = out_dir / util::widen(stamp + ".zip");

        set_phase(Phase::Scanning);
        log(Level::Info, "backup to " + util::narrow(stage.wstring()));
        std::error_code ec;
        if (fs::exists(stage, ec)) fs::remove_all(stage, ec);
        fs::create_directories(stage, ec);
        if (ec)
        {
            log(Level::Error, "can't create " + util::narrow(stage.wstring()) + " (" + ec.message() + ")");
            return finish(Phase::Failed);
        }

        Config manifest = cfg;
        manifest.sections.clear();
        std::vector<FileJob> jobs;
        std::vector<fs::path> dirs;
        const auto global_ex = wlist(cfg.exclude, false);

        for (auto& sec : cfg.sections)
        {
            if (!sec.enabled || sec.name.empty()) continue;
            if (s_cancel) return finish(Phase::Cancelled);
            set_current("scanning " + sec.name);
            const fs::path dest = stage / util::widen(sec.name);
            dirs.push_back(dest);
            Section m = sec;

            if (!sec.src.empty())
            {
                fs::path src = restore_target(sec, base);
                if (!fs::exists(src, ec))
                {
                    log(Level::Info, "[" + sec.name + "] not on this pc, skipped");
                    continue;
                }

                Rules r;
                r.exclude = global_ex;
                for (auto& x : wlist(sec.exclude, false)) r.exclude.push_back(x);
                r.skip = wlist(sec.skip, true);
                r.out_dir = out_dir;
                r.out_prefix = util::lower(util::widen(cfg.name + "-"));

                const size_t before = jobs.size();
                auto only = split_list(sec.only);
                m.file = fs::is_regular_file(src, ec);
                if (m.file) jobs.push_back({src, dest / src.filename(), (uint64_t)fs::file_size(src, ec)});
                else if (only.empty()) plan_tree(src, dest, src, r, jobs, dirs);
                else
                    for (auto& o : only)
                    {
                        fs::path p = src / util::widen(o);
                        fs::path d = dest / util::widen(o);
                        if (fs::is_directory(p, ec)) plan_tree(p, d, src, r, jobs, dirs);
                        else if (fs::is_regular_file(p, ec))
                        {
                            dirs.push_back(d.parent_path());
                            jobs.push_back({p, d, (uint64_t)fs::file_size(p, ec)});
                        }
                        else log(Level::Warn, "[" + sec.name + "] not found: " + util::narrow(p.wstring()));
                    }

                uint64_t sz = 0;
                for (size_t i = before; i < jobs.size(); i++) sz += jobs[i].size;
                log(Level::Info, "[" + sec.name + "] " + std::to_string(jobs.size() - before) + " files, " + util::size_str(sz));
            }
            manifest.sections.push_back(m);
        }

        if (!copy_all(jobs, dirs)) return finish(Phase::Cancelled);

        set_phase(Phase::Commands);
        for (auto& m : manifest.sections)
        {
            const fs::path dest = stage / util::widen(m.name);
            run_list(m, m.run, dest, stage);
            for (auto& req : split_list(m.require))
                if (!fs::exists(dest / util::widen(req), ec)) log(Level::Warn, "[" + m.name + "] REQUIRED FILE MISSING: " + req);
        }
        if (s_cancel) return finish(Phase::Cancelled);
        save_config(stage / MANIFEST, manifest);
        fs::copy_file(util::exe_path(), stage / SELF, fs::copy_options::overwrite_existing, ec);
        if (ec) log(Level::Warn, "couldn't put crmnl-backup.exe into the backup (" + ec.message() + ")");

        bool zipped = false;
        if (cfg.zip)
        {
            set_phase(Phase::Zipping);
            set_current(util::narrow(zip.wstring()));
            fs::remove(zip, ec);
            std::vector<fs::path> names{MANIFEST, SELF};
            for (auto& m : manifest.sections) names.push_back(util::widen(m.name));
            std::string err;
            zipped = zip::create(zip, stage, names, zip_progress(), err);
            if (!zipped && !s_cancel) log(Level::Error, "zip: " + err);
            if (s_cancel)
            {
                fs::remove(zip, ec);
                return finish(Phase::Cancelled);
            }
            if (!zipped) log(Level::Warn, "zipping failed, files are still in " + util::narrow(stage.wstring()));
            else if (!cfg.keep) fs::remove_all(stage, ec);
        }

        const fs::path result = zipped ? zip : stage;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.result = result;
        }
        log(Level::Info, "done: " + util::narrow(result.wstring()) + (zipped ? " (" + util::size_str(fs::file_size(zip, ec)) + ")" : ""));
        finish(Phase::Done);
    }

    static fs::path temp_root() { return util::expand("%TEMP%\\crmnl-backup-restore"); }

    static void open_work(fs::path path)
    {
        std::error_code ec;
        fs::path root = path;
        bool temp = false;

        if (fs::is_regular_file(path, ec))
        {
            set_phase(Phase::Extracting);
            set_current(util::narrow(path.wstring()));
            root = temp_root();
            fs::remove_all(root, ec);
            fs::create_directories(root, ec);
            temp = true;
            log(Level::Info, "extracting " + util::narrow(path.wstring()));
            std::string err;
            if (!zip::extract(path, root, zip_progress(), err) || s_cancel)
            {
                if (!s_cancel) log(Level::Error, "unzip: " + err);
                fs::remove_all(root, ec);
                if (s_cancel) return finish(Phase::Cancelled);
                log(Level::Error, "couldn't extract " + util::narrow(path.wstring()));
                return finish(Phase::Failed);
            }
        }

        if (!fs::exists(root / MANIFEST, ec))
            for (fs::directory_iterator it(root, ec), end; it != end; it.increment(ec))
                if (it->is_directory(ec) && fs::exists(it->path() / MANIFEST, ec))
                {
                    root = it->path();
                    break;
                }

        Config c;
        if (!load_config(root / MANIFEST, c))
        {
            log(Level::Error, "no crmnl-backup.cfg in there, not a crmnl-backup backup");
            if (temp) fs::remove_all(root, ec);
            return finish(Phase::Failed);
        }
        for (auto& s : c.sections) s.enabled = true;

        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_opened = c;
            s_opened_root = root;
            s_opened_temp = temp;
            s_st.result = path;
        }
        log(Level::Info, "opened " + util::narrow(path.wstring()) + ", " + std::to_string(c.sections.size()) + " sections");
        finish(Phase::Opened);
    }

    static void restore_work(Config c, fs::path root, bool temp, std::vector<bool> pick, fs::path base)
    {
        if (!wait_closed(c.close)) return finish(Phase::Cancelled);
        set_phase(Phase::Scanning);

        std::vector<FileJob> jobs;
        std::vector<fs::path> dirs;
        std::vector<const Section*> chosen;
        std::error_code ec;

        for (size_t i = 0; i < c.sections.size(); i++)
        {
            if (i >= pick.size() || !pick[i]) continue;
            const Section& s = c.sections[i];
            chosen.push_back(&s);
            const fs::path from = root / util::widen(s.name);
            const fs::path target = restore_target(s, base);
            if (target.empty() || !fs::exists(from, ec)) continue;

            const size_t before = jobs.size();
            if (s.file)
            {
                fs::path f = from / target.filename();
                if (fs::exists(f, ec))
                {
                    dirs.push_back(target.parent_path());
                    jobs.push_back({f, target, (uint64_t)fs::file_size(f, ec)});
                }
            }
            else plan_tree(from, target, from, Rules{}, jobs, dirs);
            log(Level::Info, "[" + s.name + "] " + std::to_string(jobs.size() - before) + " files to " + util::narrow(target.wstring()));
        }

        if (!copy_all(jobs, dirs)) return finish(Phase::Cancelled);

        set_phase(Phase::Commands);
        for (auto* s : chosen) run_list(*s, s->restore, root / util::widen(s->name), root);
        if (s_cancel) return finish(Phase::Cancelled);

        if (temp)
        {
            fs::remove_all(root, ec);
            std::lock_guard<std::mutex> lk(s_mtx);
            s_opened = Config{};
            s_opened.sections.clear();
            s_opened_root.clear();
        }
        log(Level::Info, "restore done");
        finish(Phase::Done);
    }

    static void begin(Mode m)
    {
        if (s_thread.joinable()) s_thread.join();
        s_cancel = false;
        s_bytes_done = 0;
        s_files_done = 0;
        s_failed = 0;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st = Status{};
            s_st.mode = m;
            s_st.phase = Phase::Scanning;
        }
        s_running = true;
    }

    void start_backup(const Config& cfg, const fs::path& base)
    {
        if (s_running) return;
        begin(Mode::Backup);
        s_thread = std::thread(backup_work, cfg, base);
    }

    void open_backup(const fs::path& path)
    {
        if (s_running) return;
        begin(Mode::Open);
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_opened = Config{};
            s_opened.sections.clear();
        }
        s_thread = std::thread(open_work, path);
    }

    Config opened()
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        return s_opened;
    }

    void start_restore(const std::vector<bool>& pick, const fs::path& base)
    {
        if (s_running) return;
        Config c;
        fs::path root;
        bool temp;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            if (s_opened_root.empty()) return;
            c = s_opened;
            root = s_opened_root;
            temp = s_opened_temp;
        }
        begin(Mode::Restore);
        s_thread = std::thread(restore_work, c, root, temp, pick, base);
    }

    void cancel() { s_cancel = true; }

    void shutdown()
    {
        s_cancel = true;
        if (s_thread.joinable()) s_thread.join();
        std::error_code ec;
        if (s_opened_temp) fs::remove_all(temp_root(), ec);
    }

    bool running() { return s_running; }

    Status status()
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        Status s = s_st;
        s.bytes_done = std::min<uint64_t>(s_bytes_done, s.bytes_total);
        s.files_done = s_files_done;
        s.failed = s_failed;
        return s;
    }

    size_t log_since(size_t from, std::vector<LogLine>& out)
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        for (size_t i = from; i < s_log.size(); i++) out.push_back(s_log[i]);
        return s_log.size();
    }

    void clear_log()
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_log.clear();
    }
}
