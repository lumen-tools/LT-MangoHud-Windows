#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cwctype>
#include <string>
#include <thread>
#include <string.h>
#include <vector>
#include <algorithm>
#include "cpu.h"
#include "win/lt_pawnio.h"
#include <spdlog/spdlog.h>

// NtQuerySystemInformation info class for per-core CPU times
#define SystemProcessorPerformanceInformation 0x8

// Processor power information struct returned by CallNtPowerInformation
typedef struct _PROCESSOR_POWER_INFORMATION {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} PROCESSOR_POWER_INFORMATION;

// Per-core performance information from NtQuerySystemInformation
typedef struct _SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION {
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
} SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION;

// Function pointer types for dynamically loaded APIs
typedef LONG (NTAPI *NtQuerySystemInformation_t)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength
);

typedef LONG (WINAPI *CallNtPowerInformation_t)(
    int InformationLevel,
    PVOID InputBuffer,
    ULONG InputBufferLength,
    PVOID OutputBuffer,
    ULONG OutputBufferLength
);

// ProcessorInformation power information level
#define ProcessorInformation 11

// Cached function pointers (loaded once)
static NtQuerySystemInformation_t pNtQuerySystemInformation = nullptr;
static CallNtPowerInformation_t pCallNtPowerInformation = nullptr;
static bool s_apisLoaded = false;

static void loadApis()
{
    if (s_apisLoaded)
        return;

    HMODULE hNtdll = GetModuleHandleA("ntdll.dll");
    if (hNtdll) {
        pNtQuerySystemInformation = (NtQuerySystemInformation_t)
            GetProcAddress(hNtdll, "NtQuerySystemInformation");
    }

    HMODULE hPowrProf = LoadLibraryA("PowrProf.dll");
    if (hPowrProf) {
        pCallNtPowerInformation = (CallNtPowerInformation_t)
            GetProcAddress(hPowrProf, "CallNtPowerInformation");
        // Intentionally not calling FreeLibrary -- keep it loaded for the process lifetime
    }

    s_apisLoaded = true;
}

// Previous per-core idle/kernel/user times for delta calculation
static std::vector<LARGE_INTEGER> s_prevIdleTimes;
static std::vector<LARGE_INTEGER> s_prevKernelTimes;
static std::vector<LARGE_INTEGER> s_prevUserTimes;

uint64_t FileTimeToInt64(const FILETIME& ft)
{
    ULARGE_INTEGER uli = {};
    uli.LowPart  = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return uli.QuadPart;
}

CPUStats::CPUStats()
{
}

CPUStats::~CPUStats()
{
}

bool CPUStats::Init()
{
    loadApis();

    SYSTEM_INFO sysInfo;
    GetSystemInfo(&sysInfo);
    int numCpus = sysInfo.dwNumberOfProcessors;

    m_cpuData.resize(numCpus);
    for (int i = 0; i < numCpus; i++) {
        m_cpuData[i].cpu_id = i;
        m_cpuData[i].percent = 0.0f;
        m_cpuData[i].mhz = 0;
        m_cpuData[i].temp = 0;
        m_cpuData[i].cpu_mhz = 0;
        m_cpuData[i].power = 0.0f;
    }

    // Initialize per-core tracking arrays
    s_prevIdleTimes.resize(numCpus, LARGE_INTEGER{});
    s_prevKernelTimes.resize(numCpus, LARGE_INTEGER{});
    s_prevUserTimes.resize(numCpus, LARGE_INTEGER{});

    m_inited = true;
    return true;
}

bool CPUStats::Reinit()
{
    m_inited = false;
    return Init();
}

bool CPUStats::UpdateCPUData()
{
    if (!m_inited)
        Init();

    // --- Total CPU usage via GetSystemTimes ---
    FILETIME IdleTime, KernelTime, UserTime;
    static unsigned long long PrevTotal = 0;
    static unsigned long long PrevIdle  = 0;

    GetSystemTimes(&IdleTime, &KernelTime, &UserTime);

    unsigned long long ThisIdle   = FileTimeToInt64(IdleTime);
    unsigned long long ThisKernel = FileTimeToInt64(KernelTime);
    unsigned long long ThisUser   = FileTimeToInt64(UserTime);

    unsigned long long ThisTotal      = ThisKernel + ThisUser;
    unsigned long long TotalSinceLast = ThisTotal - PrevTotal;
    unsigned long long IdleSinceLast  = ThisIdle  - PrevIdle;

    if (TotalSinceLast > 0) {
        double Headroom = (double)IdleSinceLast / (double)TotalSinceLast;
        m_cpuDataTotal.percent = (float)((1.0 - Headroom) * 100.0);
    }

    PrevTotal = ThisTotal;
    PrevIdle  = ThisIdle;

    // --- Per-core CPU usage via NtQuerySystemInformation ---
    if (pNtQuerySystemInformation && !m_cpuData.empty()) {
        int numCpus = (int)m_cpuData.size();
        std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> perfInfo(numCpus);
        ULONG returnLength = 0;

        LONG status = pNtQuerySystemInformation(
            SystemProcessorPerformanceInformation,
            perfInfo.data(),
            (ULONG)(sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION) * numCpus),
            &returnLength
        );

        if (status == 0) { // STATUS_SUCCESS
            int coresReturned = (int)(returnLength / sizeof(SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION));
            for (int i = 0; i < coresReturned && i < numCpus; i++) {
                // KernelTime includes IdleTime on Windows
                long long idle   = perfInfo[i].IdleTime.QuadPart;
                long long kernel = perfInfo[i].KernelTime.QuadPart;
                long long user   = perfInfo[i].UserTime.QuadPart;

                long long prevIdle   = s_prevIdleTimes[i].QuadPart;
                long long prevKernel = s_prevKernelTimes[i].QuadPart;
                long long prevUser   = s_prevUserTimes[i].QuadPart;

                long long totalDelta = (kernel + user) - (prevKernel + prevUser);
                long long idleDelta  = idle - prevIdle;

                if (totalDelta > 0) {
                    double headroom = (double)idleDelta / (double)totalDelta;
                    m_cpuData[i].percent = (float)((1.0 - headroom) * 100.0);
                }

                s_prevIdleTimes[i]   = perfInfo[i].IdleTime;
                s_prevKernelTimes[i] = perfInfo[i].KernelTime;
                s_prevUserTimes[i]   = perfInfo[i].UserTime;
            }
        }
    }

    m_updatedCPUs = true;
    return true;
}

