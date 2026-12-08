#pragma once
#include "config.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace engine
{
    enum class Phase
    {
        Idle,
        Waiting,
        Scanning,
        Copying,
        Commands,
        Zipping,
        Done,
        Cancelled,
    };

    enum class Level
    {
        Info,
        Warn,
        Error,
    };

    struct LogLine
    {
        Level level;
        std::string text;
    };

    struct Status
    {
        Phase phase = Phase::Idle;
        std::string current;
        std::string waiting_for;
        uint64_t files_total = 0, files_done = 0;
        uint64_t bytes_total = 0, bytes_done = 0;
        uint64_t failed = 0;
        int warnings = 0;
        std::filesystem::path result;
        bool zipped = false;
    };

    void start(const Config& cfg, const std::filesystem::path& base);
    void cancel();
    void shutdown();
    bool running();
    Status status();
    size_t log_since(size_t from, std::vector<LogLine>& out);
    void clear_log();
}
