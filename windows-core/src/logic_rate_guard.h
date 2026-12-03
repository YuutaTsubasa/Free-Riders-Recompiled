// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace core {
[[noreturn]] void unsupported(uint32_t pc,const char* message);
#ifdef CORE_FUNC_CENSUS
void logic_rate_guard(uint32_t pc,const char* message);
#else
__forceinline void logic_rate_guard(uint32_t pc,const char* message) {unsupported(pc,message);}
#endif
}
