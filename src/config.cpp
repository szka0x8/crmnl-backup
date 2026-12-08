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
        else if (key == "group") cur->group = val;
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
        if (!s.group.empty()) o << "group = " << s.group << "\n";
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
close = firefox.exe, thunderbird.exe
exclude = node_modules

[Documents]
group = files
src = %USERPROFILE%\Documents

[Pictures]
group = files
src = %USERPROFILE%\Pictures

[Desktop]
group = files
src = %USERPROFILE%\Desktop

[Downloads]
group = files
info = often big
enabled = no
src = %USERPROFILE%\Downloads

[Videos]
group = files
info = often big
enabled = no
src = %USERPROFILE%\Videos

[Music]
group = files
enabled = no
src = %USERPROFILE%\Music

[Firefox]
group = apps
info = logins, bookmarks, history, extensions
src = %APPDATA%\Mozilla\Firefox
exclude = Crash Reports, Pending Pings

[Thunderbird]
group = apps
info = mail, accounts, address book
src = %APPDATA%\Thunderbird
exclude = Crash Reports, Pending Pings

[Chrome bookmarks]
group = apps
info = sign in to Chrome to get passwords back
src = %LOCALAPPDATA%\Google\Chrome\User Data\Default\Bookmarks

[Edge bookmarks]
group = apps
info = sign in to Edge to get passwords back
src = %LOCALAPPDATA%\Microsoft\Edge\User Data\Default\Bookmarks

[Brave bookmarks]
group = apps
info = sign in to Brave to get passwords back
src = %LOCALAPPDATA%\BraveSoftware\Brave-Browser\User Data\Default\Bookmarks

[Steam]
group = apps
info = game settings and local saves
src = %ProgramFiles(x86)%\Steam\userdata

[Minecraft worlds]
group = apps
src = %APPDATA%\.minecraft\saves

[osu!]
group = apps
info = songs, skins, scores, often big
enabled = no
src = %LOCALAPPDATA%\osu!

[OBS Studio]
group = apps
info = scenes, profiles, settings
src = %APPDATA%\obs-studio
exclude = logs, crashes, plugin_config

[VS Code]
group = apps
info = settings, keybindings, snippets
src = %APPDATA%\Code\User
exclude = workspaceStorage, globalStorage, History

[Notepad++]
group = apps
info = settings and open tabs
src = %APPDATA%\Notepad++

[Windows Terminal]
group = apps
info = settings
src = %LOCALAPPDATA%\Packages\Microsoft.WindowsTerminal_8wekyb3d8bbwe\LocalState

[VLC]
group = apps
info = settings
src = %APPDATA%\vlc

[OpenTabletDriver]
group = apps
info = tablet settings
src = %LOCALAPPDATA%\OpenTabletDriver

[Git]
group = apps
info = name, email, settings
src = %USERPROFILE%\.gitconfig

[SSH keys]
group = apps
info = keys for github and servers
src = %USERPROFILE%\.ssh

[Windows config]
group = windows
info = dark mode, colors, taskbar, explorer, mouse, keyboard, wallpaper
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize" "{dir}\personalize.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\DWM" "{dir}\dwm.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent" "{dir}\accent.reg" /y
run = reg export "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced" "{dir}\explorer.reg" /y
run = reg export "HKCU\Control Panel\Mouse" "{dir}\mouse.reg" /y
run = reg export "HKCU\Control Panel\Keyboard" "{dir}\keyboard.reg" /y
run = @wallpaper-save {dir}
restore = for %f in ("{dir}\*.reg") do reg import "%f"
restore = @wallpaper-load {dir}
restore = taskkill /f /im explorer.exe & timeout /t 3 /nobreak >nul & tasklist /fi "imagename eq explorer.exe" | find /i "explorer.exe" >nul || start "" explorer.exe

[Installed apps]
group = windows
info = reinstalled automatically on restore (apps from winget)
run = winget export -o "{dir}\apps.json" --accept-source-agreements --disable-interactivity
restore = winget import -i "{dir}\apps.json" --accept-package-agreements --accept-source-agreements --ignore-unavailable --disable-interactivity

[Wi-Fi]
group = windows
info = saved networks and passwords
enabled = no
run = netsh wlan export profile key=clear folder="{dir}"
restore = for %f in ("{dir}\*.xml") do netsh wlan add profile filename="%f" user=current
)cfg";

Config default_config()
{
    Config c;
    parse_config(DEFAULT_CFG, c);
    for (auto& s : c.sections) s.enabled = false;
    return c;
}

static bool builtin_group(const std::string& g) { return g == "files" || g == "apps" || g == "windows"; }

static std::string renamed(const std::string& name)
{
    if (name == "Windows look and settings") return "Windows config";
    return name;
}

bool sync_builtin(Config& c)
{
    const Config d = default_config();
    std::vector<Section> out;
    for (const auto& def : d.sections)
    {
        Section s = def;
        for (const auto& cur : c.sections)
            if (builtin_group(cur.group) && renamed(cur.name) == def.name) s.enabled = cur.enabled;
        out.push_back(s);
    }
    for (const auto& cur : c.sections)
        if (!builtin_group(cur.group)) out.push_back(cur);

    const bool changed = config_text(Config{c.out, c.name, c.zip, c.keep, c.close, c.exclude, out}) != config_text(c);
    c.sections = out;
    return changed;
}
