#include "native_formats.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <utility>
#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace sfr {
using plume::RenderFormat;

const char* declaration_semantic(uint32_t usage) {
    switch (usage) {
    case 0: return "POSITION";
    case 1: return "BLENDWEIGHT";
    case 2: return "BLENDINDICES";
    case 3: return "NORMAL";
    case 4: return "PSIZE";
    case 5: return "TEXCOORD";
    case 6: return "TANGENT";
    case 7: return "BINORMAL";
    case 8: return "TESSFACTOR";
    case 9: return "POSITIONT";
    case 10: return "COLOR";
    case 11: return "FOG";
    case 12: return "DEPTH";
    case 13: return "SAMPLE";
    default: return nullptr;
    }
}

std::optional<DeclarationFormat> declaration_format(uint32_t type) {
    switch (type) {
    case 0x2C83A4: return DeclarationFormat{RenderFormat::R32_FLOAT, false};           // FLOAT1
    case 0x2C23A5: return DeclarationFormat{RenderFormat::R32G32_FLOAT, false};        // FLOAT2
    case 0x2A23B9: return DeclarationFormat{RenderFormat::R32G32B32_FLOAT, false};     // FLOAT3
    case 0x1A23A6: return DeclarationFormat{RenderFormat::R32G32B32A32_FLOAT, false};  // FLOAT4
    case 0x182886: return DeclarationFormat{RenderFormat::B8G8R8A8_UNORM, false};      // D3DCOLOR
    case 0x1A2286: case 0x1A2386: return DeclarationFormat{RenderFormat::R8G8B8A8_UINT, false};  // UBYTE4
    case 0x1A2086: case 0x1A2186: return DeclarationFormat{RenderFormat::R8G8B8A8_UNORM, false}; // UBYTE4N
    case 0x2C2359: return DeclarationFormat{RenderFormat::R16G16_SINT, true};           // SHORT2
    case 0x1A235A: return DeclarationFormat{RenderFormat::R16G16B16A16_SINT, true};     // SHORT4
    case 0x2C2159: return DeclarationFormat{RenderFormat::R16G16_SNORM, true};          // SHORT2N
    case 0x1A215A: return DeclarationFormat{RenderFormat::R16G16B16A16_SNORM, true};    // SHORT4N
    case 0x2C2059: return DeclarationFormat{RenderFormat::R16G16_UNORM, true};          // USHORT2N
    case 0x1A205A: return DeclarationFormat{RenderFormat::R16G16B16A16_UNORM, true};    // USHORT4N
    case 0x2C82A1: return DeclarationFormat{RenderFormat::R32_UINT, false};             // UINT1
    case 0x2A2190: case 0x2A2390: return DeclarationFormat{RenderFormat::R32_UINT, false};       // DEC3N_2/3
    case 0x2C235F: return DeclarationFormat{RenderFormat::R16G16_FLOAT, true};          // FLOAT16_2
    case 0x1A2360: return DeclarationFormat{RenderFormat::R16G16B16A16_FLOAT, true};    // FLOAT16_4
    default: return std::nullopt;
    }
}

// The size of one component of a vertex format, which Vulkan wants an
// attribute's offset aligned to.
uint32_t format_component_bytes(RenderFormat format) {
    switch (format) {
    case RenderFormat::R32_FLOAT: case RenderFormat::R32G32_FLOAT:
    case RenderFormat::R32G32B32_FLOAT: case RenderFormat::R32G32B32A32_FLOAT:
    case RenderFormat::R32_UINT:
        return 4;
    case RenderFormat::R16G16_SINT: case RenderFormat::R16G16B16A16_SINT:
    case RenderFormat::R16G16_SNORM: case RenderFormat::R16G16B16A16_SNORM:
    case RenderFormat::R16G16_UNORM: case RenderFormat::R16G16B16A16_UNORM:
    case RenderFormat::R16G16_FLOAT: case RenderFormat::R16G16B16A16_FLOAT:
        return 2;
    default:
        return 1;
    }
}

// Sixteen bytes a step with one shuffle: a race frame swaps twenty-odd
// megabytes of vertex data, and the byte-at-a-time loop was seven percent of
// its main thread (docs/performance.md). Every x86-64 host this runs on has
// SSSE3; this library is not built with it enabled, so the function asks.
// ARM has the swap as one instruction and needs no such request, and the
// attribute is x86-only anyway: clang warns and drops it on aarch64.
#if (defined(__clang__) || defined(__GNUC__)) && (defined(_M_X64) || defined(__x86_64__))
__attribute__((target("ssse3")))
#endif
void swap_words(std::span<uint8_t> bytes) {
    size_t i = 0;
#if defined(_M_X64) || defined(__x86_64__)
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; i + 16 <= bytes.size(); i += 16) {
        auto* const at = reinterpret_cast<__m128i*>(bytes.data() + i);
        _mm_storeu_si128(at, _mm_shuffle_epi8(_mm_loadu_si128(at), order));
    }
#elif defined(__ARM_NEON)
    // vrev32q_u8 reverses the bytes of each word, which is the whole swap.
    for (; i + 16 <= bytes.size(); i += 16) {
        uint8_t* const at = bytes.data() + i;
        vst1q_u8(at, vrev32q_u8(vld1q_u8(at)));
    }
