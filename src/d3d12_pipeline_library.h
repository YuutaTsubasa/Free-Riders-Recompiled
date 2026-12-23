#pragma once
#ifdef _WIN32
#include "pipeline_library_file.h"
#include <atomic>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace sfr {
// The game build these files are only valid for (its version and the
// pipeline layout's).
std::string d3d12_build_identity();

// A D3D12 pipeline library (docs/pipeline-preparation.md, "D3D12 pipeline
// library"), after knuckleslee's windows-core/src/live/pso_library.cpp in
// PR #467: every graphics pipeline state is first looked up in an
// ID3D12PipelineLibrary loaded from disk, and only made by the driver when
// it is not there; what the driver made is stored, and the library is
// written back after the preparation and at exit.
//
// Loads run in parallel with no lock between them; only two loads of the
// same pipeline must not overlap (the library's own rule), so each name has
// a lock that spans its load, its creation and its store. Stores and the
// serialization take the library's lock exclusively.
class D3D12PipelineLibrary {
public:
    // Inactive (create() just asks the device) when the driver has no
    // library support or path is empty. A file for another adapter, driver
    // or build is discarded and a new library started.
    D3D12PipelineLibrary(ID3D12Device* device, IDXGIAdapter1* adapter, std::filesystem::path path);
    ~D3D12PipelineLibrary();
    D3D12PipelineLibrary(const D3D12PipelineLibrary&) = delete;
    D3D12PipelineLibrary& operator=(const D3D12PipelineLibrary&) = delete;

    HRESULT create(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** pipeline);
    // Writes the library when something was stored since the last write.
    void save();
    bool active() const noexcept { return library_ != nullptr; }
    // hits=, misses=, load_ms=, ... for the preparation's log line.
    std::string report() const;

    // The entry's name: the description without its process-local pointers,
    // the bytes of every shader and the input layout.
    static uint64_t description_hash(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);
    static PipelineLibraryIdentity identity_of(IDXGIAdapter1* adapter);

private:
    Microsoft::WRL::ComPtr<ID3D12Device1> device_;
    Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> library_;
    std::filesystem::path path_;
    PipelineLibraryIdentity identity_;
    // The file's bytes: the library reads its pipelines from them while it lives.
    std::vector<uint8_t> backing_;
    mutable std::shared_mutex library_mutex_;
    std::mutex names_mutex_;
    std::unordered_map<uint64_t, std::mutex> names_;
    bool dirty_ = false;
    std::atomic<uint64_t> hits_{0}, misses_{0}, stores_{0}, store_failures_{0}, load_ns_{0}, create_ns_{0};
    std::atomic<uint32_t> loading_{0}, most_loading_{0};
    double open_ms_ = 0;
    size_t loaded_bytes_ = 0;
    std::string opened_;
};
}
#endif
