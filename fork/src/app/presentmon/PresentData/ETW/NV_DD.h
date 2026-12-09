// Copyright (c) 2025 NVIDIA CORPORATION & AFFILIATES. All rights reserved
// SPDX-License-Identifier: MIT

#pragma once

namespace NvidiaDisplayDriver_Events {

    enum class Keyword : uint64_t {
        None = 0x00,
    };

    struct GUID_STRUCT; // LT MangoHud Windows: GUID written out below (MinGW-w64 has no __uuidof)
    static const auto GUID = ::GUID{ 0xAE4F8626, 0x8265, 0x40D1, { 0xA7, 0x0B, 0x11, 0xB6, 0x42, 0x40, 0xE8, 0xE9 } };

    // Event descriptors:
#define EVENT_DESCRIPTOR_DECL(name_, id_, version_, channel_, level_, opcode_, task_, keyword_) struct name_ { \
    static uint16_t const Id      = id_; \
    static uint8_t  const Version = version_; \
    static uint8_t  const Channel = channel_; \
    static uint8_t  const Level   = level_; \
    static uint8_t  const Opcode  = opcode_; \
    static uint16_t const Task    = task_; \
    static Keyword  const Keyword = (Keyword) keyword_; \
};

    EVENT_DESCRIPTOR_DECL(FlipRequest, 0x0001, 0x00, 0x13, 0x04, 0x0a, 0x0001, 0x1000000000000000)
#undef EVENT_DESCRIPTOR_DECL
}