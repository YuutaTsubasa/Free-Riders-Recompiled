// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>
#ifndef CORE_CAPTURE_MODE
#define CORE_CAPTURE_MODE 0
#endif
namespace core::capture {
struct Call {
    uint32_t pc = 0, lr = 0;
    std::array<uint64_t,8> args{};
    uint32_t resource = 0, depth = 0;
    std::vector<uint8_t> shader;
    uint32_t mask_device=0;
    bool implicit_writer=false;
#if CORE_CAPTURE_MODE >= 2
    uint32_t probe_pc=0,probe_device=0,probe_unlock_header=0;
    uint64_t probe_unlock_bytes=0;
#endif
};
}