// Real (current) clock per logical CPU from the Windows counters
// "% Processor Performance" x "Processor Frequency" (base MHz) / 100.
// CallNtPowerInformation's CurrentMhz often just reports the base clock.
static PDH_HQUERY   s_mhz_query = nullptr;
static PDH_HCOUNTER s_mhz_perf = nullptr, s_mhz_freq = nullptr;
static int          s_mhz_state = 0;   // 0 = not tried, 1 = ok, -1 = unavailable

static bool read_pdh_array(PDH_HCOUNTER c, std::vector<std::pair<std::wstring, double>>& out)
{
    out.clear();
    DWORD size = 0, count = 0;
    PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
    if (!size) return false;
    std::vector<BYTE> buf(size);
    auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS)
        return false;
    for (DWORD i = 0; i < count; i++)
        if (items[i].szName && items[i].FmtValue.CStatus == ERROR_SUCCESS)
            out.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
    return true;
}

bool CPUStats::UpdateCoreMhz()
{
    if (!m_inited)
        return false;
    int numCpus = (int)m_cpuData.size();
    if (numCpus <= 0)
        return false;

    if (s_mhz_state == 0) {
        s_mhz_state = -1;
        if (PdhOpenQueryW(nullptr, 0, &s_mhz_query) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(s_mhz_query, L"\\Processor Information(*)\\% Processor Performance", 0, &s_mhz_perf) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(s_mhz_query, L"\\Processor Information(*)\\Processor Frequency", 0, &s_mhz_freq) == ERROR_SUCCESS &&
            PdhCollectQueryData(s_mhz_query) == ERROR_SUCCESS)
            s_mhz_state = 1;
        return false; // the rate counter needs a second sample
    }

    if (s_mhz_state > 0 && PdhCollectQueryData(s_mhz_query) == ERROR_SUCCESS) {
        std::vector<std::pair<std::wstring, double>> perf, freq;
        if (read_pdh_array(s_mhz_perf, perf) && read_pdh_array(s_mhz_freq, freq)) {
            // Instances are "group,number" (e.g. "0,7"); skip "_Total" entries.
            std::vector<int> mhz(numCpus, -1);
            for (auto& [name, p] : perf) {
                if (name.find(L"_Total") != std::wstring::npos) continue;
                size_t comma = name.find(L',');
                if (comma == std::wstring::npos) continue;
                int group = _wtoi(name.substr(0, comma).c_str());
                int number = _wtoi(name.substr(comma + 1).c_str());
                int idx = group * 64 + number;
                if (idx < 0 || idx >= numCpus) continue;
                double base = 0;
                for (auto& [fn, f] : freq) if (fn == name) { base = f; break; }
                if (base > 0) mhz[idx] = (int)(base * p / 100.0 + 0.5);
            }
            int maxMhz = 0, valid = 0;
            for (int i = 0; i < numCpus; i++) {
                if (mhz[i] < 0) continue;
                m_cpuData[i].mhz = mhz[i];
                maxMhz = std::max(maxMhz, mhz[i]);
                valid++;
            }
            if (valid > 0) {
                m_cpuDataTotal.cpu_mhz = maxMhz;
                return true;
            }
        }
    }

    // Fallback: CallNtPowerInformation
    if (!pCallNtPowerInformation)
        return false;
    std::vector<PROCESSOR_POWER_INFORMATION> powerInfo(numCpus);
    ULONG bufferSize = (ULONG)(sizeof(PROCESSOR_POWER_INFORMATION) * numCpus);
    if (pCallNtPowerInformation(ProcessorInformation, NULL, 0, powerInfo.data(), bufferSize) != 0)
        return false;
    int maxMhz = 0;
    for (int i = 0; i < numCpus; i++) {
        m_cpuData[i].mhz = (int)powerInfo[i].CurrentMhz;
        maxMhz = std::max(maxMhz, (int)powerInfo[i].CurrentMhz);
    }
    m_cpuDataTotal.cpu_mhz = maxMhz;
    return true;
}

