#ifdef _WIN32
#include "d3d12_pipeline_library.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>

#ifndef SFR_VERSION
#define SFR_VERSION "dev"
#endif

namespace sfr {
namespace {
using Clock = std::chrono::steady_clock;
uint64_t since_ns(Clock::time_point start) {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}
std::span<const uint8_t> bytes_of(const D3D12_SHADER_BYTECODE& code) {
    return {static_cast<const uint8_t*>(code.pShaderBytecode), code.pShaderBytecode ? size_t(code.BytecodeLength) : 0};
}
// Bump when what the renderer hands the driver changes in a way the
// description hash does not see: the root signature (pipeline layout).
constexpr const char* layout_version = "d3d12-layout-1";
}

std::string d3d12_build_identity() { return std::string(SFR_VERSION) + " " + layout_version; }

PipelineLibraryIdentity D3D12PipelineLibrary::identity_of(IDXGIAdapter1* adapter) {
    PipelineLibraryIdentity identity;
    identity.build = d3d12_build_identity();
    if (!adapter) return identity;
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(adapter->GetDesc1(&desc))) {
        identity.vendor = desc.VendorId;
        identity.device = desc.DeviceId;
        identity.subsystem = desc.SubSysId;
        identity.revision = desc.Revision;
    }
    // The adapter's LUID is left out: it changes at every boot.
    LARGE_INTEGER umd{};
    if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) identity.driver = uint64_t(umd.QuadPart);
    return identity;
}

uint64_t D3D12PipelineLibrary::description_hash(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& source) {
    uint64_t hash = 0x5346524433505331ull;
    const auto add = [&](std::span<const uint8_t> bytes) { hash = pipeline_library_hash(bytes, hash); };
    for (const auto* code : {&source.VS, &source.PS, &source.DS, &source.HS, &source.GS}) add(bytes_of(*code));
    for (UINT i = 0; i < source.InputLayout.NumElements; ++i) {
        const auto& element = source.InputLayout.pInputElementDescs[i];
        if (element.SemanticName)
            add({reinterpret_cast<const uint8_t*>(element.SemanticName), std::strlen(element.SemanticName)});
        const uint32_t fields[] = {element.SemanticIndex, uint32_t(element.Format), element.InputSlot,
                                   element.AlignedByteOffset, uint32_t(element.InputSlotClass),
                                   element.InstanceDataStepRate};
        add({reinterpret_cast<const uint8_t*>(fields), sizeof fields});
    }
    // The rest of the description, with every pointer cleared.
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
    std::memcpy(&desc, &source, sizeof desc);
    desc.pRootSignature = nullptr;
    desc.VS.pShaderBytecode = desc.PS.pShaderBytecode = desc.DS.pShaderBytecode = desc.HS.pShaderBytecode =
        desc.GS.pShaderBytecode = nullptr;
    desc.StreamOutput.pSODeclaration = nullptr;
    desc.StreamOutput.pBufferStrides = nullptr;
    desc.InputLayout.pInputElementDescs = nullptr;
    desc.CachedPSO.pCachedBlob = nullptr;
    add({reinterpret_cast<const uint8_t*>(&desc), sizeof desc});
    return hash;
}

