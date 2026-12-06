#include <windows.h>
#include <winioctl.h>
#include <intrin.h>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>
#include <spdlog/spdlog.h>
#include "lt_pawnio.h"

// PawnIO user-mode protocol (see PawnIOLib, namazso/PawnIO):
//   device \Device\PawnIO, METHOD_BUFFERED ioctls on device type 41394
//   LOAD_BINARY: input = signed module blob
//   EXECUTE_FN:  input = 32-byte zero-padded function name + ULONG64 args
//                output = ULONG64 results
#define PIO_DEVICE_TYPE 41394
#define IOCTL_PIO_LOAD_BINARY CTL_CODE(PIO_DEVICE_TYPE, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PIO_EXECUTE_FN  CTL_CODE(PIO_DEVICE_TYPE, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS)

namespace {
enum cpu_kind { CPU_UNKNOWN, CPU_INTEL, CPU_AMD_ZEN };

std::mutex g_mtx;
int g_state = 0;              // 0 = not tried, 1 = ready, -1 = unavailable
ULONGLONG g_fail_tick = 0;    // retry: the driver may start a bit after us
HANDLE g_dev = INVALID_HANDLE_VALUE;
cpu_kind g_kind = CPU_UNKNOWN;
double g_energy_unit = 0;     // Joules per counter tick
uint32_t g_last_energy = 0;
LARGE_INTEGER g_last_qpc = {};
bool g_have_last = false;
double g_tjmax = 100;
HANDLE g_pci_mutex = nullptr;  // shared with other hardware tools (LHM etc.)
}

static cpu_kind detect_cpu()
{
    int r[4];
    __cpuid(r, 0);
    char vendor[13] = {};
    memcpy(vendor, &r[1], 4);
    memcpy(vendor + 4, &r[3], 4);
    memcpy(vendor + 8, &r[2], 4);
    __cpuid(r, 1);
    unsigned family = (r[0] >> 8) & 0xF;
    if (family == 0xF) family += (r[0] >> 20) & 0xFF;
    if (strcmp(vendor, "GenuineIntel") == 0) return CPU_INTEL;
    if (strcmp(vendor, "AuthenticAMD") == 0 && family >= 0x17 && family <= 0x1A) return CPU_AMD_ZEN;
    return CPU_UNKNOWN;
}

bool lt_pawnio_cpu_supported()
{
    return detect_cpu() != CPU_UNKNOWN;
}

bool lt_pawnio_installed()
{
    // Same test as PawnIO's own setup and the "Installed apps" list: PawnIO's
    // uninstall entry. (After an uninstall, driver leftovers stay until reboot.)
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO",
                      0, KEY_READ | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS) {
        RegCloseKey(k);
        return true;
    }
    return false;
}

static bool pio_execute(const char* fn, const uint64_t* in, size_t n_in, uint64_t* out, size_t n_out)
{
    std::vector<char> buf(32 + n_in * sizeof(uint64_t), 0);
    strncpy(buf.data(), fn, 31);
    if (n_in) memcpy(buf.data() + 32, in, n_in * sizeof(uint64_t));
    DWORD ret = 0;
    return DeviceIoControl(g_dev, IOCTL_PIO_EXECUTE_FN, buf.data(), (DWORD)buf.size(),
                           out, (DWORD)(n_out * sizeof(uint64_t)), &ret, nullptr) && ret >= n_out * sizeof(uint64_t);
}

static bool read_msr(uint32_t msr, uint64_t& v)
{
    uint64_t in = msr;
    return pio_execute("ioctl_read_msr", &in, 1, &v, 1);
}

static bool read_smn(uint32_t addr, uint32_t& v)
{
    // Same lock other tools use for the PCI config space (SMN index/data).
    if (g_pci_mutex && WaitForSingleObject(g_pci_mutex, 10) == WAIT_TIMEOUT)
        return false;
    uint64_t in = addr, out = 0;
    bool ok = pio_execute("ioctl_read_smn", &in, 1, &out, 1);
    if (g_pci_mutex) ReleaseMutex(g_pci_mutex);
    v = (uint32_t)out;
    return ok;
}

