// SPDX-License-Identifier: GPL-3.0-or-later
// BOOT2: shader asset index. Instead of scanning every asset file (about 1.7 GB, ~33 s) for embedded shader
// containers, a shipped index lists where each container lives: file, packing, offset, length and its XXH64.
// It contains no shader bytes. A missing, stale (asset fingerprint differs) or corrupt index falls back to the
// full scan, which then writes a local index for the next launch.
#pragma once
#include "shader_library.h"
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace sfr::shaders {
enum class AssetPacking : uint8_t { raw = 0, xctd = 1, xex = 2 };
struct AssetIndexFile {
    std::string path;  // relative to the asset root, '/' separators
    uint64_t size = 0;
    AssetPacking packing = AssetPacking::raw;
    bool operator==(const AssetIndexFile&) const = default;
};
struct AssetIndexEntry {
    uint32_t file = 0;    // index into AssetIndex::files
    uint64_t offset = 0;  // in the unpacked file bytes
    uint32_t size = 0;
    uint64_t hash = 0;    // XXH64 seed 0 of the container (ShaderKey::hash)
    ShaderType type = ShaderType::vertex;
    bool operator==(const AssetIndexEntry&) const = default;
};
struct AssetIndex {
    uint64_t fingerprint = 0;            // over every regular file under the root: relative path and size
    std::vector<AssetIndexFile> files;   // files holding at least one indexed container
    std::vector<AssetIndexEntry> entries;  // scan order, first occurrence of each key
    bool operator==(const AssetIndex&) const = default;
};
struct AssetListing {
    std::vector<std::pair<std::string, uint64_t>> files;  // sorted relative paths and sizes
    uint64_t fingerprint = 0;
};
AssetListing list_assets(const std::filesystem::path& root);
uint64_t asset_fingerprint(const std::vector<std::pair<std::string, uint64_t>>& sorted_files);
std::vector<uint8_t> encode_asset_index(const AssetIndex&);
bool decode_asset_index(std::span<const uint8_t>, AssetIndex&, std::string& reason) noexcept;
// The full scan (identical results and order to extract_shaders); records the index when requested.
std::vector<ShaderSource> scan_shaders(const std::filesystem::path& root, TranslationOptions options, AssetIndex* index);

struct ShaderAssetsOptions {
    std::filesystem::path shipped;  // read-only index next to the executable (may be empty)
    std::filesystem::path local;    // written after a fallback scan (may be empty: no write)
    bool use_index = true;          // false: always scan (CORE_SHADER_ASSET_INDEX=off)
};
struct ShaderAssetsStats {
    std::string mode = "closed";  // closed, shipped, local, scan
    std::string reason;           // why an index was rejected (last one)
    double open_ms = 0, scan_ms = 0;
    size_t entries = 0, reads = 0, fallbacks = 0;
    bool local_written = false;
};
// Thread-safe lookup of shader microcode by key (hash and type; the options are ignored). Opens lazily.
class ShaderAssets {
public:
    ShaderAssets(std::filesystem::path root, TranslationOptions options, ShaderAssetsOptions settings);
    std::optional<std::vector<uint8_t>> find(const ShaderKey& key);
    // Every listed container, as (hash, shader type).
    std::vector<std::pair<uint64_t, uint8_t>> ids();
    ShaderAssetsStats stats() const;
    const std::filesystem::path& root() const { return root_; }

private:
    using Id = std::pair<uint64_t, uint8_t>;
    void open_locked();
    bool try_index_locked(const std::filesystem::path& path, const char* mode, uint64_t fingerprint);
    void scan_locked(const std::string& why);
    std::shared_ptr<const std::vector<uint8_t>> unpacked_locked(uint32_t file);
    std::filesystem::path root_;
    TranslationOptions options_;
    ShaderAssetsOptions settings_;
    mutable std::mutex mutex_;
    bool opened_ = false;
    AssetIndex index_;
    std::map<Id, size_t> by_key_;                    // index mode: entry position
    std::map<Id, std::vector<uint8_t>> scanned_;     // scan mode: microcode
    std::vector<std::pair<uint32_t, std::shared_ptr<const std::vector<uint8_t>>>> unpacked_;  // small LRU
    ShaderAssetsStats stats_;
};
// Reads the selection from CORE_SHADER_ASSET_INDEX (on|off, default on), CORE_SHADER_ASSET_INDEX_SHIPPED and
// CORE_SHADER_ASSET_INDEX_LOCAL; defaults: <exe>/pipeline-cache/shader-assets.index and
// shader-cache/assets.index (relative to the working directory, next to live.cache).
ShaderAssetsOptions shader_assets_config(const std::filesystem::path& exe_directory);
}  // namespace sfr::shaders