bool CPUStats::UpdateCpuTemp()
{
    // Needs the optional PawnIO driver (Windows has no CPU temperature API).
    double t = 0;
    if (lt_pawnio_cpu_temp(t)) {
        m_cpuDataTotal.temp = (int)(t + 0.5);
        return true;
    }
    m_cpuDataTotal.temp = 0;
    return false;
}

// CPU package power from the Windows "Energy Meter" performance counters
// (Energy Metering Interface, exposes RAPL on many Intel/AMD systems).
// Counter "Power" is reported in milliwatts. Not every PC provides it.
static PDH_HQUERY   s_pdh_query = nullptr;
static PDH_HCOUNTER s_pdh_power = nullptr;
static int          s_pdh_state = 0; // 0 = not tried, 1 = ok, -1 = unavailable

static bool pdh_init()
{
    if (s_pdh_state) return s_pdh_state > 0;
    s_pdh_state = -1;
    if (PdhOpenQueryW(nullptr, 0, &s_pdh_query) != ERROR_SUCCESS) return false;
    if (PdhAddEnglishCounterW(s_pdh_query, L"\\Energy Meter(*)\\Power", 0, &s_pdh_power) != ERROR_SUCCESS) {
        PdhCloseQuery(s_pdh_query); s_pdh_query = nullptr; return false;
    }
    if (PdhCollectQueryData(s_pdh_query) != ERROR_SUCCESS) {
        PdhCloseQuery(s_pdh_query); s_pdh_query = nullptr; return false;
    }
    s_pdh_state = 1;
    return true;
}

// Returns package power in W, or -1 if not available.
static double pdh_package_power()
{
    if (!pdh_init()) return -1;
    if (PdhCollectQueryData(s_pdh_query) != ERROR_SUCCESS) return -1;
    DWORD size = 0, count = 0;
    PdhGetFormattedCounterArrayW(s_pdh_power, PDH_FMT_DOUBLE, &size, &count, nullptr);
    if (!size) return -1;
    std::vector<BYTE> buf(size);
    auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
    if (PdhGetFormattedCounterArrayW(s_pdh_power, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS)
        return -1;
    for (DWORD i = 0; i < count; i++) {
        std::wstring name = items[i].szName ? items[i].szName : L"";
        for (auto& c : name) c = towupper(c);
        if (name.find(L"PKG") != std::wstring::npos && items[i].FmtValue.CStatus == ERROR_SUCCESS) {
            double w = items[i].FmtValue.doubleValue / 1000.0;
            if (w >= 0 && w < 1000) return w;
        }
    }
    return -1;
}

bool cpu_power_supported_without_driver();
bool cpu_power_supported_without_driver()
{
    return pdh_package_power() >= 0;
}

bool cpu_power_supported();
bool cpu_power_supported()
{
    double w;
    lt_pawnio_cpu_power(w);   // the first call only primes the counter
    if (lt_pawnio_installed() && lt_pawnio_cpu_supported())
        return true;
    return pdh_package_power() >= 0;
}

bool cpu_temp_supported();
bool cpu_temp_supported()
{
    double t;
    return lt_pawnio_cpu_temp(t);
}

bool CPUStats::UpdateCpuPower()
{
    // Prefer the CPU's own energy counter via PawnIO; else Windows "Energy Meter".
    static float last_pawnio = 0;
    double w = 0;
    if (lt_pawnio_cpu_power(w)) {
        last_pawnio = (float)w;
        m_cpuDataTotal.power = last_pawnio;
        return true;
    }
    if (last_pawnio > 0) {          // too soon for a new PawnIO sample
        m_cpuDataTotal.power = last_pawnio;
        return true;
    }
    w = pdh_package_power();
    m_cpuDataTotal.power = w > 0 ? (float)w : 0.0f;
    return w >= 0;
}

bool CPUStats::ReadcpuTempFile(int&)
{
    return false;
}

bool CPUStats::GetCpuFile()
{
    // Linux-specific (reads from /sys/class/hwmon). Not applicable on Windows.
    return false;
}

bool CPUStats::InitCpuPowerData()
{
    // Linux-specific (reads from sysfs power files). Not applicable on Windows.
    return false;
}

void CPUStats::get_cpu_cores_types()
{
    // Hybrid core labeling (P-core / E-core) relies on Linux sysfs.
    // Not implemented on Windows.
}

void CPUStats::get_cpu_cores_types_intel()
{
    // Linux-specific (reads from /sys/devices/cpu_core/cpus etc.)
}

void CPUStats::get_cpu_cores_types_arm()
{
    // Linux-specific (reads from /sys/devices/system/cpu/cpuN/regs)
}

CPUStats cpuStats;
