// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "pso_manifest.h"
#include "raw_draw.h"
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <map>

namespace core::live {
struct LibraryIdentity {
    uint64_t dxc{},root{},copy_root{},rect_gs{},copy_vs{},copy_ps{},copy_depth_ps{};
    uint32_t dynamic_bias{};
    AdapterIdentity adapter;
    bool operator==(const LibraryIdentity&) const = default;
};
PsoBytes encode_library(const LibraryIdentity&,uint32_t generation,std::span<const uint8_t> payload);
bool decode_library(std::span<const uint8_t>,const LibraryIdentity&,uint32_t generation,
    std::span<const uint8_t>& payload,bool& delta,std::string& reason) noexcept;
class PsoLibrary {
    PsoBytes backing_; // D3D12 retains the input blob for the lifetime of the library.
    Microsoft::WRL::ComPtr<ID3D12Device1> device_;
    Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> library_;
    LibraryIdentity identity_;
    std::filesystem::path path_;
    std::shared_mutex mutex_;
    std::mutex names_mutex_;
    std::map<std::string,std::mutex> names_;
    bool parallel_;
    std::atomic<uint64_t> active_loads_{};
    uint32_t generation_{};
    bool dirty_{};
public:
    std::atomic<uint64_t> hits{},misses{},compile_ns{},load_ns{},parallelism{};
    std::atomic<double> open_ms{};
    std::atomic<bool> supported{},rebuild{},delta{};
    explicit PsoLibrary(Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> library={});
    void open(ID3D12Device*,std::filesystem::path,const LibraryIdentity&,uint32_t generation);
    Microsoft::WRL::ComPtr<ID3D12PipelineState> create(ID3D12Device*,const std::string& name,
        const D3D12_GRAPHICS_PIPELINE_STATE_DESC&,bool log,uint32_t test_delay_ms);
    void flush();
};
uint64_t pso_desc_hash(D3D12_GRAPHICS_PIPELINE_STATE_DESC);
}
