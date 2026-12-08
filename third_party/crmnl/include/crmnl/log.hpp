#pragma once

namespace crmnl::log
{
    void set_console(bool on, const char* title = "crmnl");
    bool console();
    // log file, only written while the console is on, nullptr turns it off
    void set_file(const char* path);
    void print(const char* fmt, ...);
}

#ifdef CRMNL_NO_LOG
#define CRMNL_LOG(...) ((void)0)
#else
#define CRMNL_LOG(...) ::crmnl::log::print(__VA_ARGS__)
#endif