#endif
    for (; i + 4 <= bytes.size(); i += 4) {
        std::swap(bytes[i], bytes[i + 3]);
        std::swap(bytes[i + 1], bytes[i + 2]);
    }
}

#if (defined(__clang__) || defined(__GNUC__)) && (defined(_M_X64) || defined(__x86_64__))
__attribute__((target("ssse3")))
#endif
void swap_words_into(std::span<uint8_t> to, std::span<const uint8_t> from) {
    const size_t size = (std::min)(to.size(), from.size());
    // Byte stores can alias the ABI's span objects. Keep their pointers in
    // locals so the copy loop need not reload them after every vector store.
    auto* const destination = to.data();
    const auto* const source = from.data();
    size_t i = 0;
#if defined(_M_X64) || defined(__x86_64__)
    const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; i + 16 <= size; i += 16)
        _mm_storeu_si128(reinterpret_cast<__m128i*>(destination + i),
                         _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(source + i)), order));
#elif defined(__ARM_NEON)
    for (; i + 16 <= size; i += 16)
        vst1q_u8(destination + i, vrev32q_u8(vld1q_u8(source + i)));
#endif
    for (; i + 4 <= size; i += 4) {
        destination[i] = source[i + 3];
        destination[i + 1] = source[i + 2];
        destination[i + 2] = source[i + 1];
        destination[i + 3] = source[i];
    }
    for (; i < size; ++i) destination[i] = source[i];
}

// Eight or four indices a step: a race frame decodes three quarters of a
// million, and the one-at-a-time loop was about a millisecond of its main
// thread (docs/performance.md).
#if (defined(__clang__) || defined(__GNUC__)) && (defined(_M_X64) || defined(__x86_64__))
__attribute__((target("sse4.1")))
#endif
IndexScan decode_indices(const uint8_t* bytes, uint32_t count, bool wide, uint32_t base,
                         bool restart_enabled, uint32_t* out) {
    IndexScan scan;
    const uint32_t restart = wide ? 0xFFFFFFFFu : 0xFFFFu;
    uint32_t i = 0;
#if defined(_M_X64) || defined(__x86_64__)
    __m128i lowest = _mm_set1_epi32(-1), highest = _mm_setzero_si128();
    const __m128i offset = _mm_set1_epi32(int32_t(base)), ones = _mm_set1_epi32(-1);
    if (!wide) {
        const __m128i order = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
        for (; i + 8 <= count; i += 8) {
            const __m128i raw = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes + 2 * i)), order);
            if (restart_enabled && _mm_movemask_epi8(_mm_cmpeq_epi16(raw, ones))) break;
            const __m128i low = _mm_add_epi32(_mm_cvtepu16_epi32(raw), offset);
            const __m128i high = _mm_add_epi32(_mm_cvtepu16_epi32(_mm_srli_si128(raw, 8)), offset);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), low);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i + 4), high);
            lowest = _mm_min_epu32(lowest, _mm_min_epu32(low, high));
            highest = _mm_max_epu32(highest, _mm_max_epu32(low, high));
        }
    } else {
        const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        for (; i + 4 <= count; i += 4) {
            const __m128i raw = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes + 4 * i)), order);
            if (restart_enabled && _mm_movemask_epi8(_mm_cmpeq_epi32(raw, ones))) break;
            const __m128i value = _mm_add_epi32(raw, offset);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), value);
            lowest = _mm_min_epu32(lowest, value);
            highest = _mm_max_epu32(highest, value);
        }
    }
    alignas(16) uint32_t lanes[8];
    _mm_store_si128(reinterpret_cast<__m128i*>(lanes), lowest);
    _mm_store_si128(reinterpret_cast<__m128i*>(lanes + 4), highest);
    for (int lane = 0; lane < 4; ++lane) {
        scan.lowest = (std::min)(scan.lowest, lanes[lane]);
        scan.highest = (std::max)(scan.highest, lanes[4 + lane]);
    }
#elif defined(__aarch64__) && defined(__ARM_NEON)
    uint32x4_t lowest = vdupq_n_u32(~0u), highest = vdupq_n_u32(0);
    const uint32x4_t offset = vdupq_n_u32(base);
    if (!wide) {
        for (; count - i >= 8; i += 8) {
            const uint16x8_t raw = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(bytes + size_t(i) * 2)));
            // As on x86, leave the first batch containing a restart and
            // everything after it to the exact scalar path below.
            if (restart_enabled && vmaxvq_u16(vceqq_u16(raw, vdupq_n_u16(0xffff)))) break;
            const uint32x4_t low = vaddq_u32(vmovl_u16(vget_low_u16(raw)), offset);
            const uint32x4_t high = vaddq_u32(vmovl_u16(vget_high_u16(raw)), offset);
            vst1q_u32(out + i, low);
            vst1q_u32(out + i + 4, high);
            lowest = vminq_u32(lowest, vminq_u32(low, high));
            highest = vmaxq_u32(highest, vmaxq_u32(low, high));
        }
    } else {
        for (; count - i >= 4; i += 4) {
            const uint32x4_t raw = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(bytes + size_t(i) * 4)));
            if (restart_enabled && vmaxvq_u32(vceqq_u32(raw, vdupq_n_u32(~0u)))) break;
            const uint32x4_t value = vaddq_u32(raw, offset);
            vst1q_u32(out + i, value);
            lowest = vminq_u32(lowest, value);
            highest = vmaxq_u32(highest, value);
        }
    }
    scan.lowest = vminvq_u32(lowest);
    scan.highest = vmaxvq_u32(highest);
