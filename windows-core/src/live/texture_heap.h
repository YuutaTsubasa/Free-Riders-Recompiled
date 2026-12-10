// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace core::live {
struct TextureHeapRange {uint64_t offset{},size{};};
class TextureHeapRanges {
    uint64_t capacity_{};
    std::vector<TextureHeapRange> free_;
public:
    explicit TextureHeapRanges(uint64_t size):capacity_(size),free_{{0,size}}{}
    std::optional<TextureHeapRange> allocate(uint64_t size,uint64_t alignment);
    void release(TextureHeapRange,uint64_t last_fence,uint64_t completed);
    uint64_t available() const;
};
struct TexturePlacement {
    uint32_t chunk=UINT32_MAX;
    TextureHeapRange range;
    explicit operator bool() const {return chunk!=UINT32_MAX;}
};
class TextureHeaps {
    using Heap=Microsoft::WRL::ComPtr<ID3D12Heap>;
    struct Chunk {Heap heap;TextureHeapRanges ranges;};
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    std::vector<Chunk> chunks_;
    std::mutex mutex_;
    std::condition_variable work_;
    Heap ready_;
    uint64_t requested_{};
    bool stopping_=false,creating_=false;
    std::atomic<uint64_t> bytes_{},count_{};
    std::thread worker_;
    Heap grow(uint64_t);
    void request(uint64_t);
public:
    static constexpr uint64_t chunk_bytes=64ull<<20;
    explicit TextureHeaps(ID3D12Device*);
    ~TextureHeaps();
    bool create(const D3D12_RESOURCE_DESC&,Microsoft::WRL::ComPtr<ID3D12Resource>&,TexturePlacement&);
    // Caller releases the resource and range only after its retirement fence completes.
    void release(TexturePlacement,uint64_t last_fence,uint64_t completed);
    uint64_t bytes() const {return bytes_.load();}
    uint64_t chunks() const {return count_.load();}
};
}
