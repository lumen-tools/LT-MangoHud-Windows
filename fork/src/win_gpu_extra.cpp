#include "win_gpu_extra.h"
#include <pdh.h>
#include <string>
#include <vector>
#include <map>
#include <cwctype>
#include <cstring>
#include <spdlog/spdlog.h>

#include "thirdparty/igcl_api.h"

// ===========================================================================
// GPU load from Windows performance counters ("GPU Engine")
// Instance names look like: pid_1234_luid_0x00000000_0x0000C3D1_phys_0_eng_0_engtype_3D
// Load of an adapter = busiest engine type, summed over all processes
// (this is what Task Manager shows).
// ===========================================================================
namespace {
std::mutex g_pdh_mtx;
PDH_HQUERY g_pdh_query = nullptr;
PDH_HCOUNTER g_pdh_counter = nullptr;
int g_pdh_state = 0;            // 0 = not tried, 1 = ok, -1 = unavailable
ULONGLONG g_pdh_last = 0;
std::map<std::string, int> g_pdh_loads;   // "0xHIGH_0xLOW" -> load %
}

static std::string luid_key(LUID l)
{
    char b[48];
    snprintf(b, sizeof(b), "0x%08lx_0x%08lx", (unsigned long)l.HighPart, (unsigned long)l.LowPart);
    return b;
}