#endif
    for (; i < count; ++i) {
        const uint8_t* at = bytes + size_t(i) * (wide ? 4 : 2);
        const uint32_t index = wide ? uint32_t(at[0]) << 24 | uint32_t(at[1]) << 16 | uint32_t(at[2]) << 8 | at[3]
                                    : uint32_t(at[0]) << 8 | at[1];
        if (restart_enabled && index == restart) {
            out[i] = restart;
            scan.restart = true;
            continue;
        }
        const uint32_t vertex = base + index;
        out[i] = vertex;
        scan.lowest = (std::min)(scan.lowest, vertex);
        scan.highest = (std::max)(scan.highest, vertex);
    }
    return scan;
}

#if (defined(__clang__) || defined(__GNUC__)) && (defined(_M_X64) || defined(__x86_64__))
__attribute__((target("ssse3")))
#endif
void swap_texture_bytes(std::span<uint8_t> bytes, uint32_t endian) {
    size_t i = 0;
    switch (endian) {
    case 1: {
#if defined(_M_X64) || defined(__x86_64__)
        const __m128i order = _mm_setr_epi8(1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14);
        for (; i + 16 <= bytes.size(); i += 16) {
            auto* at = reinterpret_cast<__m128i*>(bytes.data() + i);
            _mm_storeu_si128(at, _mm_shuffle_epi8(_mm_loadu_si128(at), order));
        }
#elif defined(__ARM_NEON)
        for (; i + 16 <= bytes.size(); i += 16)
            vst1q_u8(bytes.data() + i, vrev16q_u8(vld1q_u8(bytes.data() + i)));
#endif
        for (; i + 2 <= bytes.size(); i += 2) std::swap(bytes[i], bytes[i + 1]);
        break;
    }
    case 2:
        swap_words(bytes);
        break;
    case 3: {
#if defined(_M_X64) || defined(__x86_64__)
        const __m128i order = _mm_setr_epi8(2,3,0,1,6,7,4,5,10,11,8,9,14,15,12,13);
        for (; i + 16 <= bytes.size(); i += 16) {
            auto* at = reinterpret_cast<__m128i*>(bytes.data() + i);
            _mm_storeu_si128(at, _mm_shuffle_epi8(_mm_loadu_si128(at), order));
        }
#elif defined(__ARM_NEON)
        for (; i + 16 <= bytes.size(); i += 16)
            vst1q_u8(bytes.data() + i, vreinterpretq_u8_u16(vrev32q_u16(
                vreinterpretq_u16_u8(vld1q_u8(bytes.data() + i)))));
#endif
        for (; i + 4 <= bytes.size(); i += 4) {
            std::swap(bytes[i], bytes[i + 2]);
            std::swap(bytes[i + 1], bytes[i + 3]);
        }
        break;
    }
    default:
        break;
    }
}

