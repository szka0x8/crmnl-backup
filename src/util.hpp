#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace util
{
    std::wstring widen(const std::string& s);
    std::string narrow(const std::wstring& s);
    std::wstring lower(std::wstring s);
    std::filesystem::path expand(const std::string& utf8);
    std::filesystem::path exe_path();
    std::filesystem::path exe_dir();
    std::string portable(const std::string& path);
    std::string size_str(unsigned long long bytes);
    std::string today();

    std::string pick_folder(void* owner, const std::string& start);
    std::string pick_file(void* owner, const std::string& start);
    std::vector<std::string> pick_many(void* owner, bool folders, const std::string& start = "");
    void reveal(const std::filesystem::path& p);
}
