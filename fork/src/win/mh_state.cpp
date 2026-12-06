#include <windows.h>
#include <atomic>
#include <string>
#include "mh_state.h"
#include "../file_utils.h"

static std::atomic<int>       g_claim_api{MH_API_NONE};
static std::atomic<ULONGLONG> g_claim_tick{0};

bool mh_try_claim(int api)
{
    const ULONGLONG now = GetTickCount64();
    const int cur = g_claim_api.load();
    if (cur == api || cur == MH_API_NONE || now - g_claim_tick.load() > 2000) {
        g_claim_api.store(api);
        g_claim_tick.store(now);
        return true;
    }
    return false;
}

bool mh_suspended()
{
    static std::atomic<ULONGLONG> last{0};
    static std::atomic<bool> value{false};
    // Thread-safe one-time init (C++11 magic statics).
    static const std::string marker = [] {
        std::string dir = get_config_dir();
        return dir.empty() ? std::string() : dir + "\\MangoHud\\suspended";
    }();

    const ULONGLONG now = GetTickCount64();
    if (now - last.load() > 1000) {
        last.store(now);
        value.store(!marker.empty() &&
                    GetFileAttributesA(marker.c_str()) != INVALID_FILE_ATTRIBUTES);
    }
    return value.load();
}