int lt_gpu_load_pdh(LUID luid)
{
    std::lock_guard<std::mutex> lk(g_pdh_mtx);
    if (g_pdh_state == 0) {
        g_pdh_state = -1;
        if (PdhOpenQueryW(nullptr, 0, &g_pdh_query) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(g_pdh_query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g_pdh_counter) == ERROR_SUCCESS &&
            PdhCollectQueryData(g_pdh_query) == ERROR_SUCCESS) {
            g_pdh_state = 1;
            g_pdh_last = GetTickCount64();
        }
    }
    if (g_pdh_state < 0) return -1;

    ULONGLONG now = GetTickCount64();
    if (now - g_pdh_last >= 400) {   // rate counter: needs some time between samples
        g_pdh_last = now;
        if (PdhCollectQueryData(g_pdh_query) == ERROR_SUCCESS) {
            DWORD size = 0, count = 0;
            PdhGetFormattedCounterArrayW(g_pdh_counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
            if (size) {
                std::vector<BYTE> buf(size);
                auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
                if (PdhGetFormattedCounterArrayW(g_pdh_counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) == ERROR_SUCCESS) {
                    std::map<std::string, std::map<std::string, double>> sums; // luid -> engtype -> %
                    for (DWORD i = 0; i < count; i++) {
                        if (!items[i].szName || items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
                        std::wstring n = items[i].szName;
                        for (auto& c : n) c = (wchar_t)towlower(c);
                        size_t a = n.find(L"luid_");
                        size_t e = n.find(L"engtype_");
                        if (a == std::wstring::npos || e == std::wstring::npos) continue;
                        size_t a_end = n.find(L"_phys", a);
                        if (a_end == std::wstring::npos) continue;
                        std::wstring lw = n.substr(a + 5, a_end - (a + 5));
                        std::wstring tw = n.substr(e + 8);
                        sums[std::string(lw.begin(), lw.end())][std::string(tw.begin(), tw.end())] += items[i].FmtValue.doubleValue;
                    }
                    g_pdh_loads.clear();
                    for (auto& [l, types] : sums) {
                        double best = 0;
                        for (auto& [t, v] : types) best = v > best ? v : best;
                        g_pdh_loads[l] = best > 100 ? 100 : (int)(best + 0.5);
                    }
                }
            }
        }
    }
    auto it = g_pdh_loads.find(luid_key(luid));
    return it != g_pdh_loads.end() ? it->second : 0;
}

// ===========================================================================
// WinGpuExtra
// ===========================================================================
WinGpuExtra::WinGpuExtra(uint32_t vendor_id, uint32_t device_id, LUID l)
    : vendor(vendor_id), device(device_id), luid(l)
{
    if (vendor == 0x8086) {
        igcl_ok = init_igcl();
        SPDLOG_INFO("Intel IGCL {}", igcl_ok ? "available" : "not available");
    }
    caps.set(LT_CAP_LOAD, lt_gpu_load_pdh(luid) >= 0);
}

WinGpuExtra::~WinGpuExtra()
{
    // Interfaces are released on process exit; IGCL may be in use by other threads.
}

// --------------------------------------------------------------- Intel IGCL
static double igcl_value(const ctl_oc_telemetry_item_t& it)
{
    switch (it.type) {
    case CTL_DATA_TYPE_INT8:   return it.value.data8;
    case CTL_DATA_TYPE_UINT8:  return it.value.datau8;
    case CTL_DATA_TYPE_INT16:  return it.value.data16;
    case CTL_DATA_TYPE_UINT16: return it.value.datau16;
    case CTL_DATA_TYPE_INT32:  return it.value.data32;
    case CTL_DATA_TYPE_UINT32: return it.value.datau32;
    case CTL_DATA_TYPE_INT64:  return (double)it.value.data64;
    case CTL_DATA_TYPE_UINT64: return (double)it.value.datau64;
    case CTL_DATA_TYPE_FLOAT:  return it.value.datafloat;
    case CTL_DATA_TYPE_DOUBLE: return it.value.datadouble;
    default: return 0;
    }
}

static ctl_pfnPowerTelemetryGet_t p_ctlPowerTelemetryGet = nullptr;

bool WinGpuExtra::init_igcl()
{
    HMODULE lib = LoadLibraryExW(L"ControlLib.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) return false;
    auto p_init = (ctl_pfnInit_t)(void*)GetProcAddress(lib, "ctlInit");
    auto p_enum = (ctl_pfnEnumerateDevices_t)(void*)GetProcAddress(lib, "ctlEnumerateDevices");
    auto p_props = (ctl_pfnGetDeviceProperties_t)(void*)GetProcAddress(lib, "ctlGetDeviceProperties");
    p_ctlPowerTelemetryGet = (ctl_pfnPowerTelemetryGet_t)(void*)GetProcAddress(lib, "ctlPowerTelemetryGet");
    if (!p_init || !p_enum || !p_props || !p_ctlPowerTelemetryGet) { FreeLibrary(lib); return false; }

    ctl_init_args_t args = {};
    args.Size = sizeof(args);
    args.Version = 0;
    args.AppVersion = CTL_MAKE_VERSION(CTL_IMPL_MAJOR_VERSION, CTL_IMPL_MINOR_VERSION);
    args.flags = CTL_INIT_FLAG_USE_LEVEL_ZERO;
    ctl_api_handle_t api = nullptr;
    if (p_init(&args, &api) != CTL_RESULT_SUCCESS || !api) { FreeLibrary(lib); return false; }

    uint32_t count = 0;
    if (p_enum(api, &count, nullptr) != CTL_RESULT_SUCCESS || count == 0) return false;
    std::vector<ctl_device_adapter_handle_t> devs(count);
    if (p_enum(api, &count, devs.data()) != CTL_RESULT_SUCCESS) return false;

    for (auto d : devs) {
        ctl_device_adapter_properties_t props = {};
        props.Size = sizeof(props);
        LUID l = {};
        props.pDeviceID = &l;
        props.device_id_size = sizeof(LUID);
        if (p_props(d, &props) != CTL_RESULT_SUCCESS) continue;
        if (l.LowPart == luid.LowPart && l.HighPart == luid.HighPart) {
            igcl_lib = lib;
            igcl_api = api;
            igcl_dev = d;
            // Find out what this GPU reports.
            ctl_power_telemetry_t t = {};
            t.Size = sizeof(t);
            if (p_ctlPowerTelemetryGet(d, &t) == CTL_RESULT_SUCCESS) {
                caps.set(LT_CAP_TEMP, t.gpuCurrentTemperature.bSupported);
                caps.set(LT_CAP_POWER, t.gpuEnergyCounter.bSupported && t.timeStamp.bSupported);
                caps.set(LT_CAP_CORE_CLOCK, t.gpuCurrentClockFrequency.bSupported);
                caps.set(LT_CAP_MEM_CLOCK, t.vramCurrentClockFrequency.bSupported);
                caps.set(LT_CAP_FAN, t.fanSpeed[0].bSupported);
                caps.set(LT_CAP_VOLTAGE, t.gpuVoltage.bSupported);
                caps.set(LT_CAP_MEM_TEMP, t.vramCurrentTemperature.bSupported);
                caps.set(LT_CAP_JUNCTION, false);
            }
            return true;
        }
    }
    return false;
}

void WinGpuExtra::read_igcl(gpu_metrics& m)
{
    ctl_power_telemetry_t t = {};
    t.Size = sizeof(t);
    if (p_ctlPowerTelemetryGet((ctl_device_adapter_handle_t)igcl_dev, &t) != CTL_RESULT_SUCCESS) return;
    if (t.gpuCurrentTemperature.bSupported) m.temp = (int)(igcl_value(t.gpuCurrentTemperature) + 0.5);
    if (t.gpuCurrentClockFrequency.bSupported) m.CoreClock = (int)igcl_value(t.gpuCurrentClockFrequency);
    if (t.vramCurrentClockFrequency.bSupported) m.MemClock = (int)igcl_value(t.vramCurrentClockFrequency);
    if (t.vramCurrentTemperature.bSupported) m.memory_temp = (int)igcl_value(t.vramCurrentTemperature);
    if (t.gpuVoltage.bSupported) m.voltage = (int)(igcl_value(t.gpuVoltage) * 1000.0); // V -> mV
    if (t.fanSpeed[0].bSupported) { m.fan_speed = (int)igcl_value(t.fanSpeed[0]); m.fan_rpm = true; }
    if (t.gpuEnergyCounter.bSupported && t.timeStamp.bSupported) {
        double e = igcl_value(t.gpuEnergyCounter);  // Joules (monotonic)
        double s = igcl_value(t.timeStamp);         // seconds
        if (igcl_last_time >= 0 && s > igcl_last_time && e >= igcl_last_energy)
            m.powerUsage = (float)((e - igcl_last_energy) / (s - igcl_last_time));
        igcl_last_energy = e;
        igcl_last_time = s;
    }
}

// ------------------------------------------------------------------- fill
void WinGpuExtra::fill(gpu_metrics& m, bool has_vendor_lib)
{
    std::lock_guard<std::mutex> lk(mtx);
    if (igcl_ok) read_igcl(m);
    // Load: prefer NVML; everything else (AMD, Intel) uses the Windows counters,
    // which match Task Manager.
    if (!(has_vendor_lib && vendor == 0x10de)) {
        int l = lt_gpu_load_pdh(luid);
        if (l >= 0) m.load = l;
    }
}
