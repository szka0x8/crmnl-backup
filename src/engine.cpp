#include "engine.hpp"
#include "util.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace engine
{
    static std::mutex s_mtx;
    static Status s_st;
    static std::vector<LogLine> s_log;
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

    struct Rules
    {
        std::vector<std::wstring> exclude, skip;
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

    static int run_cmd(const std::wstring& cmd)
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

    static std::wstring replace_all(std::wstring s, const std::wstring& from, const std::wstring& to)
    {
        for (size_t pos = 0; (pos = s.find(from, pos)) != std::wstring::npos; pos += to.size()) s.replace(pos, from.size(), to);
        return s;
    }

    static std::vector<std::wstring> wlist(const std::string& v, bool low, bool rel)
    {
        std::vector<std::wstring> out;
        for (auto& x : split_list(v))
        {
            std::wstring w = util::widen(x);
            if (rel) w = norm_rel(w);
            else if (low) w = util::lower(w);
            out.push_back(w);
        }
        return out;
    }

    struct Planned
    {
        const Section* sec;
        fs::path dest;
    };

    static void work(Config cfg, fs::path base)
    {
        auto finish = [](Phase p) {
            set_phase(p);
            set_current("");
            s_running = false;
        };

        auto close = wlist(cfg.close, true, false);
        if (!close.empty())
        {
            for (;;)
            {
                if (s_cancel) return finish(Phase::Cancelled);
                auto r = running_of(close);
                if (r.empty()) break;
                std::string names;
                for (auto& x : r) names += (names.empty() ? "" : ", ") + util::narrow(x);
                {
                    std::lock_guard<std::mutex> lk(s_mtx);
                    s_st.phase = Phase::Waiting;
                    s_st.waiting_for = names;
                }
                Sleep(500);
            }
        }

        const std::string stamp = cfg.name + "-" + util::today();
        const fs::path out_dir = util::expand(cfg.out);
        const fs::path stage = out_dir / util::widen(stamp);
        const fs::path zip = out_dir / util::widen(stamp + ".zip");

        set_phase(Phase::Scanning);
        log(Level::Info, "backup to " + util::narrow(stage.wstring()));
        std::error_code ec;
        if (fs::exists(stage, ec))
        {
            log(Level::Info, "removing old " + util::narrow(stage.wstring()));
            fs::remove_all(stage, ec);
        }
        fs::create_directories(stage, ec);
        if (ec)
        {
            log(Level::Error, "can't create " + util::narrow(stage.wstring()) + " (" + ec.message() + ")");
            return finish(Phase::Done);
        }

        const auto global_ex = wlist(cfg.exclude, true, false);
        std::vector<FileJob> jobs;
        std::vector<fs::path> dirs;
        std::vector<Planned> planned;

        for (auto& sec : cfg.sections)
        {
            if (!sec.enabled || sec.name.empty()) continue;
            if (s_cancel) return finish(Phase::Cancelled);
            set_current("scanning " + sec.name);
            const fs::path dest = stage / util::widen(sec.name);
            planned.push_back({&sec, dest});
            dirs.push_back(dest);
            if (sec.src.empty()) continue;

            fs::path src = util::expand(sec.src);
            if (src.is_relative()) src = base / src;
            if (!fs::exists(src, ec))
            {
                log(Level::Warn, "[" + sec.name + "] source missing: " + util::narrow(src.wstring()));
                continue;
            }

            Rules r;
            r.exclude = global_ex;
            for (auto& x : wlist(sec.exclude, true, false)) r.exclude.push_back(x);
            r.skip = wlist(sec.skip, false, true);

            const size_t before = jobs.size();
            auto only = split_list(sec.only);
            if (only.empty())
            {
                if (fs::is_directory(src, ec)) plan_tree(src, dest, src, r, jobs, dirs);
                else jobs.push_back({src, dest / src.filename(), (uint64_t)fs::file_size(src, ec)});
            }
            else
            {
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
            }

            uint64_t sz = 0;
            for (size_t i = before; i < jobs.size(); i++) sz += jobs[i].size;
            log(Level::Info, "[" + sec.name + "] " + std::to_string(jobs.size() - before) + " files, " + util::size_str(sz));
        }

        uint64_t total = 0;
        for (auto& j : jobs) total += j.size;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.files_total = jobs.size();
            s_st.bytes_total = total;
            s_st.phase = Phase::Copying;
        }

        for (auto& d : dirs) fs::create_directories(d, ec);

        for (auto& j : jobs)
        {
            if (s_cancel) return finish(Phase::Cancelled);
            set_current(util::narrow(j.from.wstring()));
            copy_one(j);
        }

        set_phase(Phase::Commands);
        for (auto& p : planned)
        {
            for (auto& r : p.sec->run)
            {
                if (s_cancel) return finish(Phase::Cancelled);
                std::wstring cmd = util::widen(r);
                cmd = replace_all(replace_all(cmd, L"{dir}", p.dest.wstring()), L"{backup}", stage.wstring());
                cmd = util::expand(util::narrow(cmd)).wstring();
                set_current(util::narrow(cmd));
                if (run_cmd(cmd) != 0) log(Level::Warn, "[" + p.sec->name + "] command failed: " + util::narrow(cmd));
            }
            for (auto& req : split_list(p.sec->require))
                if (!fs::exists(p.dest / util::widen(req), ec)) log(Level::Warn, "[" + p.sec->name + "] REQUIRED FILE MISSING: " + req);
        }

        bool zipped = false;
        if (cfg.zip)
        {
            set_phase(Phase::Zipping);
            set_current(util::narrow(zip.wstring()));
            fs::remove(zip, ec);
            std::wstring cmd = L"tar -a -c -f \"" + zip.wstring() + L"\" -C \"" + stage.wstring() + L"\"";
            for (auto& p : planned) cmd += L" \"" + p.dest.filename().wstring() + L"\"";
            zipped = run_cmd(cmd) == 0 && fs::exists(zip, ec);
            if (s_cancel)
            {
                fs::remove(zip, ec);
                return finish(Phase::Cancelled);
            }
            if (!zipped) log(Level::Warn, "zipping failed, files are still in " + util::narrow(stage.wstring()));
            else if (!cfg.keep) fs::remove_all(stage, ec);
        }

        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st.zipped = zipped;
            s_st.result = zipped ? zip : stage;
        }
        log(Level::Info, "done: " + util::narrow((zipped ? zip : stage).wstring()) + (zipped ? " (" + util::size_str(fs::file_size(zip, ec)) + ")" : ""));
        finish(Phase::Done);
    }

    void start(const Config& cfg, const fs::path& base)
    {
        if (s_running) return;
        if (s_thread.joinable()) s_thread.join();
        s_cancel = false;
        s_bytes_done = 0;
        s_files_done = 0;
        s_failed = 0;
        {
            std::lock_guard<std::mutex> lk(s_mtx);
            s_st = Status{};
            s_st.phase = Phase::Scanning;
        }
        s_running = true;
        s_thread = std::thread(work, cfg, base);
    }

    void cancel() { s_cancel = true; }

    void shutdown()
    {
        s_cancel = true;
        if (s_thread.joinable()) s_thread.join();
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
