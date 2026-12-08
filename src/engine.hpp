#pragma once
#include "config.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace engine
{
    enum class Mode
    {
        None,
        Backup,
        Open,
        Restore,
    };

    enum class Phase
    {
        Idle,
        Waiting,
        Extracting,
        Scanning,
        Copying,
        Commands,
        Zipping,
        Opened,
        Done,
        Failed,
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
        Mode mode = Mode::None;
        Phase phase = Phase::Idle;
        std::string current;
        std::string waiting_for;
        uint64_t files_total = 0, files_done = 0;
        uint64_t bytes_total = 0, bytes_done = 0;
        uint64_t failed = 0;
        int warnings = 0;
        std::filesystem::path result;
    };

    void start_backup(const Config& cfg, const std::filesystem::path& base);
    void open_backup(const std::filesystem::path& path);
    Config opened();
    void start_restore(const std::vector<bool>& pick, const std::filesystem::path& base);

    void cancel();
    void shutdown();
    bool running();
    Status status();
    size_t log_since(size_t from, std::vector<LogLine>& out);
    void clear_log();

    std::filesystem::path restore_target(const Section& s, const std::filesystem::path& base);
}