static bool load_module(const wchar_t* file)
{
    wchar_t path[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return false;
    *slash = 0;
    std::wstring full = std::wstring(path) + L"\\pawnio\\" + file;

    HANDLE f = CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    std::vector<char> blob(size);
    bool ok = size && ReadFile(f, blob.data(), size, &got, nullptr) && got == size;
    CloseHandle(f);
    if (!ok) return false;
    DWORD ret = 0;
    return DeviceIoControl(g_dev, IOCTL_PIO_LOAD_BINARY, blob.data(), size, nullptr, 0, &ret, nullptr) != 0;
}

static bool ensure_ready()
{
    if (g_state > 0) return true;
    if (g_state < 0 && GetTickCount64() - g_fail_tick < 5000) return false;
    g_state = -1;
    g_fail_tick = GetTickCount64();
    g_kind = detect_cpu();
    if (g_kind == CPU_UNKNOWN) return false;
    if (!lt_pawnio_installed()) return false;

    g_dev = CreateFileW(L"\\\\.\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (g_dev == INVALID_HANDLE_VALUE) {
        SPDLOG_WARN("PawnIO: cannot open device (error {})", GetLastError());
        return false;
    }
    if (!load_module(g_kind == CPU_INTEL ? L"IntelMSR.bin" : L"AMDFamily17.bin")) {
        SPDLOG_WARN("PawnIO: cannot load module (error {})", GetLastError());
        CloseHandle(g_dev);
        g_dev = INVALID_HANDLE_VALUE;
        return false;
    }

    uint64_t v = 0;
    if (g_kind == CPU_INTEL) {
        if (read_msr(0x1A2, v)) {                      // MSR_TEMPERATURE_TARGET
            double t = (double)((v >> 16) & 0xFF);
            if (t >= 50 && t <= 125) g_tjmax = t;
        }
        if (read_msr(0x606, v))                        // MSR_RAPL_POWER_UNIT
            g_energy_unit = 1.0 / (double)(1ull << ((v >> 8) & 0x1F));
    } else {
        g_pci_mutex = CreateMutexW(nullptr, FALSE, L"Global\\Access_PCI");
        if (read_msr(0xC0010299, v))                   // AMD RAPL_PWR_UNIT
            g_energy_unit = 1.0 / (double)(1ull << ((v >> 8) & 0x1F));
    }
    g_state = 1;
    SPDLOG_INFO("PawnIO ready ({})", g_kind == CPU_INTEL ? "Intel" : "AMD");
    return true;
}

bool lt_pawnio_cpu_temp(double& celsius)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!ensure_ready()) return false;
    if (g_kind == CPU_INTEL) {
        uint64_t v = 0;
        if (!read_msr(0x1B1, v)) return false;         // IA32_PACKAGE_THERM_STATUS
        celsius = g_tjmax - (double)((v >> 16) & 0x7F);
        return true;
    }
    uint32_t v = 0;
    if (!read_smn(0x00059800, v)) return false;        // THM_TCON_CUR_TMP
    double t = (double)((v >> 21) & 0x7FF) * 0.125;
    if ((v & 0x80000) || (v & 0x30000) == 0x30000)     // range select: reported value is +49 C
        t -= 49.0;
    celsius = t;
    return t > -40 && t < 150;
}

bool lt_pawnio_cpu_power(double& watts)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!ensure_ready() || g_energy_unit <= 0) return false;
    uint64_t v = 0;
    uint32_t msr = g_kind == CPU_INTEL ? 0x611 : 0xC001029B; // package energy status
    if (!read_msr(msr, v)) return false;
    uint32_t e = (uint32_t)v;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    bool ok = false;
    if (g_have_last) {
        double dt = (double)(now.QuadPart - g_last_qpc.QuadPart) / (double)freq.QuadPart;
        if (dt > 0.05) {
            uint32_t de = e - g_last_energy;            // 32-bit counter, wraps
            watts = de * g_energy_unit / dt;
            ok = watts >= 0 && watts < 1000;
        } else {
            return false;  // too soon: keep the previous sample as the base
        }
    }
    g_last_energy = e;
    g_last_qpc = now;
    g_have_last = true;
    return ok;
}
