#ifdef HAVE_NVML
#include "nvml.h"
#endif
#include "hud_elements.h"
#include "logging.h"
#include "string_utils.h"
#include <thread>
#include <cstdarg>
#include <cstdio>
#include <chrono>
#include "mesa/util/macros.h"

// Set by the LT app: write to app.log.
void (*lt_log_hook)(const char*) = nullptr;
static void lt_log(const char* fmt, ...)
{
    if (!lt_log_hook) return;
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    lt_log_hook(b);
}

NVIDIA::NVIDIA(const char* pciBusId) {
#ifdef HAVE_NVML
    if (pciBusId) pci_bus_id = pciBusId;
    if (nvml && nvml->IsLoaded()) {
        nvmlReturn_t result = nvml->nvmlInit_v2();
        if (NVML_SUCCESS != result) {
            SPDLOG_ERROR("Nvidia module initialization failed: {}", nvml->nvmlErrorString(result));
            nvml_available = false;
        } else {
            nvml_available = true;
            bool got_device = false;

            if (pciBusId) {
                result = nvml->nvmlDeviceGetHandleByPciBusId_v2(pciBusId, &device);
                if (NVML_SUCCESS == result)
                    got_device = true;
            }

            if (!got_device) {
                result = nvml->nvmlDeviceGetHandleByIndex_v2(0, &device);
                if (NVML_SUCCESS == result) {
                    got_device = true;
                    SPDLOG_INFO("NVML: using device index 0 (PCI bus ID lookup unavailable)");
                }
            }

            if (!got_device) {
                SPDLOG_ERROR("NVML: could not get device handle");
                nvml_available = false;
            }
        }
    }
#endif

    lt_log("NVML init: %s (bus id %s)", nvml_available ? "ok" : "failed", pciBusId ? pciBusId : "-");
    if (nvml_available) {
        throttling = std::make_shared<Throttling>(0x10de);
        thread = std::thread(&NVIDIA::get_samples_and_copy, this);
        // pthread_setname_np not available on Windows
    } else {
        SPDLOG_WARN("NVML is unavailable. Unable to get NVIDIA info.");
    }
}

#ifdef HAVE_NVML
void NVIDIA::get_instant_metrics_nvml(struct gpu_metrics *metrics, struct overlay_params *params) {
    nvmlReturn_t response;

    if (nvml && nvml_available) {
        nvml_get_process_info();

        struct nvmlUtilization_st nvml_utilization;
        response = nvml->nvmlDeviceGetUtilizationRates(device, &nvml_utilization);
        if (response == NVML_ERROR_NOT_SUPPORTED) {
            SPDLOG_ERROR("nvmlDeviceGetUtilizationRates failed, disabling nvml metrics");

            nvml_available = false;
            return;
        }

        metrics->load = nvml_utilization.gpu;

        // Once: find out which sensors this GPU/driver supports, so the
        // overlay can hide fields that would always read 0.
        if (!caps_probed) {
            caps_probed = true;
            unsigned int v = 0;
            caps.set(LT_CAP_LOAD, true);
            caps.set(LT_CAP_TEMP, nvml->nvmlDeviceGetTemperature(device, NVML_TEMPERATURE_GPU, &v) != NVML_ERROR_NOT_SUPPORTED);
            caps.set(LT_CAP_POWER, nvml->nvmlDeviceGetPowerUsage(device, &v) != NVML_ERROR_NOT_SUPPORTED);
            caps.set(LT_CAP_CORE_CLOCK, nvml->nvmlDeviceGetClockInfo(device, NVML_CLOCK_GRAPHICS, &v) != NVML_ERROR_NOT_SUPPORTED);
            caps.set(LT_CAP_MEM_CLOCK, nvml->nvmlDeviceGetClockInfo(device, NVML_CLOCK_MEM, &v) != NVML_ERROR_NOT_SUPPORTED);
            caps.set(LT_CAP_FAN, nvml->nvmlDeviceGetFanSpeed(device, &v) != NVML_ERROR_NOT_SUPPORTED);
            caps.set(LT_CAP_VOLTAGE, false);   // NVML has no voltage reading
            caps.set(LT_CAP_JUNCTION, false);  // not exposed by NVML
            caps.set(LT_CAP_MEM_TEMP, false);  // not exposed by NVML
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_gpu_temp] || (logger && logger->is_active())) {
            unsigned int temp = 0;
            if (nvml->nvmlDeviceGetTemperature(device, NVML_TEMPERATURE_GPU, &temp) != NVML_SUCCESS)
                temp = 0;
            metrics->temp = temp;
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_vram] || (logger && logger->is_active())) {
            struct nvmlMemory_st nvml_memory = {};
            if (nvml->nvmlDeviceGetMemoryInfo(device, &nvml_memory) == NVML_SUCCESS) {
                metrics->memoryTotal = nvml_memory.total / (1024.f * 1024.f * 1024.f);
                metrics->sys_vram_used = nvml_memory.used / (1024.f * 1024.f * 1024.f);
            }
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_proc_vram])
            metrics->proc_vram_used = get_proc_vram() / (1024.f * 1024.f * 1024.f);

        if (params->enabled[OVERLAY_PARAM_ENABLED_gpu_core_clock] || (logger && logger->is_active())) {
            unsigned int core_clock = 0;
            if (nvml->nvmlDeviceGetClockInfo(device, NVML_CLOCK_GRAPHICS, &core_clock) != NVML_SUCCESS)
                core_clock = 0;
            metrics->CoreClock = core_clock;
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_gpu_mem_clock] || (logger && logger->is_active())) {
            unsigned int memory_clock = 0;
            if (nvml->nvmlDeviceGetClockInfo(device, NVML_CLOCK_MEM, &memory_clock) != NVML_SUCCESS)
                memory_clock = 0;
            metrics->MemClock = memory_clock;
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_gpu_power] || (logger && logger->is_active())) {
            unsigned int power = 0, limit = 0;
            if (nvml->nvmlDeviceGetPowerUsage(device, &power) != NVML_SUCCESS)
                power = 0;
            if (nvml->nvmlDeviceGetPowerManagementLimit(device, &limit) != NVML_SUCCESS || limit > 2000000)
                limit = 0;
            metrics->powerUsage = power / 1000;
            metrics->powerLimit = limit / 1000;
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_throttling_status]) {
            unsigned long long nvml_throttle_reasons;
            nvml->nvmlDeviceGetCurrentClocksThrottleReasons(device, &nvml_throttle_reasons);
            metrics->is_temp_throttled = (nvml_throttle_reasons & 0x0000000000000060LL) != 0;
            metrics->is_power_throttled = (nvml_throttle_reasons & 0x000000000000008CLL) != 0;
            metrics->is_other_throttled = (nvml_throttle_reasons & 0x0000000000000112LL) != 0;
            if (throttling)
		        throttling->indep_throttle_status = nvml_throttle_reasons;
        }

        if (params->enabled[OVERLAY_PARAM_ENABLED_gpu_fan] || (logger && logger->is_active())){
            unsigned int fan_speed = 0;
            if (nvml->nvmlDeviceGetFanSpeed(device, &fan_speed) != NVML_SUCCESS)
                fan_speed = 0;
            metrics->fan_speed = fan_speed;
            metrics->fan_rpm = false;
        }
    }
}
#endif

