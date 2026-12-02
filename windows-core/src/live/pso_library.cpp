// SPDX-License-Identifier: GPL-3.0-or-later
#include "pso_library.h"
#include "../diagnostics.h"
#include "boot1.h"
#include "../boot2_state.h"
#include "../shaders/shadow_gate.h"
#include "../shaders/ps_diagnostic.h"
#include <xxhash.h>
#include <dxgi.h>
#include <cstdio>

namespace core::live {
using Microsoft::WRL::ComPtr;
namespace {
constexpr size_t blob_cap=256u<<20;
void identity_bytes(PsoBytes& b,const LibraryIdentity& i) {
    using namespace pso_wire;word(b,sfr::shaders::translator_version);
    for(auto v:{i.dxc,i.root,i.copy_root,i.rect_gs,i.copy_vs,i.copy_ps,i.copy_depth_ps})wide(b,v);
    word(b,i.dynamic_bias);const auto& a=i.adapter;
    for(auto v:{a.luid_low,a.luid_high,a.vendor,a.device,a.subsystem,a.revision})word(b,v);wide(b,a.umd_version);
}
void check(HRESULT r) {if(FAILED(r))throw std::runtime_error("PSO library HRESULT "+std::to_string(uint32_t(r)));}
}
PsoLibrary::PsoLibrary(ComPtr<ID3D12PipelineLibrary> library):library_(std::move(library)),parallel_(boot1_config()&boot1_parallel_load) {}
PsoBytes encode_library(const LibraryIdentity& i,uint32_t generation,std::span<const uint8_t> payload) {
    using namespace pso_wire;require(payload.size()<=blob_cap,"PSO library blob exceeds 256 MiB");
    PsoBytes b{'S','F','R','L','4','P','S','L'};word(b,1);identity_bytes(b,i);word(b,generation);
    wide(b,payload.size());wide(b,XXH3_64bits(payload.data(),payload.size()));b.insert(b.end(),payload.begin(),payload.end());return b;
}
bool decode_library(std::span<const uint8_t> b,const LibraryIdentity& i,uint32_t generation,
    std::span<const uint8_t>& payload,bool& delta,std::string& reason) noexcept {
    payload={};delta=false;
    try {
        pso_wire::Reader r{b};require(!std::memcmp(r.take(8).data(),"SFRL4PSL",8),"magic");require(r.word()==1,"wire-version");
        PsoBytes expected;identity_bytes(expected,i);const auto identity=r.take(expected.size());
        require(std::equal(identity.begin(),identity.end(),expected.begin()),"identity/version/driver/shaders");
        const auto saved_generation=r.word();const auto size=r.wide(),hash=r.wide();require(size<=blob_cap,"blob-cap");
        require(size==b.size()-r.at,"payload-size");auto candidate=r.take(size_t(size));
        require(hash==XXH3_64bits(candidate.data(),candidate.size()),"checksum");payload=candidate;delta=generation>saved_generation;reason.clear();return true;
    }catch(const std::exception& e){reason=e.what();return false;}catch(...){reason="decode";return false;}
}
void PsoLibrary::open(ID3D12Device* device,std::filesystem::path path,const LibraryIdentity& identity,uint32_t generation) {
    const auto start=std::chrono::steady_clock::now();
    struct Measure {std::atomic<double>& ms;std::chrono::steady_clock::time_point start;~Measure(){ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}} measure{open_ms,start};
    std::unique_lock lock(mutex_);
    path_=sfr::shaders::ps_diagnostic_cache_path(sfr::shaders::shadow_gate_cache_path(std::move(path)));identity_=identity;generation_=generation;
    if(path_.empty())return;
    ComPtr<ID3D12Device1> newer;D3D12_FEATURE_DATA_SHADER_CACHE cache{};
    if(FAILED(device->QueryInterface(IID_PPV_ARGS(&newer))) || FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE,&cache,sizeof(cache))) ||
        !(cache.SupportFlags&D3D12_SHADER_CACHE_SUPPORT_LIBRARY)) {core::diagnostic_log("LIVE psolib unsupported\n");return;}
    supported=true;std::span<const uint8_t> payload;
    device_=newer;
    try {
        if(std::filesystem::exists(path_)) {
            backing_=read_pso_file(path_,blob_cap+4096);std::string reason;bool header_delta=false;
            if(!decode_library(backing_,identity_,generation_,payload,header_delta,reason))throw std::runtime_error(reason);delta=header_delta;
        } else rebuild=true;
    }catch(const std::exception& e){core::diagnostic_log("LIVE psolib discarded reason=%s\n",e.what());backing_.clear();payload={};rebuild=true;}
    auto result=newer->CreatePipelineLibrary(payload.empty()?nullptr:payload.data(),payload.size(),IID_PPV_ARGS(&library_));
    if(FAILED(result) && !payload.empty()) {
        core::diagnostic_log("LIVE psolib discarded reason=HRESULT-%08x\n",unsigned(result));backing_.clear();rebuild=true;delta=false;
        result=newer->CreatePipelineLibrary(nullptr,0,IID_PPV_ARGS(&library_));
    }
    if(FAILED(result)){core::diagnostic_log("LIVE psolib unsupported HRESULT=%08x\n",unsigned(result));supported=false;return;}
    dirty_=rebuild || delta;
}
uint64_t pso_desc_hash(D3D12_GRAPHICS_PIPELINE_STATE_DESC d) {
    // Hash bytecode separately before removing every process-local pointer.
    const auto hash=[](D3D12_SHADER_BYTECODE b){return XXH3_64bits(b.pShaderBytecode,b.BytecodeLength);};
    const uint64_t shaders[]={hash(d.VS),hash(d.PS),hash(d.GS),hash(d.DS),hash(d.HS)};
    d.pRootSignature=nullptr;d.VS.pShaderBytecode=d.PS.pShaderBytecode=d.GS.pShaderBytecode=d.DS.pShaderBytecode=d.HS.pShaderBytecode=nullptr;
    d.StreamOutput.pSODeclaration=nullptr;d.StreamOutput.pBufferStrides=nullptr;d.InputLayout.pInputElementDescs=nullptr;d.CachedPSO.pCachedBlob=nullptr;
    return XXH3_64bits_withSeed(&d,sizeof(d),XXH3_64bits(shaders,sizeof(shaders)));
}
ComPtr<ID3D12PipelineState> PsoLibrary::create(ID3D12Device* device,const std::string& name,
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d,bool log,uint32_t delay) {
    const auto start=std::chrono::steady_clock::now();const std::wstring wide_name(name.begin(),name.end());ComPtr<ID3D12PipelineState> pso;bool hit=false;
    std::unique_lock<std::mutex> name_lock;
    {std::lock_guard lock(names_mutex_);name_lock=std::unique_lock(names_[name],std::defer_lock);}
    name_lock.lock();
    {
        // CreatePipelineLibrary's thread-safety contract requires synchronization of same-PSO loads.
        // The name lock spans load/compile/store; stores and Serialize take the library's exclusive lock.
        std::shared_lock shared(mutex_,std::defer_lock);std::unique_lock exclusive(mutex_,std::defer_lock);
        if(parallel_)shared.lock();else exclusive.lock();
        HRESULT r=E_INVALIDARG;
        if(library_) {
            const auto active=++active_loads_;auto peak=parallelism.load();
            while(peak<active && !parallelism.compare_exchange_weak(peak,active)){}
            const auto load_start=std::chrono::steady_clock::now();
            r=library_->LoadGraphicsPipeline(wide_name.c_str(),&d,IID_PPV_ARGS(&pso));
            load_ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-load_start).count();--active_loads_;
        }
        if(SUCCEEDED(r)){++hits;hit=true;}
        else if(r!=E_INVALIDARG)core::diagnostic_log("LIVE psolib load_failed HRESULT=%08x name=%s\n",unsigned(r),name.c_str());
    }
    double ms=0;
    if(!hit) {
        ++misses;boot2::progress().compiling=true;const auto compile_start=std::chrono::steady_clock::now();if(delay)Sleep(delay);
        const auto result=device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pso));
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-compile_start).count();compile_ns+=ns;ms=double(ns)/1e6;
        check(result);
        {std::lock_guard lock(mutex_);if(library_){const auto r=library_->StorePipeline(wide_name.c_str(),pso.Get());
            if(SUCCEEDED(r))dirty_=true;else core::diagnostic_log("LIVE psolib store_failed HRESULT=%08x name=%s\n",unsigned(r),name.c_str());}
        }
    }
    if(log)core::diagnostic_log("LIVE pso name=%s hash=%016llx source=%s ms=%.6f compile_ms=%.6f\n",name.c_str(),pso_desc_hash(d),hit?"library":"compile",
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),ms);
    return pso;
}
void PsoLibrary::flush() {
    try {
        std::lock_guard lock(mutex_);if(!library_ || !dirty_)return;
        auto size=library_->GetSerializedSize();
        if(size>blob_cap) {
            core::diagnostic_log("LIVE psolib discarded reason=blob-cap\n");library_.Reset();backing_.clear();rebuild=true;delta=false;
            check(device_->CreatePipelineLibrary(nullptr,0,IID_PPV_ARGS(&library_)));size=library_->GetSerializedSize();require(size<=blob_cap,"empty-library-blob-cap");
        }
        PsoBytes payload(size);
        check(library_->Serialize(payload.data(),payload.size()));write_pso_file(path_,encode_library(identity_,generation_,payload));dirty_=false;
    }catch(const std::exception& e){core::diagnostic_log("LIVE psolib serialize_failed reason=%s\n",e.what());}
}
}