uint32_t tiled_block_index(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t block_bytes) {
    const uint32_t aligned = (pitch_blocks + 31) & ~31u;
    const uint32_t log_bpp = (block_bytes >> 2) + ((block_bytes >> 1) >> (block_bytes >> 2));
    const uint32_t macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (log_bpp + 7);
    const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << log_bpp;
    const uint32_t offset = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4);
    return (((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> log_bpp;
}

namespace {
template<uint32_t BlockBytes>
void untile_blocks(std::span<const uint8_t> tiled, const TextureLayout& layout,
                   std::span<uint8_t> linear) {
    const uint32_t pitch = layout.row_bytes / BlockBytes;
    for (uint32_t y = 0; y < layout.rows; ++y)
        for (uint32_t x = 0; x < pitch; ++x) {
            const size_t from = size_t(tiled_block_index(x, y, pitch, BlockBytes)) * BlockBytes;
            if (from + BlockBytes > tiled.size()) continue;
            // Constant-sized copies become unaligned loads/stores, instead
            // of one out-of-line memcpy call per texel/compressed block.
            std::memcpy(linear.data() + size_t(y) * layout.row_bytes + size_t(x) * BlockBytes,
                        tiled.data() + from, BlockBytes);
        }
}
}

std::vector<uint8_t> untile_texture(std::span<const uint8_t> tiled, const TextureLayout& layout) {
    const uint32_t pitch_blocks = layout.row_bytes / layout.block_bytes;
    std::vector<uint8_t> linear(size_t(layout.row_bytes) * layout.rows);
    if (layout.base_x_blocks || layout.base_y_blocks) {
        const uint32_t width_blocks = (layout.width + layout.block_width - 1) / layout.block_width;
        for (uint32_t y = 0; y < layout.rows; ++y)
            for (uint32_t x = 0; x < width_blocks; ++x) {
                const uint32_t guest_x = x + layout.base_x_blocks, guest_y = y + layout.base_y_blocks;
                const size_t block = layout.tiled
                    ? tiled_block_index(guest_x, guest_y, pitch_blocks, layout.block_bytes)
                    : size_t(guest_y) * pitch_blocks + guest_x;
                const size_t from = block * layout.block_bytes;
                if (from + layout.block_bytes > tiled.size()) continue;
                std::memcpy(linear.data() + size_t(y) * layout.row_bytes + size_t(x) * layout.block_bytes,
                            tiled.data() + from, layout.block_bytes);
            }
        return linear;
    }
    switch (layout.block_bytes) {
    case 4: untile_blocks<4>(tiled, layout, linear); return linear;
    case 8: untile_blocks<8>(tiled, layout, linear); return linear;
    case 16: untile_blocks<16>(tiled, layout, linear); return linear;
    default: break;
    }
    for (uint32_t y = 0; y < layout.rows; ++y)
        for (uint32_t x = 0; x < pitch_blocks; ++x) {
            const size_t from = size_t(tiled_block_index(x, y, pitch_blocks, layout.block_bytes)) * layout.block_bytes;
            if (from + layout.block_bytes > tiled.size()) continue;
            std::memcpy(linear.data() + size_t(y) * layout.row_bytes + size_t(x) * layout.block_bytes,
                        tiled.data() + from, layout.block_bytes);
        }
    return linear;
}

bool depth_texture_placeholder = false;

std::optional<TextureLayout> linear_texture_layout(const TextureFetch& fetch) {
    if (fetch.dimension != TextureDimension::two) return std::nullopt;
    TextureLayout layout{};
    switch (fetch.format) {
    case 18: layout = {RenderFormat::BC1_UNORM, 4, 8}; break;   // k_DXT1
    case 19: layout = {RenderFormat::BC2_UNORM, 4, 16}; break;  // k_DXT2_3
    case 20: layout = {RenderFormat::BC3_UNORM, 4, 16}; break;  // k_DXT4_5
    case 2: layout = {RenderFormat::R8_UNORM, 1, 1}; break;     // k_8
    case 15:                                                     // k_4_4_4_4
        // Linear unsigned normalized textures only. The two-byte guest
        // layout is expanded before upload, retaining the selected view.
        if (fetch.tiled || fetch.endian > 1 || fetch.signs || fetch.numeric_integer || fetch.exp_adjust)
            return std::nullopt;
        if (fetch.swizzle == 0x688) layout = {RenderFormat::R8G8B8A8_UNORM, 1, 2};
        else if (fetch.swizzle == 0x60A) layout = {RenderFormat::B8G8R8A8_UNORM, 1, 2};
        else return std::nullopt;
        break;
    case 6:                                                       // k_8_8_8_8
        // After the 8-in-32 swap component X is the lowest byte. Identity
        // (XYZW) and D3DFMT_A8R8G8B8's ZYXW swizzles map to byte orders.
        if (fetch.endian != 2) return std::nullopt;
        if (fetch.swizzle == 0x688) layout = {RenderFormat::R8G8B8A8_UNORM, 1, 4};
        else if (fetch.swizzle == 0x60A) layout = {RenderFormat::B8G8R8A8_UNORM, 1, 4};
        else return std::nullopt;
        break;
    case 23:                                                      // k_24_8 (depth)
        if (!depth_texture_placeholder) return std::nullopt;
        layout = {RenderFormat::R8G8B8A8_UNORM, 1, 4};
        break;
    case 32:                                                      // k_16_16_16_16_FLOAT
        if (!depth_texture_placeholder) return std::nullopt;
        layout = {RenderFormat::R16G16B16A16_FLOAT, 1, 8};
        break;
    default: return std::nullopt;
    }
    layout.width = fetch.width;
    layout.height = fetch.height;
    // Xenia texture_util::GetPackedMipOffset at mip zero: if the shorter
    // dimension is at most 16, the base is inside the packed tail. Compare
    // rounded-up log2 sizes, not raw dimensions, and convert texels to blocks.
    // Larger bases still start at (0,0); loading lower mip levels is separate.
    if (fetch.packed_mips && fetch.width && fetch.height && (std::min)(fetch.width, fetch.height) <= 16) {
        if (std::bit_width(fetch.width - 1) > std::bit_width(fetch.height - 1))
            layout.base_y_blocks = 16 / layout.block_width;
        else
            layout.base_x_blocks = 16 / layout.block_width;
    }
    // The fetch pitch counts 32-texel units; rows are rows of blocks.
    const uint32_t pitch_texels = (std::max)(fetch.pitch * 32,
        fetch.width + layout.base_x_blocks * layout.block_width);  // parenthesized: windows.h max
    layout.row_bytes = pitch_texels / layout.block_width * layout.block_bytes;
    layout.rows = (fetch.height + layout.block_width - 1) / layout.block_width;
    layout.tiled = fetch.tiled;
    layout.guest_rows = layout.rows + layout.base_y_blocks;
    if (fetch.tiled) {
        // Tiled surfaces are stored in whole 32x32-block tiles. The tiling
        // below holds for blocks of 4 bytes or more (8888 and DXT); one-byte
        // texels tile differently and are not supported yet.
        if (layout.block_bytes < 4) return std::nullopt;
        layout.row_bytes = ((pitch_texels / layout.block_width + 31) & ~31u) * layout.block_bytes;
        layout.guest_rows = (layout.guest_rows + 31) & ~31u;
    }
    return layout;
}

namespace {
uint32_t log2_ceil(uint32_t value) { return value <= 1 ? 0 : uint32_t(std::bit_width(value - 1)); }
uint32_t align_up(uint32_t value, uint32_t alignment) { return (value + alignment - 1) / alignment * alignment; }
}

uint32_t packed_mip_level(uint32_t width, uint32_t height) {
    const uint32_t log2_size = log2_ceil((std::min)(width, height));
    return log2_size > 4 ? log2_size - 4 : 0;
}

TexelOffset packed_mip_offset(uint32_t width, uint32_t height, uint32_t relative) {
    // 16, 8 and 4 texel levels at 16, 8 and 4 along one axis; the 2 and 1
    // texel levels at 8 and 4 along the other (Xenia's packed tile diagram).
    const uint32_t first = relative < 3 ? 16u >> relative : 0;
    const uint32_t second = relative >= 3 && relative - 2 < 5 ? 16u >> (relative - 2) : 0;
    if (log2_ceil(width) > log2_ceil(height)) return {second, first};  // wide: stacked down y
    return {first, second};
}

uint32_t texture_level_count(const TextureFetch& fetch) {
    const uint32_t chain = uint32_t(std::bit_width((std::max)(fetch.width, fetch.height)));
    return (std::max)(1u, (std::min)(fetch.max_mip + 1, chain));
}

std::vector<TextureMipLevel> texture_mip_levels(const TextureFetch& fetch, const TextureLayout& base, uint32_t count) {
    std::vector<TextureMipLevel> levels;
    if (count < 2) return levels;
    const uint32_t packed = fetch.packed_mips ? packed_mip_level(fetch.width, fetch.height) : UINT32_MAX;
    if (packed != 0 && !fetch.mip_address) return levels;
    const uint32_t block = base.block_width, bytes = base.block_bytes;
    const uint32_t width_pow2 = std::bit_ceil(fetch.width), height_pow2 = std::bit_ceil(fetch.height);
    // Storage of mip level s >= 1: power-of-two size, pitch in whole tiles
    // (tiled) or 256-byte rows (linear), height in whole 32-block tiles.
    struct Storage { uint32_t row_bytes, rows; uint64_t size; };
    const auto storage = [&](uint32_t level) {
        const uint32_t width_blocks = ((std::max)(width_pow2 >> level, 1u) + block - 1) / block;
        const uint32_t height_blocks = ((std::max)(height_pow2 >> level, 1u) + block - 1) / block;
        const uint32_t row_bytes = base.tiled ? align_up(width_blocks, 32) * bytes : align_up(width_blocks * bytes, 256);
        const uint32_t rows = align_up(height_blocks, 32);
        return Storage{row_bytes, rows, (uint64_t(row_bytes) * rows + 4095) / 4096 * 4096};
    };
    uint64_t offset = 0;      // from the mip address to storage level `next`
    uint32_t next = 1;
    for (uint32_t level = 1; level < count; ++level) {
        TextureMipLevel out{};
        out.level = level;
        TextureLayout& layout = out.layout;
        layout = base;
        layout.width = (std::max)(fetch.width >> level, 1u);
        layout.height = (std::max)(fetch.height >> level, 1u);
        layout.rows = (layout.height + block - 1) / block;
        layout.base_x_blocks = layout.base_y_blocks = 0;
        const uint32_t stored = (std::min)(level, packed);
        if (stored == 0) {
            // The base is in the packed tail: so is the whole chain.
            out.address = fetch.base_address;
            layout.row_bytes = base.row_bytes;
        } else {
            for (; next < stored; ++next) offset += storage(next).size;
            out.address = uint32_t(fetch.mip_address + offset);
            layout.row_bytes = storage(stored).row_bytes;
        }
        if (level >= packed) {
            const TexelOffset at = packed_mip_offset(fetch.width, fetch.height, level - packed);
            layout.base_x_blocks = at.x / block;
            layout.base_y_blocks = at.y / block;
        }
        // A level never reads past its own pitch.
        const uint32_t width_blocks = (layout.width + block - 1) / block;
        layout.row_bytes = (std::max)(layout.row_bytes, (layout.base_x_blocks + width_blocks) * bytes);
        if (layout.tiled) layout.row_bytes = align_up(layout.row_bytes / bytes, 32) * bytes;
        layout.guest_rows = layout.rows + layout.base_y_blocks;
        if (layout.tiled) layout.guest_rows = align_up(layout.guest_rows, 32);
        out.bytes = uint64_t(layout.row_bytes) * layout.guest_rows;
        levels.push_back(out);
    }
    return levels;
}

void decode_rgba4(std::vector<uint8_t>& bytes, TextureLayout& layout) {
    // Xenos X/Y/Z/W occupy successive low-to-high nibbles after the endian
    // swap (Xenia pixel_formats.xesli, XeR4G4B4A4ToB4G4R4A4). Expanding each
    // nibble retains alpha; replacing this format with white exposes the
    // otherwise transparent ribbon geometry drawn during the race.
    std::vector<uint8_t> texels(size_t(layout.width) * layout.height * 4);
    for (uint32_t y = 0; y < layout.height; ++y)
        for (uint32_t x = 0; x < layout.width; ++x) {
            const size_t from = size_t(y) * layout.row_bytes + size_t(x) * 2;
            if (from + 2 > bytes.size()) continue;
            const uint16_t packed = uint16_t(bytes[from] | uint16_t(bytes[from + 1]) << 8);
            const size_t to = (size_t(y) * layout.width + x) * 4;
            for (uint32_t channel = 0; channel < 4; ++channel)
                texels[to + channel] = uint8_t(((packed >> (channel * 4)) & 15) * 17);
        }
    bytes = std::move(texels);
    layout.block_width = 1;
    layout.block_bytes = 4;
    layout.row_bytes = layout.width * 4;
    layout.rows = layout.guest_rows = layout.height;
    layout.tiled = false;
    layout.base_x_blocks = layout.base_y_blocks = 0;
}

namespace {
// The colour half of a BC block (all of BC1): four RGBA texels from two
// RGB565 end points, written into out[16][4]. BC1's three-colour mode (first
// end point not above the second) makes index 3 transparent black; BC2 and
// BC3 always use four colours.
void decode_color_block(const uint8_t* block, bool bc1, uint8_t out[16][4]) {
    const uint16_t c0 = uint16_t(block[0] | block[1] << 8), c1 = uint16_t(block[2] | block[3] << 8);
    uint8_t palette[4][4];
    const auto expand = [](uint16_t c, uint8_t* rgb) {
        rgb[0] = uint8_t((c >> 11 & 31) * 255 / 31);
        rgb[1] = uint8_t((c >> 5 & 63) * 255 / 63);
        rgb[2] = uint8_t((c & 31) * 255 / 31);
    };
    expand(c0, palette[0]);
    expand(c1, palette[1]);
    palette[0][3] = palette[1][3] = 255;
    const bool four = !bc1 || c0 > c1;
    for (int channel = 0; channel < 3; ++channel) {
        const int a = palette[0][channel], b = palette[1][channel];
        if (four) {
            palette[2][channel] = uint8_t((2 * a + b + 1) / 3);
            palette[3][channel] = uint8_t((a + 2 * b + 1) / 3);
        } else {
            palette[2][channel] = uint8_t((a + b) / 2);
            palette[3][channel] = 0;
        }
    }
    palette[2][3] = 255;
    palette[3][3] = four ? 255 : 0;
    const uint32_t indices = uint32_t(block[4]) | uint32_t(block[5]) << 8 | uint32_t(block[6]) << 16 | uint32_t(block[7]) << 24;
    for (int texel = 0; texel < 16; ++texel) std::memcpy(out[texel], palette[indices >> (2 * texel) & 3], 4);
}

// BC3's alpha half: two end points and sixteen 3-bit indices.
void decode_alpha_block(const uint8_t* block, uint8_t out[16][4]) {
    const int a0 = block[0], a1 = block[1];
    int palette[8] = {a0, a1};
    if (a0 > a1) {
        for (int i = 1; i < 7; ++i) palette[i + 1] = ((7 - i) * a0 + i * a1 + 3) / 7;
    } else {
        for (int i = 1; i < 5; ++i) palette[i + 1] = ((5 - i) * a0 + i * a1 + 2) / 5;
        palette[6] = 0;
        palette[7] = 255;
    }
    uint64_t indices = 0;
    for (int i = 0; i < 6; ++i) indices |= uint64_t(block[2 + i]) << (8 * i);
    for (int texel = 0; texel < 16; ++texel) out[texel][3] = uint8_t(palette[indices >> (3 * texel) & 7]);
}
}

void decode_block_compression(std::vector<uint8_t>& bytes, TextureLayout& layout) {
    const RenderFormat format = layout.format;
    if (format != RenderFormat::BC1_UNORM && format != RenderFormat::BC2_UNORM && format != RenderFormat::BC3_UNORM) return;
    const uint32_t width = layout.width, height = layout.height;
    const uint32_t blocks_wide = (width + 3) / 4;
    std::vector<uint8_t> texels(size_t(width) * height * 4);
    uint8_t decoded[16][4];
    for (uint32_t by = 0; by < layout.rows; ++by)
        for (uint32_t bx = 0; bx < blocks_wide; ++bx) {
            const size_t at = size_t(by) * layout.row_bytes + size_t(bx) * layout.block_bytes;
            if (at + layout.block_bytes > bytes.size()) continue;
            const uint8_t* block = bytes.data() + at;
            if (format == RenderFormat::BC1_UNORM) {
                decode_color_block(block, true, decoded);
            } else {
                decode_color_block(block + 8, false, decoded);
                if (format == RenderFormat::BC2_UNORM) {
                    for (int texel = 0; texel < 16; ++texel)
                        decoded[texel][3] = uint8_t((block[texel / 2] >> (4 * (texel & 1)) & 15) * 17);
                } else {
                    decode_alpha_block(block, decoded);
                }
            }
            for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y)
                for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x)
                    std::memcpy(texels.data() + (size_t(by * 4 + y) * width + bx * 4 + x) * 4, decoded[y * 4 + x], 4);
        }
    bytes = std::move(texels);
    layout.format = RenderFormat::R8G8B8A8_UNORM;
    layout.block_width = 1;
    layout.block_bytes = 4;
    layout.row_bytes = width * 4;
    layout.rows = height;
    layout.guest_rows = height;
    layout.tiled = false;
    layout.base_x_blocks = layout.base_y_blocks = 0;
}