D3D12PipelineLibrary::D3D12PipelineLibrary(ID3D12Device* device, IDXGIAdapter1* adapter, std::filesystem::path path)
    : path_(std::move(path)), identity_(identity_of(adapter)) {
    const auto start = Clock::now();
    std::ostringstream line;
    line << "D3D12_PIPELINE_LIBRARY";
    D3D12_FEATURE_DATA_SHADER_CACHE cache{};
    if (path_.empty() || !device || FAILED(device->QueryInterface(IID_PPV_ARGS(&device_))) ||
        FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE, &cache, sizeof cache)) ||
        !(cache.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY)) {
        device_.Reset();
        opened_ = "unsupported";
        std::cerr << line.str() + " enabled=0 reason=unsupported\n";
        return;
    }
    std::span<const uint8_t> payload;
    std::string reason = "missing";
    backing_ = read_pipeline_library_file(path_);
    if (!backing_.empty() && !decode_pipeline_library(backing_, identity_, payload, reason)) {
        backing_.clear();
        payload = {};
    }
    HRESULT result = device_->CreatePipelineLibrary(payload.empty() ? nullptr : payload.data(), payload.size(),
                                                    IID_PPV_ARGS(&library_));
    if (FAILED(result) && !payload.empty()) {
        // D3D12_ERROR_DRIVER_VERSION_MISMATCH, ADAPTER_NOT_FOUND or a damaged blob: start again.
        char text[32];
        std::snprintf(text, sizeof text, "create-%08lx", static_cast<unsigned long>(result));
        reason = text;
        backing_.clear();
        payload = {};
        result = device_->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&library_));
    }
    if (FAILED(result)) {
        library_.Reset();
        device_.Reset();
        opened_ = "failed";
        std::cerr << line.str() + " enabled=0 reason=create_failed\n";
        return;
    }
    loaded_bytes_ = payload.size();
    opened_ = payload.empty() ? "new" : "loaded";
    if (payload.empty()) backing_.clear();
    dirty_ = false;
    open_ms_ = double(since_ns(start)) / 1e6;
    line << " enabled=1 state=" << opened_ << " loaded_bytes=" << loaded_bytes_;
    if (payload.empty()) line << " reason=" << reason;
    line << " open_ms=" << open_ms_ << " path=" << path_.generic_string() << '\n';
    std::cerr << line.str();
}

D3D12PipelineLibrary::~D3D12PipelineLibrary() { save(); }

HRESULT D3D12PipelineLibrary::create(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, ID3D12PipelineState** pipeline) {
    *pipeline = nullptr;
    if (!library_) {
        const auto start = Clock::now();
        const HRESULT result = device_ ? device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(pipeline)) : E_FAIL;
        create_ns_ += since_ns(start);
        return result;
    }
    const uint64_t key = description_hash(desc);
    wchar_t name[20];
    std::swprintf(name, 20, L"sfr-%016llx", static_cast<unsigned long long>(key));
    std::mutex* name_lock;
    {
        std::lock_guard lock(names_mutex_);
        name_lock = &names_[key];
    }
    std::lock_guard same_name(*name_lock);
    HRESULT result;
    {
        std::shared_lock shared(library_mutex_);
        const uint32_t now = ++loading_;
        for (uint32_t most = most_loading_.load(); most < now && !most_loading_.compare_exchange_weak(most, now);) {}
        const auto start = Clock::now();
        result = library_->LoadGraphicsPipeline(name, &desc, IID_PPV_ARGS(pipeline));
        load_ns_ += since_ns(start);
        --loading_;
    }
    if (SUCCEEDED(result)) {
        ++hits_;
        return result;
    }
    // E_INVALIDARG: not in the library, or stored for another description.
    ++misses_;
    const auto start = Clock::now();
    result = device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(pipeline));
    create_ns_ += since_ns(start);
    if (FAILED(result)) return result;
    std::unique_lock exclusive(library_mutex_);
    if (SUCCEEDED(library_->StorePipeline(name, *pipeline))) {
        ++stores_;
        dirty_ = true;
    } else {
        ++store_failures_;
    }
    return result;
}

void D3D12PipelineLibrary::save() {
    std::unique_lock exclusive(library_mutex_);
    if (!library_ || !dirty_) return;
    const auto start = Clock::now();
    const size_t size = library_->GetSerializedSize();
    bool saved = false;
    if (size <= pipeline_library_max_bytes) {
        std::vector<uint8_t> payload(size);
        if (SUCCEEDED(library_->Serialize(payload.data(), payload.size())))
            saved = write_pipeline_library_file(path_, encode_pipeline_library(identity_, payload));
    }
    if (saved) dirty_ = false;
    std::ostringstream line;
    line << "D3D12_PIPELINE_LIBRARY saved=" << saved << " bytes=" << size << " stored=" << stores_.load()
         << " save_ms=" << double(since_ns(start)) / 1e6 << '\n';
    std::cerr << line.str();
}

std::string D3D12PipelineLibrary::report() const {
    std::ostringstream text;
    text << "library=" << opened_ << " library_hits=" << hits_.load() << " library_misses=" << misses_.load()
         << " library_store_failures=" << store_failures_.load()
         << " library_load_ms=" << double(load_ns_.load()) / 1e6 << " driver_create_ms=" << double(create_ns_.load()) / 1e6
         << " library_parallel=" << most_loading_.load() << " library_open_ms=" << open_ms_;
    return text.str();
}
}
#endif
