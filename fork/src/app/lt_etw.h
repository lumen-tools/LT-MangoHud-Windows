#pragma once
// System-wide present tracking via ETW (no injection into games).
// Listens to DXGI, D3D9 and DxgKrnl present events for all processes,
// the same sources PresentMon uses.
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

// Frame times (ns) recorded for `pid` since the last call. Clears the queue
// for that pid. Other pids keep only a small backlog.
std::vector<uint64_t> drain(DWORD pid);

// Events Windows dropped because the buffers were full (since start).
unsigned long events_lost();

}