namespace {
void put_bits(uint8_t* block, uint32_t at, uint32_t count, uint32_t value) {
    for (uint32_t i = 0; i < count; ++i)
        if (value >> i & 1) block[(at + i) / 8] |= uint8_t(1u << ((at + i) % 8));
}

// ASTC's trit packing (integer sequence encoding): the five trits, 0..2,
// that eight bits stand for, as the specification decodes them.
void unpack_trits(uint32_t packed, uint8_t trits[5]) {
    const auto bit = [&](int at) { return packed >> at & 1; };
    uint32_t c;
    if ((packed >> 2 & 7) == 7) {
        c = (packed >> 5 & 7) << 2 | (packed & 3);
        trits[4] = trits[3] = 2;
    } else {
        c = packed & 31;
        if ((packed >> 5 & 3) == 3) {
            trits[4] = 2;
            trits[3] = uint8_t(bit(7));
        } else {
            trits[4] = uint8_t(bit(7));
            trits[3] = uint8_t(packed >> 5 & 3);
        }
    }
    if ((c & 3) == 3) {
        trits[2] = 2;
        trits[1] = uint8_t(c >> 4 & 1);
        trits[0] = uint8_t((c >> 3 & 1) << 1 | ((c >> 2 & 1) & ~(c >> 3) & 1));
    } else if ((c >> 2 & 3) == 3) {
        trits[2] = trits[1] = 2;
        trits[0] = uint8_t(c & 3);
    } else {
        trits[2] = uint8_t(c >> 4 & 1);
        trits[1] = uint8_t(c >> 2 & 3);
        trits[0] = uint8_t((c >> 1 & 1) << 1 | ((c & 1) & ~(c >> 1) & 1));
    }
}

// The eight bits for five trits: the first packing that decodes to them.
uint32_t pack_trits(const uint8_t trits[5]) {
    static const auto table = [] {
        std::array<uint8_t, 243> packed{};
        std::array<bool, 243> found{};
        for (uint32_t value = 0; value < 256; ++value) {
            uint8_t t[5];
            unpack_trits(value, t);
            const uint32_t index = t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])));
            if (!found[index]) { found[index] = true; packed[index] = uint8_t(value); }
        }
        return packed;
    }();
    return table[trits[0] + 3 * (trits[1] + 3 * (trits[2] + 3 * (trits[3] + 3 * trits[4])))];
}

