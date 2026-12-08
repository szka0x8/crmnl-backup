#pragma once
#include <filesystem>
#include <string>
#include <vector>

struct Section
{
    std::string name;
    bool enabled = true;
    bool file = false;
    std::string info, group;
    std::string src, only, skip, exclude, require;
    std::vector<std::string> run, restore;
};

struct Config
{
    std::string out = "%USERPROFILE%\\Desktop";
    std::string name = "backup";
    bool zip = true;
    bool keep = false;
    std::string close, exclude;
    std::vector<Section> sections;
};

std::vector<std::string> split_list(const std::string& v);
Config default_config();
bool sync_builtin(Config& c);
std::string config_text(const Config& c);
bool parse_config(const std::string& text, Config& c);
bool load_config(const std::filesystem::path& file, Config& c);
bool save_config(const std::filesystem::path& file, const Config& c);
