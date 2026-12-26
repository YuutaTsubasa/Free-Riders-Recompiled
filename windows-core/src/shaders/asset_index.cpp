// SPDX-License-Identifier: GPL-3.0-or-later
#include "asset_index.h"
#include "container.h"
#include <Windows.h>
#include <xxhash.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>

namespace sfr::shaders {
namespace {
constexpr char index_magic[8] = {'S', 'F', 'R', 'S', 'A', 'I', 'X', '1'};
constexpr uint32_t index_version = 1;
constexpr size_t max_files = 1000000, max_entries = 1000000, max_path = 4096;
void need(bool value, const char* reason) { if (!value) throw std::invalid_argument(reason); }
void put32(std::vector<uint8_t>& b, uint32_t v) { for (unsigned i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
void put64(std::vector<uint8_t>& b, uint64_t v) { put32(b, uint32_t(v)); put32(b, uint32_t(v >> 32)); }
struct Reader {
    std::span<const uint8_t> bytes;
    size_t at = 0;
    std::span<const uint8_t> take(size_t n) {
        need(at <= bytes.size() && n <= bytes.size() - at, "short shader asset index");
        auto out = bytes.subspan(at, n); at += n; return out;
    }
    uint8_t byte() { return take(1)[0]; }
    uint32_t word() { auto b = take(4); return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24; }
    uint64_t wide() { const uint64_t lo = word(); return lo | uint64_t(word()) << 32; }
};
std::string relative_name(const std::filesystem::path& root, const std::filesystem::path& path) {
    auto text = std::filesystem::relative(path, root).generic_u8string();
    return std::string(text.begin(), text.end());
}
std::filesystem::path join(const std::filesystem::path& root, const std::string& relative) {
    return root / std::filesystem::path(std::u8string(relative.begin(), relative.end()));
}
std::vector<uint8_t> read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read asset " + path.string());
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), {});
    if (!in.eof() && in.fail()) throw std::runtime_error("asset read failed " + path.string());
    return data;
}
// Decompresses packed assets in place (xctd, then xex, as the scan always did); returns the last packing applied.
// Reading an entry back repeats the same steps, so only that value is compared.
AssetPacking unpack(const std::filesystem::path& path, std::vector<uint8_t>& data) {
    AssetPacking packing = AssetPacking::raw;
    if (data.size() >= 4 && be32(data, 0) == 0x0ff512ed) {
        try { data = unpack_xctd(data); } catch (const std::exception& e) { throw std::runtime_error(path.string() + ": " + e.what()); }
        packing = AssetPacking::xctd;
    }
    if (data.size() >= 4 && be32(data, 0) == 0x58455832) {
        try { data = unpack_game_xex(data); } catch (const std::exception& e) { throw std::runtime_error(path.string() + ": " + e.what()); }
        packing = AssetPacking::xex;
    }
    return packing;
}
std::string env(const char* name, const char* fallback) { const char* v = std::getenv(name); return v ? v : fallback; }
}  // namespace

