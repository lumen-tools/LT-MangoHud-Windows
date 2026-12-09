// LT MangoHud Windows: the parts of PresentMon's Qpc.cpp that PresentData uses.
#include "Qpc.h"
#include <windows.h>

namespace pmon::util {
int64_t GetCurrentTimestamp() noexcept
{
    LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart;
}
double GetTimestampFrequencyDouble() noexcept
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart;
}
uint64_t GetTimestampFrequencyUint64() noexcept
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (uint64_t)f.QuadPart;
}
double GetTimestampPeriodSeconds() noexcept { return 1.0 / GetTimestampFrequencyDouble(); }
double TimestampDeltaToSeconds(int64_t start, int64_t end, double period) noexcept
{
    return double(end - start) * period;
}
}
