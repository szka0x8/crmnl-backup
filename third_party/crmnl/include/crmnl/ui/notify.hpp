#pragma once

struct ImVec2;

namespace crmnl::notify
{
    enum class Type
    {
        Success,
        Info,
        Error,
    };

    // safe from any thread
    void push(Type type, const char* fmt, ...);

    // render thread, anchor is the menu's top left corner, visible 0 to 1 fades the toasts with the menu (0 only keeps their timers running)
    void draw(const ImVec2& anchor, float visible = 1.f);
}
