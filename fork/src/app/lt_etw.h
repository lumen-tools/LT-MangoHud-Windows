#pragma once
// System-wide frame tracking via ETW (no injection into games), using
// PresentMon's PresentData library.
#include <windows.h>
#include <cstdint>
#include <vector>

// lt_app.cpp: keep stack for the crash handler on the calling thread.
void lt_reserve_crash_stack();

namespace lt_etw {

enum class start_result { ok, access_denied, failed };

start_result start();
void stop();

// Number of presents by this process during the last second.
int presents_last_second(DWORD pid);

// The same without what was painted by the CPU (GDI): only frames drawn with Direct3D, OpenGL or Vulkan.
int frames_3d_last_second(DWORD pid);

// Frame times (ns) recorded for `pid` since the last call: the time between
// frames shown on screen, like MangoHud on SteamOS; where Windows gives no
// display information, the time between presents (`*shown` is then false).
// Clears the queues for that pid. Other pids keep only a small backlog.
std::vector<uint64_t> drain(DWORD pid, bool* shown = nullptr);

// Events Windows dropped because the buffers were full (since start).
unsigned long events_lost();

// True while frames cannot be counted because the ETW session hangs or is being started again: a game that was seen
// before is then still a game.
bool troubled();

}
