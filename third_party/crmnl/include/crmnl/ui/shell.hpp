#pragma once
#include <imgui.h>
#include <functional>

namespace crmnl::ui
{
    struct Tab
    {
        const char* name;
        void (*draw)();
    };

    // the whole menu frame: sidebar with logo and tabs, build line, waves, page area
    struct Shell
    {
        const char* window;  // imgui window name, also used for the fade
        const char* logo;    // ">crmnl"
        const char* sub;     // "schedule1_"
        const Tab* tabs;
        int tab_count;
        // optional small pill above the build line, return nullptr to hide it
        const char* (*badge)(ImU32* color) = nullptr;
    };

    // date defaults to the build date of whoever includes this
    void draw_shell(const Shell& shell, float alpha, const char* date = __DATE__);

    // extra tabs under the built in ones, owner is only a tag so remove_tabs can take them all back (a script).
    // draw runs inside the page like a normal tab. the list scrolls in the sidebar when it gets long
    void add_tab(const char* name, std::function<void()> draw, void* owner);
    void remove_tabs(void* owner);

    // top left of the menu, notifications hang above it, valid even before the first draw
    ImVec2 shell_anchor();
    // current size of the menu in layout units (what WIN_W / WIN_H in theme are), changes when the user resizes it
    ImVec2 shell_size();
}
