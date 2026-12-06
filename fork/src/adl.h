#pragma once
#include <windows.h>
#include <string>
#include <mutex>
#include <thread>
#include <atomic>
#include <condition_variable>
#include "gpu_metrics_util.h"
#include "win_gpu_extra.h"

// ADL defines
#define ADL_OK 0
#define ADL_MAX_PATH 256

// ADL fan speed type constants
#define ADL_DL_FANCTRL_SPEED_TYPE_PERCENT 1
#define ADL_DL_FANCTRL_SPEED_TYPE_RPM     2

// Minimal ADL structures we need
typedef struct AdapterInfo {
    int iSize;
    int iAdapterIndex;
    char strUDID[ADL_MAX_PATH];
    int iBusNumber;
    int iDeviceNumber;
    int iFunctionNumber;
    int iVendorID;
    char strAdapterName[ADL_MAX_PATH];
    char strDisplayName[ADL_MAX_PATH];
    int iPresent;
    int iExist;
    char strDriverPath[ADL_MAX_PATH];
    char strDriverPathExt[ADL_MAX_PATH];
    char strPNPString[ADL_MAX_PATH];
    int iOSDisplayIndex;
} AdapterInfo;

typedef struct ADLTemperature {
    int iSize;
    int iTemperature; // in millidegrees Celsius
} ADLTemperature;

typedef struct ADLFanSpeedValue {
    int iSize;
    int iSpeedType; // 1 = percent, 2 = RPM
    int iFanSpeed;
    int iFlags;
} ADLFanSpeedValue;

typedef struct ADLPMActivity {
    int iSize;
    int iEngineClock;        // in 10kHz
    int iMemoryClock;        // in 10kHz
    int iVddc;               // in millivolts
    int iActivityPercent;    // GPU usage in percent
    int iCurrentPerformanceLevel;
    int iCurrentBusSpeed;
    int iCurrentBusLanes;
    int iMaximumBusLanes;
    int iReserved;
} ADLPMActivity;

typedef struct ADLMemoryInfo {
    long long iMemorySize;
    char strMemoryType[ADL_MAX_PATH];
    long long iMemoryBandwidth;
} ADLMemoryInfo;

// Overdrive8 PMLog (Radeon RX 5000 and newer). Layout and sensor numbers as in
// the AMD Display Library SDK (adl_structures.h / adl_defines.h, MIT license).
#define ADL_PMLOG_MAX_SENSORS 256
typedef struct ADLSingleSensorData { int supported; int value; } ADLSingleSensorData;
typedef struct ADLPMLogDataOutput {
    int size;
    ADLSingleSensorData sensors[ADL_PMLOG_MAX_SENSORS];
} ADLPMLogDataOutput;
enum {
    PMLOG_CLK_GFXCLK = 1,           // MHz
    PMLOG_CLK_MEMCLK = 2,           // MHz
    PMLOG_TEMPERATURE_EDGE = 8,     // C
    PMLOG_TEMPERATURE_MEM = 9,      // C
    PMLOG_FAN_RPM = 14,
    PMLOG_FAN_PERCENTAGE = 15,
    PMLOG_INFO_ACTIVITY_GFX = 19,   // %
    PMLOG_GFX_VOLTAGE = 21,         // mV
    PMLOG_ASIC_POWER = 23,          // W
    PMLOG_TEMPERATURE_HOTSPOT = 27, // C
    PMLOG_BOARD_POWER = 73,         // W
};
typedef void* ADL_CONTEXT_HANDLE;

// ADL function pointer typedefs
typedef int (*ADL_MAIN_CONTROL_CREATE)(void* (__stdcall *callback)(int), int);
typedef int (*ADL_MAIN_CONTROL_DESTROY)();
typedef int (*ADL_ADAPTER_NUMBEROFADAPTERS_GET)(int*);
typedef int (*ADL_ADAPTER_ADAPTERINFO_GET)(AdapterInfo*, int);
typedef int (*ADL_ADAPTER_ACTIVE_GET)(int, int*);
typedef int (*ADL_OVERDRIVE5_TEMPERATURE_GET)(int, int, ADLTemperature*);
typedef int (*ADL_OVERDRIVE5_FANSPEED_GET)(int, int, ADLFanSpeedValue*);
typedef int (*ADL_OVERDRIVE5_CURRENTACTIVITY_GET)(int, ADLPMActivity*);
typedef int (*ADL_ADAPTER_MEMORYINFO_GET)(int, ADLMemoryInfo*);
typedef int (*ADL2_MAIN_CONTROL_CREATE)(void* (__stdcall *callback)(int), int, ADL_CONTEXT_HANDLE*);
typedef int (*ADL2_MAIN_CONTROL_DESTROY)(ADL_CONTEXT_HANDLE);
typedef int (*ADL2_NEW_QUERYPMLOGDATA_GET)(ADL_CONTEXT_HANDLE, int, ADLPMLogDataOutput*);

class AMDGPU_ADL {
public:
    AMDGPU_ADL();
    ~AMDGPU_ADL();

    bool init(int adapter_index);

    gpu_metrics copy_metrics() {
        std::lock_guard<std::mutex> lock(metrics_mutex);
        return metrics;
    }

    void pause() {
        paused = true;
        cond_var.notify_one();
    }

    void resume() {
        paused = false;
        cond_var.notify_one();
    }

    bool is_available() const { return adl_available; }

    std::shared_ptr<Throttling> throttling;
    lt_caps_t caps;              // which values this GPU reports

private:
    HMODULE hDLL = nullptr;
    bool adl_available = false;
    int adapter_idx = -1;

    std::mutex metrics_mutex;
    gpu_metrics metrics;
    std::thread thread;
    std::condition_variable cond_var;
    std::atomic<bool> stop_thread{false};
    std::atomic<bool> paused{false};

    // ADL function pointers
    ADL_MAIN_CONTROL_CREATE ADL_Main_Control_Create = nullptr;
    ADL_MAIN_CONTROL_DESTROY ADL_Main_Control_Destroy = nullptr;
    ADL_ADAPTER_NUMBEROFADAPTERS_GET ADL_Adapter_NumberOfAdapters_Get = nullptr;
    ADL_ADAPTER_ADAPTERINFO_GET ADL_Adapter_AdapterInfo_Get = nullptr;
    ADL_ADAPTER_ACTIVE_GET ADL_Adapter_Active_Get = nullptr;
    ADL_OVERDRIVE5_TEMPERATURE_GET ADL_Overdrive5_Temperature_Get = nullptr;
    ADL_OVERDRIVE5_FANSPEED_GET ADL_Overdrive5_FanSpeed_Get = nullptr;
    ADL_OVERDRIVE5_CURRENTACTIVITY_GET ADL_Overdrive5_CurrentActivity_Get = nullptr;
    ADL_ADAPTER_MEMORYINFO_GET ADL_Adapter_MemoryInfo_Get = nullptr;
    ADL2_MAIN_CONTROL_CREATE ADL2_Main_Control_Create = nullptr;
    ADL2_MAIN_CONTROL_DESTROY ADL2_Main_Control_Destroy = nullptr;
    ADL2_NEW_QUERYPMLOGDATA_GET ADL2_New_QueryPMLogData_Get = nullptr;
    ADL_CONTEXT_HANDLE adl2_ctx = nullptr;
    int use_pmlog = -1;          // -1 not tried yet, 0 no (Overdrive5), 1 yes
    bool caps_probed = false;

    bool read_pmlog(gpu_metrics* m);

    bool load_adl();
    void get_instant_metrics(gpu_metrics* m);
    void metrics_polling_thread();
};
