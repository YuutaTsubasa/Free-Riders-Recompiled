// SPDX-License-Identifier: GPL-3.0-or-later
#include "texture_heap.h"
#include "../diagnostics.h"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <stdexcept>

namespace core::live {
std::optional<TextureHeapRange> TextureHeapRanges::allocate(uint64_t size,uint64_t alignment) {
    if(!size || !std::has_single_bit(alignment))throw std::runtime_error("invalid texture heap allocation");
    for(size_t i=0;i<free_.size();++i) {
        const auto range=free_[i];
        if(range.offset>UINT64_MAX-(alignment-1))continue;
        const auto at=(range.offset+alignment-1)&~(alignment-1),padding=at-range.offset;
        if(padding>range.size || size>range.size-padding)continue;
        free_.erase(free_.begin()+i);
        if(padding)free_.insert(free_.begin()+i++,{range.offset,padding});
        if(const auto tail=range.size-padding-size)free_.insert(free_.begin()+i,{at+size,tail});
        return TextureHeapRange{at,size};
    }
    return {};
}
void TextureHeapRanges::release(TextureHeapRange range,uint64_t last_fence,uint64_t completed) {
    if(last_fence>completed)throw std::runtime_error("texture heap range still in flight");
    if(!range.size || range.offset>capacity_ || range.size>capacity_-range.offset)throw std::runtime_error("invalid texture heap release");
    auto at=std::lower_bound(free_.begin(),free_.end(),range.offset,[](auto r,uint64_t offset){return r.offset<offset;});
    if((at!=free_.end() && range.offset+range.size>at->offset) ||
        (at!=free_.begin() && (at-1)->offset+(at-1)->size>range.offset))throw std::runtime_error("overlapping texture heap release");
    at=free_.insert(at,range);
    if(at!=free_.begin() && (at-1)->offset+(at-1)->size==at->offset){(at-1)->size+=at->size;at=free_.erase(at)-1;}
    if(at+1!=free_.end() && at->offset+at->size==(at+1)->offset){at->size+=(at+1)->size;free_.erase(at+1);}
}
uint64_t TextureHeapRanges::available() const {uint64_t bytes=0;for(auto range:free_)bytes+=range.size;return bytes;}
TextureHeaps::Heap TextureHeaps::grow(uint64_t size) {
    D3D12_HEAP_DESC desc{};desc.SizeInBytes=size;desc.Properties.Type=D3D12_HEAP_TYPE_DEFAULT;
    desc.Alignment=D3D12_DEFAULT_MSAA_RESOURCE_PLACEMENT_ALIGNMENT;
    // This segregation is valid on both resource heap tiers.
    desc.Flags=D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
    Heap heap;const auto result=device_->CreateHeap(&desc,IID_PPV_ARGS(&heap));
    if(FAILED(result)){core::diagnostic_log("LIVE l4d heap_fallback bytes=%llu hr=%08X\n",size,unsigned(result));return {};}
    bytes_+=size;++count_;return heap;
}
TextureHeaps::TextureHeaps(ID3D12Device* device):device_(device) {
    for(unsigned i=0;i<2;++i)if(auto heap=grow(chunk_bytes))chunks_.push_back({std::move(heap),TextureHeapRanges(chunk_bytes)});
    worker_=std::thread([this] {
        SetThreadDescription(GetCurrentThread(),L"Core texture heap growth");
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_NORMAL);
        for(;;) {
            uint64_t size;
            {std::unique_lock lock(mutex_);work_.wait(lock,[&]{return stopping_ || requested_;});
                if(stopping_)return;size=requested_;requested_=0;creating_=true;}
            auto heap=grow(size);
            {std::lock_guard lock(mutex_);ready_=std::move(heap);creating_=false;}
        }
    });
}
TextureHeaps::~TextureHeaps() {
    {std::lock_guard lock(mutex_);stopping_=true;}work_.notify_one();if(worker_.joinable())worker_.join();
}
void TextureHeaps::request(uint64_t size) {
    if(size>UINT64_MAX-(chunk_bytes-1))return;
    std::lock_guard lock(mutex_);
    if(!creating_ && !ready_){requested_=std::max(requested_,(size+chunk_bytes-1)&~(chunk_bytes-1));work_.notify_one();}
}
bool TextureHeaps::create(const D3D12_RESOURCE_DESC& desc,Microsoft::WRL::ComPtr<ID3D12Resource>& resource,TexturePlacement& placement) {
    if(desc.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER || (desc.Flags&(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)))
        throw std::runtime_error("non-guest resource in texture heap");
    {std::lock_guard lock(mutex_);if(ready_){const auto size=ready_->GetDesc().SizeInBytes;chunks_.push_back({std::move(ready_),TextureHeapRanges(size)});}}
    const auto info=device_->GetResourceAllocationInfo(0,1,&desc);
    if(info.SizeInBytes==UINT64_MAX || !std::has_single_bit(info.Alignment))return false;
    for(uint32_t i=0;i<chunks_.size();++i)if(auto range=chunks_[i].ranges.allocate(info.SizeInBytes,info.Alignment)) {
        const auto result=device_->CreatePlacedResource(chunks_[i].heap.Get(),range->offset,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&resource));
        if(FAILED(result)){chunks_[i].ranges.release(*range,0,0);return false;}
        placement={i,*range};
        uint64_t available=0;for(const auto& chunk:chunks_)available+=chunk.ranges.available();
        if(available<chunk_bytes)request(chunk_bytes);
        return true;
    }
    // Never wait for the growth worker: a miss uses the committed rollback path.
    request(std::max(chunk_bytes,info.SizeInBytes));return false;
}
void TextureHeaps::release(TexturePlacement placement,uint64_t last_fence,uint64_t completed) {
    if(!placement || placement.chunk>=chunks_.size())throw std::runtime_error("invalid texture placement");
    chunks_[placement.chunk].ranges.release(placement.range,last_fence,completed);
}
}
