// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace core::census {
inline constexpr unsigned capacity=65536;
struct Race {
    uint32_t object{},course{},kind{},variant{},mode{};
    unsigned rate=1;
};
// Names have static storage duration (__func__); slots survive race resets.
unsigned register_function(const char* name);
void hit(unsigned slot) noexcept;
void step(const Race& race,bool advancing);
void present();
void finish_race();
void shutdown() noexcept;
}