// An ASTC 4x4 block with one partition and LDR RGB direct end points (colour
// endpoint mode 8). Its sixteen weights are positions from e0 (0) to e1
// (`steps` - 1): with 4 steps 2-bit weights (0, 21, 43, 64 of 64), with 3
// steps trits (0, 32, 64; 26 bits). Either way the bits left for the six end
// point values hold them as plain bytes.
void put_astc_block(uint8_t* block, int e0[3], int e1[3], uint8_t weights[16], int steps) {
    // A decoder swaps the end points and contracts blue when the second sums
    // to less than the first, so that order is kept by turning the line round.
    if (e1[0] + e1[1] + e1[2] < e0[0] + e0[1] + e0[2]) {
        for (int channel = 0; channel < 3; ++channel) std::swap(e0[channel], e1[channel]);
        for (int texel = 0; texel < 16; ++texel) weights[texel] = uint8_t(steps - 1 - weights[texel]);
    }
    std::memset(block, 0, 16);
    // Block mode: 4x4 weights, single plane, weight range 4 (2 bits) or 3 (trits).
    put_bits(block, 0, 11, steps == 4 ? 0x042 : 0x051);
    put_bits(block, 11, 2, 0);  // one partition
    put_bits(block, 13, 4, 8);  // colour endpoint mode 8
    for (int channel = 0; channel < 3; ++channel) {
        put_bits(block, 17 + 16 * channel, 8, uint32_t(e0[channel]));
        put_bits(block, 25 + 16 * channel, 8, uint32_t(e1[channel]));
    }
    // The weights' bits in order, then into the block from its top bit down.
    uint8_t stream[8] = {};
    uint32_t length = 0;
    if (steps == 4) {
        for (int texel = 0; texel < 16; ++texel) put_bits(stream, uint32_t(2 * texel), 2, weights[texel]);
        length = 32;
    } else {
        // Groups of five trits in eight bits each; the sixteenth weight alone
        // needs the group's first two bits (the rest read as zero).
        for (int group = 0; group < 4; ++group) {
            uint8_t trits[5] = {};
            for (int i = 0; i < 5 && group * 5 + i < 16; ++i) trits[i] = weights[group * 5 + i];
            put_bits(stream, uint32_t(8 * group), group < 3 ? 8 : 2, pack_trits(trits));
        }
        length = 26;
    }
    for (uint32_t at = 0; at < length; ++at)
        if (stream[at / 8] >> (at % 8) & 1) block[(127 - at) / 8] |= uint8_t(1u << ((127 - at) % 8));
}

