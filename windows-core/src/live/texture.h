// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d12.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace core::live {
using FetchWords = std::array<uint32_t,6>;
using TextureReader = std::function<std::vector<std::byte>(uint32_t physical,uint32_t length)>;
using TextureWriter = std::function<void(uint32_t physical,uint64_t generation,std::span<const std::byte>)>;
struct TextureReadUnavailable : std::runtime_error {using std::runtime_error::runtime_error;};
struct TextureFetch {
    uint32_t type{},format{},endian{},base{},mip{},width{},height{},depth{},dimension{},pitch{},swizzle{},signs{};
    uint32_t min_mip{},max_mip{};
    bool tiled{},packed{},stacked{},integer{};
    int32_t exponent{};
};
TextureFetch texture_fetch(const FetchWords&);
// Headers contain CPU addresses; device fetches already contain GPU physical addresses.
TextureFetch resolve_fetch(FetchWords);
struct TextureLayout {
    DXGI_FORMAT format{};
    uint32_t width{},height{},block_edge{},block_bytes{},pitch_blocks{},rows{},origin_x{},origin_y{},guest_bytes{},guest_format{};
    bool tiled{},expand_rgba4{},decode_bc{};
};
std::optional<TextureLayout> texture_layout(const TextureFetch&,const char** reason=nullptr);
bool resolve_texture_matches(const TextureFetch& destination,const TextureFetch& fetch);
uint32_t tiled_offset(uint32_t x,uint32_t y,uint32_t pitch_blocks,uint32_t block_bytes);
void texture_endian(std::span<std::byte>,uint32_t mode);
std::vector<std::byte> texture_pixels(std::span<const std::byte>,const TextureLayout&,uint32_t endian);
// Output rows are footprint rows (blocks for native BC, pixels for expanded formats).
uint32_t texture_row_bytes(const TextureLayout&);
void texture_decode(std::span<const std::byte>,const TextureLayout&,uint32_t endian,
    std::span<std::byte> destination,uint32_t row_pitch,uint32_t first_row,uint32_t rows);
uint32_t texture_mapping(uint32_t swizzle);
// anisotropy (CORE_ANISOTROPY) is forced on linear min and mag; point filters and base-map mode keep their descriptor.
D3D12_SAMPLER_DESC texture_sampler(const FetchWords&,uint32_t anisotropy=0);
struct TextureRange {
    uint32_t address{},length{};
    bool overlaps(uint32_t first,uint32_t size) const {
        return size && length && uint64_t(address)<uint64_t(first)+size && uint64_t(first)<uint64_t(address)+length;
    }
};
struct TextureMip {TextureRange range;TextureLayout layout;};
std::optional<std::vector<TextureMip>> texture_mips(const TextureFetch&,const char** reason=nullptr);
}
