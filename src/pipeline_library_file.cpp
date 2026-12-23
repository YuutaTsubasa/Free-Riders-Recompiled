#include "pipeline_library_file.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace sfr {
namespace {
constexpr char magic[8] = {'S', 'F', 'R', 'D', '3', 'P', 'S', 'L'};
constexpr uint32_t wire_version = 1;

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (8 * i)));
}
void put64(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t(value >> (8 * i)));
}
std::vector<uint8_t> identity_bytes(const PipelineLibraryIdentity& identity) {
    std::vector<uint8_t> out;
    for (const uint32_t value : {identity.vendor, identity.device, identity.subsystem, identity.revision})
        put32(out, value);
    put64(out, identity.driver);
    put32(out, uint32_t(identity.build.size()));
    out.insert(out.end(), identity.build.begin(), identity.build.end());
    return out;
}
uint64_t get(std::span<const uint8_t> bytes, size_t at, size_t count) {
    uint64_t value = 0;
    for (size_t i = 0; i < count; ++i) value |= uint64_t(bytes[at + i]) << (8 * i);
    return value;
}
uint64_t mix(uint64_t value) {
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    value *= 0xc4ceb9fe1a85ec53ull;
    return value ^ (value >> 33);
}
}

uint64_t pipeline_library_hash(std::span<const uint8_t> bytes, uint64_t seed) {
    // Eight bytes at a time (the file may be tens of MB), then the tail.
    uint64_t hash = mix(seed ^ 0x9e3779b97f4a7c15ull ^ bytes.size());
    size_t at = 0;
    for (; at + 8 <= bytes.size(); at += 8) {
        uint64_t word;
        std::memcpy(&word, bytes.data() + at, 8);
        hash = (hash ^ mix(word)) * 0x100000001b3ull;
        hash = (hash << 29) | (hash >> 35);
    }
    uint64_t tail = 0;
    for (size_t i = 0; at + i < bytes.size(); ++i) tail |= uint64_t(bytes[at + i]) << (8 * i);
    return mix(hash ^ mix(tail + 1));
}

std::vector<uint8_t> encode_pipeline_library(const PipelineLibraryIdentity& identity, std::span<const uint8_t> payload) {
    std::vector<uint8_t> out(magic, magic + sizeof magic);
    put32(out, wire_version);
    const auto id = identity_bytes(identity);
    put32(out, uint32_t(id.size()));
    out.insert(out.end(), id.begin(), id.end());
    put64(out, payload.size());
    put64(out, pipeline_library_hash(payload));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool decode_pipeline_library(std::span<const uint8_t> file, const PipelineLibraryIdentity& identity,
                             std::span<const uint8_t>& payload, std::string& reason) {
    payload = {};
    const auto fail = [&](const char* why) {
        reason = why;
        return false;
    };
    if (file.size() < sizeof magic + 8 || std::memcmp(file.data(), magic, sizeof magic) != 0) return fail("magic");
    size_t at = sizeof magic;
    if (get(file, at, 4) != wire_version) return fail("version");
    at += 4;
    const size_t id_size = size_t(get(file, at, 4));
    at += 4;
    const auto expected = identity_bytes(identity);
    if (id_size != expected.size() || file.size() - at < id_size + 16 ||
        !std::equal(expected.begin(), expected.end(), file.begin() + at))
        return fail("identity");
    at += id_size;
    const uint64_t size = get(file, at, 8), hash = get(file, at + 8, 8);
    at += 16;
    if (size != file.size() - at || size > pipeline_library_max_bytes) return fail("size");
    const auto candidate = file.subspan(at);
    if (pipeline_library_hash(candidate) != hash) return fail("checksum");
    payload = candidate;
    reason.clear();
    return true;
}

std::vector<uint8_t> encode_linked_shaders(const PipelineLibraryIdentity& identity, const LinkedShaders& shaders) {
    std::vector<std::pair<uint64_t, const std::vector<uint8_t>*>> sorted;
    for (const auto& [key, code] : shaders) sorted.emplace_back(key, &code);
    std::sort(sorted.begin(), sorted.end());  // the same shaders always make the same file
    std::vector<uint8_t> payload;
    put32(payload, uint32_t(sorted.size()));
    for (const auto& [key, code] : sorted) {
        put64(payload, key);
        put32(payload, uint32_t(code->size()));
        payload.insert(payload.end(), code->begin(), code->end());
    }
    return encode_pipeline_library(identity, payload);
}

bool decode_linked_shaders(std::span<const uint8_t> file, const PipelineLibraryIdentity& identity,
                           LinkedShaders& shaders, std::string& reason) {
    shaders.clear();
    std::span<const uint8_t> payload;
    if (!decode_pipeline_library(file, identity, payload, reason)) return false;
    if (payload.size() < 4) {
        reason = "entries";
        return false;
    }
    const size_t count = size_t(get(payload, 0, 4));
    size_t at = 4;
    LinkedShaders read;
    for (size_t i = 0; i < count; ++i) {
        if (payload.size() - at < 12) {
            reason = "entries";
            return false;
        }
        const uint64_t key = get(payload, at, 8);
        const size_t size = size_t(get(payload, at + 8, 4));
        at += 12;
        if (payload.size() - at < size) {
            reason = "entries";
            return false;
        }
        read[key].assign(payload.begin() + at, payload.begin() + at + size);
        at += size;
    }
    if (at != payload.size()) {
        reason = "entries";
        return false;
    }
    shaders = std::move(read);
    return true;
}

std::vector<uint8_t> read_pipeline_library_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto size = in.tellg();
    if (size <= 0 || uint64_t(size) > pipeline_library_max_bytes + 4096) return {};
    std::vector<uint8_t> data(static_cast<size_t>(size));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) return {};
    return data;
}

bool write_pipeline_library_file(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::error_code error;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    auto temporary = path;
    temporary += ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.close();
        if (!out) return false;
    }
#ifdef _WIN32
    return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    std::filesystem::rename(temporary, path, error);
    return !error;
#endif
}
}
