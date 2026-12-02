// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "executor.h"
namespace core::m6 {
// Deliberately synthetic: raw buffers and one full RGBA8 color attachment.
// Unsupported guest operations/formats fail; this is not a game renderer.
std::unique_ptr<Backend> make_d3d12_backend(bool warp);
}
