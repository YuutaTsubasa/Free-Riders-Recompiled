// The translator needs none of the packer/compressor/platform PCH dependencies.
#pragma once
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include <fmt/format.h>
template<typename T> static T byteSwap(T value) {
    if constexpr (sizeof(T) == 1) return value;
    else if constexpr (sizeof(T) == 2) return static_cast<T>(__builtin_bswap16(static_cast<uint16_t>(value)));
    else if constexpr (sizeof(T) == 4) return static_cast<T>(__builtin_bswap32(static_cast<uint32_t>(value)));
    else return static_cast<T>(__builtin_bswap64(static_cast<uint64_t>(value)));
}
template<typename T> struct be {
    T value;
    T get() const {
        if constexpr (std::is_enum_v<T>) return T(byteSwap(std::underlying_type_t<T>(value)));
        else return byteSwap(value);
    }
    operator T() const { return get(); }
};
struct ShaderRecompiler;
struct VertexFetchInstruction;
struct TextureFetchInstruction;
namespace sfr::shaders {
bool emit_raw_fetch(ShaderRecompiler&, const VertexFetchInstruction&, uint32_t);
bool emit_texture_fetch(ShaderRecompiler&, const TextureFetchInstruction&);
}
