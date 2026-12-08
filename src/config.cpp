#include "config.hpp"

#include <fstream>
#include <sstream>

static std::string trim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string lower(std::string s)
{
    for (auto& ch : s)
        if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
    return s;
}

static bool parse_bool(const std::string& v)
{
    std::string l = lower(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

static void append_list(std::string& list, const std::string& v)
{
    if (v.empty()) return;
    if (!list.empty()) list += ", ";
    list += v;
}

std::vector<std::string> split_list(const std::string& v)
{
    std::vector<std::string> out;
    std::stringstream ss(v);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        item = trim(item);
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

bool load_config(const std::filesystem::path& file, Config& c)
{
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse_config(raw, c);
}

bool parse_config(const std::string& text, Config& c)
{
    std::string raw = text;
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) raw.erase(0, 3);

    c = Config{};
    std::stringstream ss(raw);
    std::string line;
    Section* cur = nullptr;
    while (std::getline(ss, line))
    {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        if (line.front() == '[' && line.back() == ']')
        {
            c.sections.push_back({});
            cur = &c.sections.back();
            cur->name = trim(line.substr(1, line.size() - 2));
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = lower(trim(line.substr(0, eq)));
        std::string val = trim(line.substr(eq + 1));

        if (!cur)
        {
            if (key == "out") c.out = val;
            else if (key == "name") c.name = val;
            else if (key == "zip") c.zip = parse_bool(val);
            else if (key == "keep") c.keep = parse_bool(val);
            else if (key == "close") append_list(c.close, val);
            else if (key == "exclude") append_list(c.exclude, val);
            continue;
        }

        if (key == "src") cur->src = val;
        else if (key == "enabled") cur->enabled = parse_bool(val);
        else if (key == "file") cur->file = parse_bool(val);
        else if (key == "info") cur->info = val;
        else if (key == "restore") cur->restore.push_back(val);
        else if (key == "only") append_list(cur->only, val);
        else if (key == "skip") append_list(cur->skip, val);
        else if (key == "exclude") append_list(cur->exclude, val);
        else if (key == "require") append_list(cur->require, val);
        else if (key == "run") cur->run.push_back(val);
    }
    return true;
}

static const char* HEADER =
    "# crmnl-backup config, edited by the app but fine to edit by hand\n"
    "#\n"
    "# out, name, zip, keep, close (wait for these exes), exclude (names skipped everywhere)\n"
    "# [section] = folder in the backup\n"
    "#   src, enabled, info, only, skip, exclude, require\n"
    "#   run = command after backup, restore = command after restore, {dir} = section folder\n";

std::string config_text(const Config& c)
{
    std::ostringstream o;
    o << HEADER << "\n";
    o << "out = " << c.out << "\n";
    o << "name = " << c.name << "\n";
    o << "zip = " << (c.zip ? "yes" : "no") << "\n";
    o << "keep = " << (c.keep ? "yes" : "no") << "\n";
    if (!c.close.empty()) o << "close = " << c.close << "\n";
    if (!c.exclude.empty()) o << "exclude = " << c.exclude << "\n";

    for (auto& s : c.sections)
    {
        o << "\n[" << s.name << "]\n";
        if (!s.enabled) o << "enabled = no\n";
        if (!s.info.empty()) o << "info = " << s.info << "\n";
        if (!s.src.empty()) o << "src = " << s.src << "\n";
        if (s.file) o << "file = yes\n";
        if (!s.only.empty()) o << "only = " << s.only << "\n";
        if (!s.skip.empty()) o << "skip = " << s.skip << "\n";
        if (!s.exclude.empty()) o << "exclude = " << s.exclude << "\n";
        if (!s.require.empty()) o << "require = " << s.require << "\n";
        for (auto& r : s.run)
            if (!trim(r).empty()) o << "run = " << r << "\n";
        for (auto& r : s.restore)
            if (!trim(r).empty()) o << "restore = " << r << "\n";
    }
    return o.str();
}

bool save_config(const std::filesystem::path& file, const Config& c)
{
    std::string text = config_text(c);
    std::string crlf;
    crlf.reserve(text.size() + text.size() / 20);
    for (char ch : text)
    {
        if (ch == '\n') crlf += '\r';
        crlf += ch;
    }

    std::filesystem::path tmp = file;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(crlf.data(), (std::streamsize)crlf.size());
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

static const char* DEFAULT_CFG = R"cfg(
out = %USERPROFILE%\Desktop
name = backup
zip = yes
keep = no
close = firefox.exe
exclude = node_modules

[documents]
info = your documents folder
src = %USERPROFILE%\Documents

[pictures]
info = your pictures folder
src = %USERPROFILE%\Pictures

[desktop]
info = everything on your desktop
src = %USERPROFILE%\Desktop

[downloads]
info = your downloads, often big
enabled = no
src = %USERPROFILE%\Downloads

[videos]
info = your videos, often big
enabled = no
src = %USERPROFILE%\Videos

[music]
info = your music folder
enabled = no
src = %USERPROFILE%\Music

[firefox]
info = firefox profile: logins, bookmarks, history, extensions
src = %APPDATA%\Mozilla\Firefox
exclude = Crash Reports, Pending Pings

[windows settings]
info = dark mode, accent color, taskbar, explorer, mouse, keyboard, wallpaper
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize" "{dir}\personalize.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\DWM" "{dir}\dwm.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent" "{dir}\accent.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced" "{dir}\explorer.reg" /y
run = reg export "HKCU\Control Panel\Mouse" "{dir}\mouse.reg" /y
run = reg export "HKCU\Control Panel\Keyboard" "{dir}\keyboard.reg" /y
run = if exist "%APPDATA%\Microsoft\Windows\Themes\TranscodedWallpaper" copy /y "%APPDATA%\Microsoft\Windows\Themes\TranscodedWallpaper" "{dir}\wallpaper.jpg"
restore = for %f in ("{dir}\*.reg") do reg import "%f"
restore = @wallpaper {dir}\wallpaper.jpg
restore = taskkill /f /im explorer.exe & start "" explorer.exe

[apps]
info = list of installed apps, reinstalled with winget on restore
run = winget export -o "{dir}\apps.json" --accept-source-agreements --disable-interactivity
restore = winget import -i "{dir}\apps.json" --accept-package-agreements --accept-source-agreements --ignore-unavailable --disable-interactivity

[wifi]
info = saved wifi networks, passwords only when run as admin
enabled = no
run = netsh wlan export profile key=clear folder="{dir}"
restore = for %f in ("{dir}\*.xml") do netsh wlan add profile filename="%f" user=current
)cfg";

Config default_config()
{
    Config c;
    parse_config(DEFAULT_CFG, c);
    return c;
}