uint64_t asset_fingerprint(const std::vector<std::pair<std::string, uint64_t>>& files) {
    XXH3_state_t* state = XXH3_createState();
    if (!state) throw std::bad_alloc();
    XXH3_64bits_reset(state);
    for (const auto& [name, size] : files) {
        XXH3_64bits_update(state, name.data(), name.size());
        const uint8_t zero = 0; XXH3_64bits_update(state, &zero, 1);
        uint8_t le[8]; for (unsigned i = 0; i < 8; ++i) le[i] = uint8_t(size >> (8 * i));
        XXH3_64bits_update(state, le, 8);
    }
    const auto out = XXH3_64bits_digest(state);
    XXH3_freeState(state);
    return out;
}
AssetListing list_assets(const std::filesystem::path& root) {
    AssetListing out;
    std::vector<std::filesystem::path> paths;
    for (const auto& item : std::filesystem::recursive_directory_iterator(root)) if (item.is_regular_file()) paths.push_back(item.path());
    std::sort(paths.begin(), paths.end());  // same order as the scan
    for (const auto& path : paths) out.files.emplace_back(relative_name(root, path), std::filesystem::file_size(path));
    out.fingerprint = asset_fingerprint(out.files);
    return out;
}
std::vector<uint8_t> encode_asset_index(const AssetIndex& index) {
    need(index.files.size() <= max_files && index.entries.size() <= max_entries, "shader asset index too large");
    std::vector<uint8_t> body;
    for (const auto& f : index.files) {
        need(!f.path.empty() && f.path.size() <= max_path && uint8_t(f.packing) <= 2, "invalid shader asset index file");
        put32(body, uint32_t(f.path.size())); body.insert(body.end(), f.path.begin(), f.path.end());
        put64(body, f.size); body.push_back(uint8_t(f.packing));
    }
    for (const auto& e : index.entries) {
        need(e.file < index.files.size() && e.size >= 36 && e.size <= 1024 * 1024, "invalid shader asset index entry");
        put32(body, e.file); put64(body, e.offset); put32(body, e.size); put64(body, e.hash); body.push_back(e.type == ShaderType::pixel ? 1 : 0);
    }
    std::vector<uint8_t> out(index_magic, index_magic + 8);
    put32(out, index_version); put32(out, translator_version); put64(out, index.fingerprint);
    put32(out, uint32_t(index.files.size())); put32(out, uint32_t(index.entries.size()));
    put64(out, XXH3_64bits(body.data(), body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
bool decode_asset_index(std::span<const uint8_t> bytes, AssetIndex& out, std::string& reason) noexcept {
    out = {};
    try {
        Reader r{bytes};
        need(!std::memcmp(r.take(8).data(), index_magic, 8), "shader asset index magic");
        need(r.word() == index_version, "shader asset index version");
        r.word();  // translator version: informational (the index describes assets, not translations)
        AssetIndex parsed; parsed.fingerprint = r.wide();
        const uint32_t files = r.word(), entries = r.word();
        need(files <= max_files && entries <= max_entries, "shader asset index counts");
        const uint64_t checksum = r.wide();
        const auto body = bytes.subspan(r.at);
        need(checksum == XXH3_64bits(body.data(), body.size()), "shader asset index checksum");
        parsed.files.reserve(files); parsed.entries.reserve(entries);
        for (uint32_t i = 0; i < files; ++i) {
            AssetIndexFile f;
            const uint32_t length = r.word(); need(length && length <= max_path, "shader asset index path");
            const auto name = r.take(length); f.path.assign(reinterpret_cast<const char*>(name.data()), name.size());
            need(f.path.find("..") == std::string::npos && f.path.front() != '/' && f.path.find(':') == std::string::npos, "shader asset index path escapes root");
            f.size = r.wide(); const uint8_t packing = r.byte(); need(packing <= 2, "shader asset index packing");
            f.packing = AssetPacking(packing);
            parsed.files.push_back(std::move(f));
        }
        for (uint32_t i = 0; i < entries; ++i) {
            AssetIndexEntry e;
            e.file = r.word(); e.offset = r.wide(); e.size = r.word(); e.hash = r.wide();
            const uint8_t type = r.byte();
            need(e.file < files && e.size >= 36 && e.size <= 1024 * 1024 && type <= 1, "shader asset index entry");
            e.type = type ? ShaderType::pixel : ShaderType::vertex;
            parsed.entries.push_back(e);
        }
        need(r.at == bytes.size(), "shader asset index trailing bytes");
        out = std::move(parsed); reason.clear(); return true;
    } catch (const std::exception& e) { reason = e.what(); return false; } catch (...) { reason = "shader asset index decode failed"; return false; }
}

std::vector<ShaderSource> scan_shaders(const std::filesystem::path& root, TranslationOptions options, AssetIndex* index) {
    std::vector<ShaderSource> result;
    std::set<std::string> seen;
    std::vector<std::filesystem::path> files;
    for (const auto& item : std::filesystem::recursive_directory_iterator(root)) if (item.is_regular_file()) files.push_back(item.path());
    std::sort(files.begin(), files.end());
    std::vector<std::pair<std::string, uint64_t>> listing;
    // Scan every file, including extensionless asset containers. No extension
    // list can establish coverage of embedded shader programs.
    for (const auto& path : files) {
        auto data = read_all(path);
        const uint64_t file_size = data.size();
        const auto packing = unpack(path, data);
        if (index) listing.emplace_back(relative_name(root, path), file_size);
        uint32_t file_slot = UINT32_MAX;
        for (size_t at = 0; at + 36 <= data.size(); at += 4) {
            if (data[at] != 0x10 || data[at + 1] != 0x2a || data[at + 2] != 0x11 || (data[at + 3] & ~0x21u)) continue;
            // Compressed/nonshader bytes can contain the four-byte marker.
            // Reserved header words distinguish those from shader candidates.
            if (!(data[at + 3] & 32) && (be32(data, at + 28) || be32(data, at + 32))) continue;
            size_t size = size_t(be32(data, at + 4)) + be32(data, at + 8);
            ShaderKey key;
            try {
                need(at <= data.size() && size <= data.size() - at, "shader range outside container");
                key = make_key(std::span(data).subspan(at, size), options);
            } catch (const std::exception& e) { throw std::runtime_error(path.string() + ":" + std::to_string(at) + ": " + e.what()); }
            auto bytes = std::span(data).subspan(at, size);
            if (seen.insert(key_string(key)).second) {
                result.push_back({key, {bytes.begin(), bytes.end()}, path.string() + ":" + std::to_string(at)});
                if (index) {
                    if (file_slot == UINT32_MAX) { file_slot = uint32_t(index->files.size()); index->files.push_back({listing.back().first, file_size, packing}); }
                    index->entries.push_back({file_slot, uint64_t(at), uint32_t(size), key.hash, key.type});
                }
            }
            at += size - 4;
        }
    }
    if (index) index->fingerprint = asset_fingerprint(listing);
    return result;
}

ShaderAssets::ShaderAssets(std::filesystem::path root, TranslationOptions options, ShaderAssetsOptions settings)
    : root_(std::move(root)), options_(options), settings_(std::move(settings)) {}

ShaderAssetsStats ShaderAssets::stats() const { std::lock_guard lock(mutex_); return stats_; }

bool ShaderAssets::try_index_locked(const std::filesystem::path& path, const char* mode, uint64_t fingerprint) {
    if (path.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return false;
    try {
        std::vector<uint8_t> bytes = read_all(path);
        AssetIndex parsed; std::string reason;
        if (!decode_asset_index(bytes, parsed, reason)) { stats_.reason = std::string(mode) + ": " + reason; return false; }
        if (parsed.fingerprint != fingerprint) { stats_.reason = std::string(mode) + ": asset fingerprint differs"; return false; }
        std::map<Id, size_t> keys;
        for (size_t i = 0; i < parsed.entries.size(); ++i)
            keys.emplace(Id{parsed.entries[i].hash, uint8_t(parsed.entries[i].type)}, i);
        index_ = std::move(parsed); by_key_ = std::move(keys);
        stats_.mode = mode; stats_.entries = index_.entries.size();
        return true;
    } catch (const std::exception& e) { stats_.reason = std::string(mode) + ": " + e.what(); return false; }
}

void ShaderAssets::scan_locked(const std::string& why) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (!why.empty()) stats_.reason = why;
    index_ = {}; by_key_.clear(); unpacked_.clear(); scanned_.clear();
    AssetIndex recorded;
    auto sources = scan_shaders(root_, options_, settings_.use_index ? &recorded : nullptr);
    for (auto& s : sources) scanned_.emplace(Id{s.key.hash, uint8_t(s.key.type)}, std::move(s.microcode));
    stats_.mode = "scan"; stats_.entries = scanned_.size();
    stats_.scan_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    if (settings_.use_index && !settings_.local.empty()) {
        try {
            const auto bytes = encode_asset_index(recorded);
            auto path = settings_.local;
            if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
            auto temp = path; temp += L".tmp";
            {
                std::ofstream out(temp, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
                if (!out) throw std::runtime_error("cannot write local shader asset index");
            }
            if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("cannot replace local shader asset index");
            stats_.local_written = true;
        } catch (const std::exception& e) { std::fprintf(stderr, "LIVE shader_asset_index write_failed reason=%s\n", e.what()); }
    }
}

void ShaderAssets::open_locked() {
    if (opened_) return;
    opened_ = true;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (settings_.use_index) {
        const auto listing = list_assets(root_);
        if (!try_index_locked(settings_.shipped, "shipped", listing.fingerprint) &&
            !try_index_locked(settings_.local, "local", listing.fingerprint)) {
            stats_.open_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            scan_locked(stats_.reason.empty() ? "no index" : stats_.reason);
        } else stats_.open_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    } else scan_locked("index off");
    std::fprintf(stderr, "LIVE shader_asset_index mode=%s entries=%zu open_ms=%.3f scan_ms=%.3f local_written=%u reason=%s\n",
                 stats_.mode.c_str(), stats_.entries, stats_.open_ms, stats_.scan_ms, unsigned(stats_.local_written),
                 stats_.reason.empty() ? "-" : stats_.reason.c_str());
}

std::shared_ptr<const std::vector<uint8_t>> ShaderAssets::unpacked_locked(uint32_t file) {
    for (size_t i = 0; i < unpacked_.size(); ++i)
        if (unpacked_[i].first == file) {
            auto hit = unpacked_[i]; unpacked_.erase(unpacked_.begin() + i); unpacked_.push_back(hit); return hit.second;
        }
    const auto& f = index_.files[file];
    auto data = read_all(join(root_, f.path));
    need(data.size() == f.size, "indexed asset size changed");
    need(unpack(join(root_, f.path), data) == f.packing, "indexed asset packing changed");
    auto shared = std::make_shared<const std::vector<uint8_t>>(std::move(data));
    unpacked_.emplace_back(file, shared);
    if (unpacked_.size() > 4) unpacked_.erase(unpacked_.begin());
    return shared;
}

std::vector<std::pair<uint64_t, uint8_t>> ShaderAssets::ids() {
    std::lock_guard lock(mutex_);
    open_locked();
    std::vector<std::pair<uint64_t, uint8_t>> out;
    if (stats_.mode == "scan") for (const auto& entry : scanned_) out.push_back(entry.first);
    else for (const auto& entry : by_key_) out.push_back(entry.first);
    return out;
}
std::optional<std::vector<uint8_t>> ShaderAssets::find(const ShaderKey& key) {
    const Id id{key.hash, uint8_t(key.type)};
    AssetIndexEntry entry;
    AssetIndexFile file;
    {
        std::lock_guard lock(mutex_);
        open_locked();
        if (stats_.mode == "scan") {
            const auto it = scanned_.find(id);
            if (it == scanned_.end()) return std::nullopt;
            return it->second;
        }
        const auto it = by_key_.find(id);
        if (it == by_key_.end()) return std::nullopt;  // the index lists every container of these exact assets
        entry = index_.entries[it->second]; file = index_.files[entry.file];
    }
    std::optional<std::vector<uint8_t>> bytes;
    std::string failure;
    try {
        if (file.packing == AssetPacking::raw) {
            // Unpacked files are read directly at the recorded offset, outside the lock.
            std::ifstream in(join(root_, file.path), std::ios::binary);
            need(bool(in), "cannot open indexed asset");
            in.seekg(0, std::ios::end); need(uint64_t(in.tellg()) == file.size, "indexed asset size changed");
            need(entry.offset <= file.size && entry.size <= file.size - entry.offset, "indexed shader outside asset");
            in.seekg(std::streamoff(entry.offset));
            std::vector<uint8_t> data(entry.size);
            in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
            need(bool(in), "short indexed shader read");
            bytes = std::move(data);
        } else {
            std::lock_guard lock(mutex_);
            if (stats_.mode == "scan") {  // another thread fell back meanwhile
                const auto it = scanned_.find(id);
                if (it == scanned_.end()) return std::nullopt;
                return it->second;
            }
            const auto data = unpacked_locked(entry.file);
            need(entry.offset <= data->size() && entry.size <= data->size() - entry.offset, "indexed shader outside asset");
            bytes = std::vector<uint8_t>(data->begin() + ptrdiff_t(entry.offset), data->begin() + ptrdiff_t(entry.offset + entry.size));
        }
        need(XXH64(bytes->data(), bytes->size(), 0) == key.hash, "indexed shader hash differs");
        need(make_key(*bytes, options_).type == key.type, "indexed shader type differs");
    } catch (const std::exception& e) { failure = e.what(); }
    std::lock_guard lock(mutex_);
    if (failure.empty()) { ++stats_.reads; return bytes; }
    // The assets no longer match the index: rescan once and rewrite the local index.
    if (stats_.mode != "scan") {
        ++stats_.fallbacks;
        std::fprintf(stderr, "LIVE shader_asset_index fallback reason=%s file=%s\n", failure.c_str(), file.path.c_str());
        try { scan_locked("read: " + failure); }
        catch (const std::exception& e) { std::fprintf(stderr, "LIVE manifest_shader_scan_failed reason=%s\n", e.what()); stats_.mode = "scan"; }
    }
    const auto it = scanned_.find(id);
    if (it == scanned_.end()) return std::nullopt;
    return it->second;
}

ShaderAssetsOptions shader_assets_config(const std::filesystem::path& exe_directory) {
    ShaderAssetsOptions out;
    const auto mode = env("CORE_SHADER_ASSET_INDEX", "on");
    if (mode == "off" || mode == "0") out.use_index = false;
    else if (mode != "on" && mode != "1") throw std::runtime_error("CORE_SHADER_ASSET_INDEX requires on or off");
    const auto shipped = env("CORE_SHADER_ASSET_INDEX_SHIPPED", "\x01");
    out.shipped = shipped == "\x01" ? exe_directory / "pipeline-cache/shader-assets.index" : std::filesystem::path(shipped);
    out.local = std::filesystem::path(env("CORE_SHADER_ASSET_INDEX_LOCAL", "shader-cache/assets.index"));
    return out;
}
}  // namespace sfr::shaders
