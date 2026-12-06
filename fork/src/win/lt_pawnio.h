#pragma once
// CPU temperature and package power through the optional PawnIO driver
// (signed kernel driver used by LibreHardwareMonitor and others).
// Only the signed PawnIO modules IntelMSR / AMDFamily17 are used, which
// allow reading a fixed list of sensor registers.

// True if the CPU is supported by the bundled PawnIO modules
// (Intel, or AMD family 17h-1Ah = Zen 1 to Zen 5).
bool lt_pawnio_cpu_supported();

// True if the PawnIO driver is installed (service registered).
bool lt_pawnio_installed();

// Package temperature in degrees C. Returns false if not available.
bool lt_pawnio_cpu_temp(double& celsius);

// Package power in W, averaged since the previous call. Returns false if not
// available (or on the first call).
bool lt_pawnio_cpu_power(double& watts);
