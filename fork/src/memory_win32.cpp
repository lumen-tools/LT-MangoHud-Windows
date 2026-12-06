#include "memory.h"
#include <windows.h>
#include <psapi.h>

float memused, memmax, swapused;
int mem_temp;
uint64_t proc_mem_resident, proc_mem_shared, proc_mem_virt;

void update_meminfo()
{
    MEMORYSTATUSEX memInfo;
    memInfo.dwLength = sizeof(MEMORYSTATUSEX);
    if (GlobalMemoryStatusEx(&memInfo)) {
        memmax = float(memInfo.ullTotalPhys) / (1024.f * 1024.f * 1024.f); // GiB
        float memfree = float(memInfo.ullAvailPhys) / (1024.f * 1024.f * 1024.f);
        memused = memmax - memfree;

        // ullTotalPageFile/ullAvailPageFile are the commit limit/available
        // commit (RAM + page file). Unsigned subtraction could wrap around.
        const double GiB = 1024.0 * 1024.0 * 1024.0;
        double commit_used = double(memInfo.ullTotalPageFile) - double(memInfo.ullAvailPageFile);
        double ram_used = double(memInfo.ullTotalPhys) - double(memInfo.ullAvailPhys);
        double used = (commit_used - ram_used) / GiB;
        swapused = used > 0 ? float(used) : 0.f;
    }
}

void update_mem_temp()
{
    // No standard Windows API for DIMM temperature
    mem_temp = 0;
}

void update_procmem()
{
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
        proc_mem_resident = pmc.WorkingSetSize;
        proc_mem_virt = pmc.PrivateUsage;
        proc_mem_shared = pmc.WorkingSetSize - pmc.PrivateUsage;
        if (proc_mem_shared > proc_mem_resident)
            proc_mem_shared = 0;
    }
}
