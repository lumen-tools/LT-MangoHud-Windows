#include "battery.h"
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <batclass.h>
#include <algorithm>
#include <vector>
#include <string>
#include <deque>
#include <numeric>
#include <utility>

BatteryStats Battery_Stats;

// The power draw over the last 30 seconds on battery: { time in ms, watts }. The remaining time is the
// remaining capacity divided by its average, the same as in the MangoHud RTSS overlays, and like MangoHud
// on Linux, which averages the last readings too.
static constexpr ULONGLONG DRAW_WINDOW_MS = 30000;
static std::deque<std::pair<ULONGLONG, float>> draw_window;

static float average_draw(ULONGLONG now, float watts)
{
    if (watts > 0.f)
        draw_window.emplace_back(now, watts);
    while (!draw_window.empty() && now - draw_window.front().first >= DRAW_WINDOW_MS)
        draw_window.pop_front();
    if (draw_window.empty())
        return 0.f;
    double sum = std::accumulate(draw_window.begin(), draw_window.end(), 0.0,
                                 [](double a, const std::pair<ULONGLONG, float>& s) { return a + s.second; });
    return (float)(sum / draw_window.size());
}

// Reads charge rate (mW) and remaining capacity (mWh) from every battery via
// the Windows battery class driver (IOCTL_BATTERY_QUERY_STATUS). No admin needed.
// Returns false if no battery could be read.
static bool query_batteries(long& rate_mw, unsigned long& capacity_mwh, bool& discharging)
{
    rate_mw = 0;
    capacity_mwh = 0;
    discharging = false;
    bool any = false;

    HDEVINFO hdev = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hdev == INVALID_HANDLE_VALUE)
        return false;

    for (DWORD i = 0; i < 8; i++) {
        SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
        if (!SetupDiEnumDeviceInterfaces(hdev, nullptr, &GUID_DEVCLASS_BATTERY, i, &did))
            break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(hdev, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<BYTE> buf(need);
        auto* detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(hdev, &did, detail, need, &need, nullptr))
            continue;

        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        DWORD wait = 0, out = 0;
        BATTERY_QUERY_INFORMATION bqi = {};
        if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &bqi.BatteryTag, sizeof(bqi.BatteryTag), &out, nullptr) &&
            bqi.BatteryTag) {
            BATTERY_WAIT_STATUS bws = {};
            bws.BatteryTag = bqi.BatteryTag;
            BATTERY_STATUS bs = {};
            if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_STATUS, &bws, sizeof(bws), &bs, sizeof(bs), &out, nullptr)) {
                any = true;
                if (bs.Rate != (long)BATTERY_UNKNOWN_RATE)
                    rate_mw += bs.Rate;
                if (bs.Capacity != BATTERY_UNKNOWN_CAPACITY)
                    capacity_mwh += bs.Capacity;
                if (bs.PowerState & BATTERY_DISCHARGING)
                    discharging = true;
            }
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(hdev);
    return any;
}

void BatteryStats::numBattery()
{
    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
        // 128 = no system battery, 255 = unknown
        if (sps.BatteryFlag != 128 && sps.BatteryFlag != 255) {
            batt_count = 1;
            batt_check = true;
        }
    }
}

void BatteryStats::update()
{
    if (!batt_check)
        numBattery();

    if (batt_count < 1)
        return;

    SYSTEM_POWER_STATUS sps;
    if (!GetSystemPowerStatus(&sps))
        return;

    current_percent = sps.BatteryLifePercent != 255 ? (float)sps.BatteryLifePercent : 0.f;

    long rate_mw = 0;
    unsigned long cap_mwh = 0;
    bool discharging = false;
    bool have = query_batteries(rate_mw, cap_mwh, discharging);
    bool on_battery = sps.ACLineStatus == 0 || (have && discharging);

    if (on_battery) {
        current_status = "Discharging";
        // Rate is negative while discharging (mW).
        float watts = have ? (float)(rate_mw < 0 ? -rate_mw : rate_mw) / 1000.f : 0.f;
        // Like on SteamOS: on battery show watts + remaining time. Keep it
        // non-zero so the HUD never falls back to the plug icon on battery.
        current_watt = watts > 0.05f ? watts : 0.1f;

        // Not Windows' own estimate (BatteryLifeTime): it follows a change of the load slowly. It is only used
        // when the battery does not report its capacity or its power draw.
        // Right after unplugging, the battery can still report the charging power for a moment: not counted.
        float draw = average_draw(GetTickCount64(), discharging ? watts : 0.f);
        if (cap_mwh > 0 && draw > 0.f)
            remaining_time = std::min((float)cap_mwh / 1000.f / draw, 5999.f / 60.f); // at most 99:59
        else if (sps.BatteryLifeTime != (DWORD)-1)
            remaining_time = (float)sps.BatteryLifeTime / 3600.f;
        else
            remaining_time = 0;
    } else {
        // On AC power: MangoHud shows the plug icon when the wattage is 0.
        current_status = sps.ACLineStatus == 1 ? "Charging" : "Unknown";
        current_watt = 0;
        remaining_time = 0;
        draw_window.clear(); // unplugged again, the average starts over
    }
}

float BatteryStats::getPower()
{
    return current_watt;
}

float BatteryStats::getPercent()
{
    return current_percent;
}

float BatteryStats::getTimeRemaining()
{
    return remaining_time;
}
