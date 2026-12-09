// LT MangoHud Windows: stand-in for PresentMon's PrecisionWaiter. It is only
// used to pace playback of recorded .etl files, which this app never does.
#pragma once
#include <windows.h>
#include "Qpc.h"

namespace pmon::util {
class PrecisionWaiter {
public:
    explicit PrecisionWaiter(double = 0.0) {}
    void Wait(double seconds) noexcept { if (seconds > 0) Sleep((DWORD)(seconds * 1000.0)); }
};
}