void NVIDIA::get_samples_and_copy() {
    struct gpu_metrics metrics_buffer[METRICS_SAMPLE_COUNT] {};
    auto logger_ref = logger; // inc ref count, to avoid destruction of logger.
    auto params = get_params();
    auto params_p = params.get(); // avoid destruction while we are getting samples...
    while(!stop_thread) {
        // Pick up config reloads (e.g. level change): the old snapshot would
        // keep fields like temperature/clocks switched off forever.
        params = get_params();
        params_p = params.get();
#ifndef TEST_ONLY
        if (HUDElements.g_gamescopePid > 0 && HUDElements.g_gamescopePid != pid) {
            pid = HUDElements.g_gamescopePid;
        }
#endif

        for (size_t cur_sample_id=0; cur_sample_id < METRICS_SAMPLE_COUNT; cur_sample_id++) {
#ifdef HAVE_NVML
        if (nvml_available)
            NVIDIA::get_instant_metrics_nvml(&metrics_buffer[cur_sample_id], params_p);
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(METRICS_POLLING_PERIOD_MS));
        }

        if (stop_thread) break;

        std::unique_lock<std::mutex> lock(metrics_mutex);
        cond_var.wait(lock, [this]() { return !paused || stop_thread; });
        GPU_UPDATE_METRIC_AVERAGE(load);
        GPU_UPDATE_METRIC_AVERAGE_FLOAT(powerUsage);
        GPU_UPDATE_METRIC_MAX(powerLimit);
        GPU_UPDATE_METRIC_AVERAGE(CoreClock);
        GPU_UPDATE_METRIC_AVERAGE(MemClock);

        GPU_UPDATE_METRIC_AVERAGE(temp);

        GPU_UPDATE_METRIC_AVERAGE_FLOAT(memoryTotal);
        GPU_UPDATE_METRIC_AVERAGE_FLOAT(sys_vram_used);
        GPU_UPDATE_METRIC_AVERAGE_FLOAT(proc_vram_used);

        GPU_UPDATE_METRIC_MAX(is_power_throttled);
        GPU_UPDATE_METRIC_MAX(is_current_throttled);
        GPU_UPDATE_METRIC_MAX(is_temp_throttled);
        GPU_UPDATE_METRIC_MAX(is_other_throttled);

        GPU_UPDATE_METRIC_MAX(fan_speed);
    }
}

