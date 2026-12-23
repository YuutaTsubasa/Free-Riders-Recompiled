#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace sfr {
// The file of a D3D12 pipeline library (d3d12_pipeline_library.h): a header
// naming what the serialized library is only valid for, then the bytes
// ID3D12PipelineLibrary::Serialize wrote. A file made for another adapter,
// driver or build of the game is discarded, not handed to the driver.
constexpr size_t pipeline_library_max_bytes = size_t(256) << 20;

struct PipelineLibraryIdentity {
    uint32_t vendor = 0, device = 0, subsystem = 0, revision = 0;
    // The user-mode driver's version (IDXGIAdapter::CheckInterfaceSupport).
    uint64_t driver = 0;
    // The game's version and the layout of what it hands the driver.
    std::string build;
};

std::vector<uint8_t> encode_pipeline_library(const PipelineLibraryIdentity& identity, std::span<const uint8_t> payload);
// On success payload is the library's bytes inside file. On failure reason
// says why (magic, version, identity, size, checksum).
bool decode_pipeline_library(std::span<const uint8_t> file, const PipelineLibraryIdentity& identity,
                             std::span<const uint8_t>& payload, std::string& reason);
// Empty when the file is missing or larger than the cap.
std::vector<uint8_t> read_pipeline_library_file(const std::filesystem::path& path);
// Through a temporary file, so an interrupted write leaves the last good one.
bool write_pipeline_library_file(const std::filesystem::path& path, std::span<const uint8_t> bytes);
// D3D12's specialized pixel shaders as DXC linked them (native_renderer.cpp,
// NativeRenderer::specialized): key -> DXIL, in a file of the same kind,
// so the link step need not run again at the next start.
using LinkedShaders = std::unordered_map<uint64_t, std::vector<uint8_t>>;
std::vector<uint8_t> encode_linked_shaders(const PipelineLibraryIdentity& identity, const LinkedShaders& shaders);
bool decode_linked_shaders(std::span<const uint8_t> file, const PipelineLibraryIdentity& identity,
                           LinkedShaders& shaders, std::string& reason);
// A fast 64-bit hash (names of library entries, the file's checksum).
uint64_t pipeline_library_hash(std::span<const uint8_t> bytes, uint64_t seed = 0);
}
