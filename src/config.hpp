#pragma once
#include <filesystem>
#include <string>
#include <vector>

struct Section
{
    std::string name;
    bool enabled = true;
    std::string src, only, skip, exclude, require;
    std::vector<std::string> run;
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
bool load_config(const std::filesystem::path& file, Config& c);
bool save_config(const std::filesystem::path& file, const Config& c);