// One BC1 block as ASTC; false for transparent black, which ASTC cannot
// give alongside the colours on one line.
bool bc1_block_to_astc(const uint8_t* bc1, uint8_t* astc) {
    const uint16_t c0 = uint16_t(bc1[0] | bc1[1] << 8), c1 = uint16_t(bc1[2] | bc1[3] << 8);
    const auto expand = [](uint16_t c, int* rgb) {
        rgb[0] = int((c >> 11 & 31) * 255 / 31);
        rgb[1] = int((c >> 5 & 63) * 255 / 63);
        rgb[2] = int((c & 31) * 255 / 31);
    };
    int e0[3], e1[3];
    expand(c0, e0);
    expand(c1, e1);
    const uint32_t indices = uint32_t(bc1[4]) | uint32_t(bc1[5]) << 8 | uint32_t(bc1[6]) << 16 | uint32_t(bc1[7]) << 24;
    uint8_t weights[16];
    if (c0 > c1) {
        // Four colours: c0, c1, then the thirds between them.
        static constexpr uint8_t position[4] = {0, 3, 1, 2};
        for (int texel = 0; texel < 16; ++texel) weights[texel] = position[indices >> (2 * texel) & 3];
        put_astc_block(astc, e0, e1, weights, 4);
        return true;
    }
    // Three colours: c0, c1, their midpoint, and transparent black (index 3).
    static constexpr uint8_t position[4] = {0, 2, 1, 0};
    for (int texel = 0; texel < 16; ++texel) {
        const uint32_t index = indices >> (2 * texel) & 3;
        if (index == 3) return false;
        weights[texel] = position[index];
    }
    put_astc_block(astc, e0, e1, weights, 3);
    return true;
}
}

