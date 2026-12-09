// Copyright (C) 2024 Intel Corporation
// SPDX-License-Identifier: MIT
//
// This file is manually created from the streamline definitions of PCL Stats found here:
// https://github.com/NVIDIAGameWorks/Streamline/blob/main/include/sl_pcl.h

#pragma once

namespace Nvidia_PCL {

    struct GUID_STRUCT; // LT MangoHud Windows: GUID written out below (MinGW-w64 has no __uuidof)
    static const auto GUID = ::GUID{ 0x0D216F06, 0x82A6, 0x4D49, { 0xBC, 0x4F, 0x8F, 0x38, 0xAE, 0x56, 0xEF, 0xAB } };

    enum class PCLMarker : uint32_t {
        SimulationStart = 0,
        SimulationEnd = 1,
        RenderSubmitStart = 2,
        RenderSubmitEnd = 3,
        PresentStart = 4,
        PresentEnd = 5,
        PCLLatencyPing = 8,
        OutOfBandPresentStart = 11
    };
}