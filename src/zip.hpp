#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace zip
{
    struct Progress
    {
        std::function<void(uint64_t total)> start;
        std::function<void(uint64_t bytes)> step;
        std::function<bool()> cancelled;
    };

    bool create(const std::filesystem::path& out, const std::filesystem::path& root, const std::vector<std::filesystem::path>& names,
                const Progress& p, std::string& err);
    bool extract(const std::filesystem::path& zip, const std::filesystem::path& dest, const Progress& p, std::string& err);
}