bool transcode_bc1_to_astc(std::vector<uint8_t>& bytes, TextureLayout& layout) {
    if (layout.format != RenderFormat::BC1_UNORM) return false;
    const uint32_t blocks_wide = (layout.width + 3) / 4;
    std::vector<uint8_t> astc(size_t(blocks_wide) * layout.rows * 16);
    for (uint32_t by = 0; by < layout.rows; ++by)
        for (uint32_t bx = 0; bx < blocks_wide; ++bx) {
            const size_t at = size_t(by) * layout.row_bytes + size_t(bx) * layout.block_bytes;
            if (at + layout.block_bytes > bytes.size()) return false;
            if (!bc1_block_to_astc(bytes.data() + at, astc.data() + (size_t(by) * blocks_wide + bx) * 16)) return false;
        }
    bytes = std::move(astc);
    layout.format = RenderFormat::ASTC_4X4_UNORM;
    layout.block_bytes = 16;
    layout.row_bytes = blocks_wide * 16;
    layout.guest_rows = layout.rows;
    layout.tiled = false;
    layout.base_x_blocks = layout.base_y_blocks = 0;
    return true;
}

namespace {
plume::RenderTextureAddressMode address_mode(uint32_t clamp) {
    using Mode = plume::RenderTextureAddressMode;
    switch (clamp) {
    case 0: return Mode::WRAP;
    case 1: return Mode::MIRROR;
    case 2: case 4: return Mode::CLAMP;
    case 3: case 5: return Mode::MIRROR_ONCE;
    default: return Mode::BORDER;
    }
}
plume::RenderFilter filter(uint32_t value) {
    return value == 0 ? plume::RenderFilter::NEAREST : plume::RenderFilter::LINEAR;
}
}

uint32_t anisotropy_level() {
    static const uint32_t level = [] {
        const char* text = std::getenv("SFR_ANISOTROPY");
        const uint32_t value = text ? uint32_t(std::strtoul(text, nullptr, 10)) : 0;
        return value == 2 || value == 4 || value == 8 || value == 16 ? value : 0u;
    }();
    return level;
}

plume::RenderSamplerDesc fetch_sampler(const FetchWords& words, bool mips, uint32_t anisotropy) {
    plume::RenderSamplerDesc desc;
    desc.addressU = address_mode((words[0] >> 10) & 7);
    desc.addressV = address_mode((words[0] >> 13) & 7);
    desc.addressW = address_mode((words[0] >> 16) & 7);
    desc.magFilter = filter((words[3] >> 19) & 3);
    desc.minFilter = filter((words[3] >> 21) & 3);
    desc.mipmapMode = ((words[3] >> 23) & 3) == 1 ? plume::RenderMipmapMode::LINEAR : plume::RenderMipmapMode::NEAREST;
    desc.maxAnisotropy = 1;
    desc.anisotropyEnabled = false;
    if (anisotropy >= 2 && desc.minFilter == plume::RenderFilter::LINEAR && desc.magFilter == plume::RenderFilter::LINEAR &&
        ((words[3] >> 23) & 3) != 2) {
        desc.anisotropyEnabled = true;
        desc.maxAnisotropy = (std::min)(anisotropy, 16u);
    }
    if (mips) {
        // w4: mip_min_level [2:5] and lod_bias [12:21] (signed, 1/32 steps).
        // mip_max_level [6:9] needs no clamp: the texture is created with
        // exactly that many levels (the renderer keys textures by it), so
        // leaving it out keeps the number of distinct samplers down. Mip
        // filter 2 is "base map": no mipping, min mip only.
        const uint32_t lowest = (words[4] >> 2) & 0xF;
        int32_t bias = int32_t((words[4] >> 12) & 0x3FF);
        if (bias >= 512) bias -= 1024;
        desc.mipLODBias = (std::clamp)(float(bias) / 32.0f, -15.0f, 15.0f);
        desc.minLOD = float(lowest);
        if (((words[3] >> 23) & 3) == 2) desc.maxLOD = float(lowest);
    }
    return desc;
}
}
