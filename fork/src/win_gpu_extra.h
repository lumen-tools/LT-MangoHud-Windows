#pragma once
// Extra GPU telemetry for Windows (LT MangoHud Windows):
//  - GPU load for every vendor from the Windows "GPU Engine" performance
//    counters (the same numbers Task Manager shows)
//  - AMD: sensors come from ADL (adl.cpp); load from Windows counters
//  - Intel: Intel Graphics Control Library (ControlLib.dll, ships with the
//    Intel driver; Alder Lake-P and newer)
// Also records which values the hardware actually reports, so the overlay
// can hide fields that would always read 0.
#include <windows.h>
#include <atomic>
#include <mutex>
#include <memory>
#include <cstdint>
#include "gpu_metrics_util.h"

enum lt_gpu_cap {
    LT_CAP_LOAD, LT_CAP_TEMP, LT_CAP_POWER, LT_CAP_CORE_CLOCK, LT_CAP_MEM_CLOCK,
    LT_CAP_FAN, LT_CAP_VOLTAGE, LT_CAP_JUNCTION, LT_CAP_MEM_TEMP, LT_CAP_COUNT
};

// 0 = unknown yet, 1 = supported, -1 = not supported by this hardware/driver
struct lt_caps_t {
    std::atomic<int> v[LT_CAP_COUNT];
    lt_caps_t() { for (auto& x : v) x = 0; }
    void set(int id, bool supported) {
        if (supported) v[id] = 1;
        else { int e = 0; v[id].compare_exchange_strong(e, -1); } // never downgrade "supported"
    }
    int get(int id) const { return v[id].load(); }
};

class WinGpuExtra {
public:
    WinGpuExtra(uint32_t vendor_id, uint32_t device_id, LUID luid);
    ~WinGpuExtra();

    // Fills in what the vendor library (NVML/ADL) did not provide.
    // `has_vendor_lib` = metrics already come from NVML/ADL.
    void fill(gpu_metrics& m, bool has_vendor_lib);

    bool has_igcl() const { return igcl_ok; }
    lt_caps_t caps;

private:
    uint32_t vendor, device;
    LUID luid;
    std::mutex mtx;

    // Intel IGCL
    bool igcl_ok = false;
    void* igcl_lib = nullptr;
    void* igcl_api = nullptr;         // ctl_api_handle_t
    void* igcl_dev = nullptr;         // ctl_device_adapter_handle_t
    double igcl_last_energy = -1, igcl_last_time = -1;
    bool init_igcl();
    void read_igcl(gpu_metrics& m);
};

// GPU load (0-100) of the adapter with this LUID from Windows performance
// counters, or -1 if not available.
int lt_gpu_load_pdh(LUID luid);
