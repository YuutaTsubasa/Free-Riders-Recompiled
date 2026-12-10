// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace sfr::shaders {
inline constexpr uint32_t translator_version = 9;
enum class ShaderType : uint32_t { vertex, pixel };
// Bits 0: raw fetch, 1..2: specialization, 3: live viewport epilogue.
struct TranslationOptions {
    uint32_t bits = 1;
    bool raw_fetch() const { return (bits & 1) != 0; }
    bool live_viewport() const { return (bits & 8) != 0; }
    uint32_t specialization() const { return (bits >> 1) & 3; }
    bool operator==(const TranslationOptions&) const = default;
};
struct ShaderKey {
    uint64_t hash = 0;
    ShaderType type = ShaderType::vertex;
    TranslationOptions options;
    bool operator==(const ShaderKey&) const = default;
};
struct ConstantRange { uint32_t first = 0, count = 0; };
struct VertexFetch {
    uint32_t instruction = 0, slot = 0, source_register = 0, source_component = 0;
    uint32_t stride_words = 0, format = 0, signed_format = 0, integer = 0;
    int32_t offset_words = 0, exponent_adjust = 0;
    uint32_t rounded_index = 0;
};
// A per-draw descriptor, not an on-disk record. base is an offset into the
// bound byte heap, never a guest address. bytes bounds the selected stream.
struct FetchConstants {
    uint32_t base = 0, bytes = 0, stride = 0, offset = 0;
    uint32_t format = 0, signed_format = 0, integer = 0, endian = 2;
    int32_t exponent_adjust = 0;
    uint32_t reserved[3] = {}; // reserved[0] bit 0: declaration BGRA -> RGBA; other bits zero.
};
static_assert(sizeof(FetchConstants) == 48);
struct Interpolator { uint32_t index = 0, usage = 0, usage_index = 0, register_index = 0; };
struct Reflection {
    std::vector<ConstantRange> floats, integers, booleans;
    std::vector<VertexFetch> vertex_fetches;
    std::vector<uint32_t> textures, samplers;
    std::vector<Interpolator> interpolators;
    // Raw fetch ABI: t0/space5 is one byte-address heap; b5/space4 is the table
    // of per-instruction descriptors (48 bytes each, in vertex_fetches order).
    uint32_t fetch_descriptor_bytes = 0;
};
struct TranslatedShader {
    std::vector<uint8_t> dxil, spirv;
    Reflection reflection;
    uint32_t version = translator_version;
    double translation_ms = 0, dxil_ms = 0, spirv_ms = 0;
};
struct ShaderSource { ShaderKey key; std::vector<uint8_t> microcode; std::string origin; };
struct PrewarmResult { size_t succeeded = 0; std::vector<std::string> failures; };
struct CacheStats { size_t loaded = 0, translated = 0, compiled = 0; bool rebuilt = false; double load_ms = 0; };
enum class ShaderFormats { dxil, dxil_and_spirv };

// microcode is the complete, bounded Xenos shader container, including its
// constant/default/declaration metadata. These bytes contain no guest pointers.
ShaderKey make_key(std::span<const uint8_t> microcode, TranslationOptions options = {});
std::string key_string(const ShaderKey& key);
std::vector<ShaderSource> extract_shaders(const std::filesystem::path& root, TranslationOptions options = {});

class ShaderLibrary {
public:
    explicit ShaderLibrary(std::filesystem::path cache_file = {}, unsigned jobs = 6,
                           ShaderFormats formats = ShaderFormats::dxil_and_spirv, bool lazy = false);
    ~ShaderLibrary();
    ShaderLibrary(const ShaderLibrary&) = delete;
    ShaderLibrary& operator=(const ShaderLibrary&) = delete;
    std::shared_ptr<const TranslatedShader> get(const ShaderKey& key, std::span<const uint8_t> microcode);
    // Cache-only; lazy disk records are validated before return. Pending/failed entries return null.
    std::shared_ptr<const TranslatedShader> cached(const ShaderKey& key) const;
    // Owns a copy of the manifest. The library must outlive the returned future.
    std::future<PrewarmResult> prewarm(std::vector<ShaderSource> manifest);
    CacheStats stats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
