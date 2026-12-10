// LT MangoHud Windows: minimal stand-in for PresentMon's logging framework.
// PresentData only logs diagnostics; the app does not need them, so every
// log call compiles to an object that ignores what is passed to it.
#pragma once
#include <string>
#include <windows.h>

namespace pmon::util::log {
enum class Level { None, Fatal, Error, Warning, Info, Performance, Debug, Verbose };
struct NullEntry {
    template<class T> NullEntry& note(T&&) { return *this; }
    template<class T> NullEntry& watch(const char*, T&&) { return *this; }
    NullEntry& hr(HRESULT) { return *this; }
    NullEntry& hr() { return *this; }
    explicit operator bool() const { return false; }
};
struct GlobalPolicy {
    static GlobalPolicy& Get() { static GlobalPolicy p; return p; }
    Level GetLogLevel() const { return Level::Error; }
};
}

#define pmlog_(lvl) ::pmon::util::log::NullEntry{}
#define pmlog_error(...) ::pmon::util::log::NullEntry{}
#define pmlog_warn(...)  ::pmon::util::log::NullEntry{}
#define pmlog_info(...)  ::pmon::util::log::NullEntry{}
#define pmlog_dbg(...)   ::pmon::util::log::NullEntry{}
#define pmwatch(x) watch(#x, (x))
