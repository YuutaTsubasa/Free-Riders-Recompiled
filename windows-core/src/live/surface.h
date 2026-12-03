// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "texture.h"
#include "commands.h"
#include "scale.h"
#include <compare>

namespace core::live {
// Xenos EDRAM: 2048 tiles of 5120 bytes (80x16 samples at 4 bytes). W1 kept this size: at a wide logical width the
// title still sizes its EDRAM surfaces from its own 880/1280 layouts, so no virtual growth.
inline constexpr uint32_t edram_tiles=2048,edram_tile_bytes=5120;
// Header identity is deliberately absent: identical EDRAM storage shares pixels.
struct SurfaceKey {
    uint32_t base{},length{},pitch{},format{},width{},height{},samples{},guest_format{},depth{};
    int32_t exponent{};
    auto operator<=>(const SurfaceKey&) const = default;
};
SurfaceKey surface_key(std::span<const std::byte> header,bool depth);
bool same_surface_storage(SurfaceKey,SurfaceKey);
uint32_t surface_pitch_tiles(const SurfaceKey&);
DXGI_FORMAT surface_format(const SurfaceKey&);
// Sample counts (a mask of 2|4|8) at which every surface_format result can be multisampled and read back.
uint32_t msaa_supported(ID3D12Device*);
Rect intersect(Rect,Rect);
float depth24_float(uint32_t);
uint32_t float_depth24(float);
// Host resolve formats preserve half-float exposure values and depth precision.
DXGI_FORMAT resolve_format(uint32_t guest_format);
uint32_t format_mapping(uint32_t guest_format,uint32_t swizzle);
std::vector<std::byte> texture_guest(std::span<const std::byte> pixels,const TextureLayout&,uint32_t endian,
    Scale scale_x,Scale scale_y,std::span<const std::byte> previous,std::span<const std::byte> stencil={});
}
