#include "util.hpp"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdio>

namespace util
{
    std::wstring widen(const std::string& s)
    {
        if (s.empty()) return {};
        int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(len, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), len);
        return w;
    }

    std::string narrow(const std::wstring& s)
    {
        if (s.empty()) return {};
        int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string u(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), u.data(), len, nullptr, nullptr);
        return u;
    }

    std::wstring lower(std::wstring s)
    {
        if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
        return s;
    }

    std::filesystem::path expand(const std::string& utf8)
    {
        std::wstring w = widen(utf8);
        DWORD len = ExpandEnvironmentStringsW(w.c_str(), nullptr, 0);
        if (!len) return w;
        std::wstring out(len, L'\0');
        ExpandEnvironmentStringsW(w.c_str(), out.data(), len);
        while (!out.empty() && out.back() == L'\0') out.pop_back();
        return out;
    }

    std::string portable(const std::string& path)
    {
        const char* vars[] = {"%LOCALAPPDATA%", "%APPDATA%", "%USERPROFILE%"};
        const std::wstring low = lower(widen(path));
        for (const char* v : vars)
        {
            std::wstring base = lower(expand(v).wstring());
            if (base.empty() || base.front() == L'%') continue;
            if (low.size() >= base.size() && low.compare(0, base.size(), base) == 0 &&
                (low.size() == base.size() || low[base.size()] == L'\\'))
                return std::string(v) + narrow(widen(path).substr(base.size()));
        }
        return path;
    }

    std::filesystem::path exe_path()
    {
        std::wstring buf(MAX_PATH, L'\0');
        for (;;)
        {
            DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
            if (n < buf.size())
            {
                buf.resize(n);
                return buf;
            }
            buf.resize(buf.size() * 2);
        }
    }

    std::filesystem::path exe_dir() { return exe_path().parent_path(); }

    std::string size_str(unsigned long long b)
    {
        char buf[32];
        if (b >= (1ull << 30)) snprintf(buf, sizeof(buf), "%.2f GB", b / double(1ull << 30));
        else if (b >= (1ull << 20)) snprintf(buf, sizeof(buf), "%.1f MB", b / double(1ull << 20));
        else snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
        return buf;
    }

    std::string today()
    {
        SYSTEMTIME t;
        GetLocalTime(&t);
        char buf[16];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay);
        return buf;
    }

    static std::string pick(void* owner, const std::string& start, bool folder)
    {
        std::string result;
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;

        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? static_cast<DWORD>(FOS_PICKFOLDERS) : 0u));

        std::filesystem::path sp = expand(start);
        std::error_code ec;
        if (!start.empty() && !std::filesystem::is_directory(sp, ec)) sp = sp.parent_path();
        if (!start.empty() && std::filesystem::is_directory(sp, ec))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(sp.c_str(), nullptr, IID_PPV_ARGS(&item))))
            {
                dlg->SetFolder(item);
                item->Release();
            }
        }

        if (SUCCEEDED(dlg->Show((HWND)owner)))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)))
            {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
                {
                    result = narrow(p);
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        }
        dlg->Release();
        return result;
    }

    std::string pick_folder(void* owner, const std::string& start) { return pick(owner, start, true); }
    std::string pick_file(void* owner, const std::string& start) { return pick(owner, start, false); }

    std::vector<std::string> pick_many(void* owner, bool folders, const std::string& start)
    {
        std::vector<std::string> out;
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return out;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | (folders ? static_cast<DWORD>(FOS_PICKFOLDERS) : 0u));
        std::error_code ec;
        std::filesystem::path sp = expand(start);
        if (!start.empty() && std::filesystem::is_directory(sp, ec))
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(sp.c_str(), nullptr, IID_PPV_ARGS(&item))))
            {
                dlg->SetFolder(item);
                item->Release();
            }
        }
        if (SUCCEEDED(dlg->Show((HWND)owner)))
        {
            IShellItemArray* items = nullptr;
            if (SUCCEEDED(dlg->GetResults(&items)))
            {
                DWORD n = 0;
                items->GetCount(&n);
                for (DWORD i = 0; i < n; i++)
                {
                    IShellItem* item = nullptr;
                    if (FAILED(items->GetItemAt(i, &item))) continue;
                    PWSTR p = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)))
                    {
                        out.push_back(narrow(p));
                        CoTaskMemFree(p);
                    }
                    item->Release();
                }
                items->Release();
            }
        }
        dlg->Release();
        return out;
    }

    void reveal(const std::filesystem::path& p)
    {
        std::wstring args = L"/select,\"" + p.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }
}
