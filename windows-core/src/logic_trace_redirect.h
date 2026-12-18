// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <span>
namespace core::logic_trace {
struct Redirect { uint32_t guest; void* original; void* traced; };
// Startup only: every function is replaced in full; no displaced instructions are executed.
void install_redirects(std::span<const Redirect> entries);
}
