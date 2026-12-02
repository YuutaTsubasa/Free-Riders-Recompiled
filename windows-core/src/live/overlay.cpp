// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay.h"
#include "device.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace core::live {
using Microsoft::WRL::ComPtr;
namespace {
std::mutex registry_mutex;
std::shared_ptr<OverlaySource> registered;
std::vector<std::shared_ptr<OverlaySource>> extra_sources;
class CompositeSource final : public OverlaySource {
    std::vector<std::shared_ptr<OverlaySource>> sources_;
public:
    explicit CompositeSource(std::vector<std::shared_ptr<OverlaySource>> sources) : sources_(std::move(sources)) {}
    void frame(float pixels_per_unit, std::vector<OverlaySprite>& out, float width) override {
        for (auto& source : sources_) source->frame(pixels_per_unit, out, width);
    }
};
void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("live overlay ") + what + " HRESULT " + std::to_string(uint32_t(hr)));
}
constexpr uint32_t slot_count = 64;
constexpr uint64_t idle_frames = 240;  // cached textures unused this long are released
}  // namespace

void set_overlay_source(std::shared_ptr<OverlaySource> source) {
    std::lock_guard lock(registry_mutex);
    registered = std::move(source);
}
void add_overlay_source(std::shared_ptr<OverlaySource> source) {
    if (!source) return;
    std::lock_guard lock(registry_mutex);
    extra_sources.push_back(std::move(source));
}
std::shared_ptr<OverlaySource> overlay_source() {
    std::lock_guard lock(registry_mutex);
    if (extra_sources.empty()) return registered;
    auto all = extra_sources;
    if (registered) all.push_back(registered);
    if (all.size() == 1) return all.front();
    return std::make_shared<CompositeSource>(std::move(all));
}
float overlay_scale(uint32_t w, uint32_t h) { return (std::min)(float(w) / 1280, float(h) / 720); }
OverlayRect overlay_pixels(const OverlaySprite& sprite, uint32_t w, uint32_t h) {
    if (sprite.full_screen) return {0, 0, float(w), float(h)};
    if (sprite.output_pixels && sprite.image) return {sprite.x, sprite.y, sprite.x + float(sprite.image->width), sprite.y + float(sprite.image->height)};
    const float s = overlay_scale(w, h), ox = (float(w) - 1280 * s) / 2, oy = (float(h) - 720 * s) / 2;
    OverlayRect r{ox + sprite.x * s, oy + sprite.y * s, ox + (sprite.x + sprite.width) * s, oy + (sprite.y + sprite.height) * s};
    if (sprite.native && sprite.image) {
        r.left = std::round(r.left); r.top = std::round(r.top);
        r.right = r.left + float(sprite.image->width); r.bottom = r.top + float(sprite.image->height);
    }
    return r;
}

struct OverlayRenderer::Impl {
    ComPtr<ID3D12Device> device;
    std::shared_ptr<OverlaySource> source;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> heap;
    UINT stride = 0;
    struct Entry {
        std::shared_ptr<const Image> keep;
        ComPtr<ID3D12Resource> texture, upload;
        uint32_t slot = 0;
        uint64_t used = 0;
        bool uploaded = false;
    };
    std::unordered_map<const Image*, Entry> cache;
    struct Retired { ComPtr<ID3D12Resource> texture, upload; uint32_t slot; uint64_t fence; };
    std::vector<Retired> retired;
    std::vector<uint32_t> free_slots;
    std::vector<OverlaySprite> sprites;
    uint32_t width = 0, height = 0;
    uint64_t serial = 0;

    void build() {
        static constexpr char source_text[] = R"(
Texture2D<float4> image : register(t0); SamplerState linearClamp : register(s0);
cbuffer Sprite : register(b0) { float4 rect; float4 tint; float4 extra; }
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID) {
    Vertex v; float2 uv = float2(id & 1, id >> 1);
    v.position = float4(lerp(rect.x, rect.z, uv.x), lerp(rect.y, rect.w, uv.y), 0, 1); v.uv = uv; return v;
}
float4 ps(Vertex v) : SV_Target {
    if (abs(v.uv.x - 0.5) * 2 > extra.x) discard;
    float4 c = extra.y > 0 ? image.Sample(linearClamp, v.uv) : float4(1, 1, 1, 1);
    return c * float4(tint.rgb * tint.a, tint.a);
}
)";
        ComPtr<ID3DBlob> vs, ps, errors;
        check(D3DCompile(source_text, sizeof(source_text) - 1, "overlay", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &errors), "vs");
        check(D3DCompile(source_text, sizeof(source_text) - 1, "overlay", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &errors), "ps");
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1, &range}; parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0, 0, 12}; parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS; sampler.MaxAnisotropy = 1;
        sampler.MaxLOD = D3D12_FLOAT32_MAX; sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{2, parameters, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> serialized;
        check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors), "root");
        check(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&root)), "root");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        auto& blend = desc.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE; blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD; blend.LogicOp = D3D12_LOGIC_OP_NOOP;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.DepthStencilState.DepthEnable = FALSE;
        desc.SampleMask = UINT_MAX; desc.SampleDesc.Count = 1;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1; desc.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
        check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso)), "pso");
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap_desc.NumDescriptors = slot_count;
        heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        check(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)), "heap");
        stride = device->GetDescriptorHandleIncrementSize(heap_desc.Type);
        // Slot 0: null view for untextured (solid) sprites.
        device->CreateShaderResourceView(nullptr, &view_desc(), heap->GetCPUDescriptorHandleForHeapStart());
        for (uint32_t i = slot_count - 1; i >= 1; --i) free_slots.push_back(i);
    }
    static const D3D12_SHADER_RESOURCE_VIEW_DESC& view_desc() {
        static const D3D12_SHADER_RESOURCE_VIEW_DESC view = [] {
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format = DXGI_FORMAT_B8G8R8A8_UNORM; v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            v.Texture2D.MipLevels = 1; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            return v;
        }();
        return view;
    }
    void release(uint64_t completed) {
        std::erase_if(retired, [&](Retired& r) {
            if (r.fence > completed) return false;
            if (r.slot) free_slots.push_back(r.slot);
            return true;
        });
    }
    void retire(Entry& entry, uint64_t fence) {
        retired.push_back({std::move(entry.texture), std::move(entry.upload), entry.slot, fence});
    }
    // Evicts the least recently used entry not used this frame; false when there is none.
    bool evict_one(uint64_t fence) {
        auto victim = cache.end();
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->second.used != serial && (victim == cache.end() || it->second.used < victim->second.used)) victim = it;
        if (victim == cache.end()) return false;
        retire(victim->second, fence); cache.erase(victim); return true;
    }
    Entry* entry_for(ID3D12GraphicsCommandList* list, const std::shared_ptr<const Image>& image, uint64_t completed, uint64_t fence) {
        if (auto it = cache.find(image.get()); it != cache.end()) { it->second.used = serial; return &it->second; }
        if (!image->width || !image->height || image->bgra.size() != size_t(image->width) * image->height * 4) return nullptr;
        if (free_slots.empty()) { evict_one(fence); release(completed); }
        if (free_slots.empty()) return nullptr;
        Entry entry; entry.keep = image; entry.used = serial;
        entry.slot = free_slots.back(); free_slots.pop_back();
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = image->width; desc.Height = image->height;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        D3D12_HEAP_PROPERTIES heap_props{}; heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
        check(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&entry.texture)), "texture");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT64 total = 0;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &total);
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Width = total; buffer.Height = 1;
        buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;
        check(device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                              IID_PPV_ARGS(&entry.upload)), "upload");
        void* mapped = nullptr; D3D12_RANGE none{0, 0};
        check(entry.upload->Map(0, &none, &mapped), "map");
        for (uint32_t row = 0; row < image->height; ++row)
            std::memcpy(static_cast<uint8_t*>(mapped) + footprint.Offset + size_t(row) * footprint.Footprint.RowPitch,
                        image->bgra.data() + size_t(row) * image->width * 4, size_t(image->width) * 4);
        entry.upload->Unmap(0, nullptr);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = entry.texture.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = entry.upload.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = footprint;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {entry.texture.Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
        list->ResourceBarrier(1, &barrier);
        auto cpu = heap->GetCPUDescriptorHandleForHeapStart(); cpu.ptr += size_t(entry.slot) * stride;
        device->CreateShaderResourceView(entry.texture.Get(), &view_desc(), cpu);
        // The upload buffer is only needed until this list completes.
        retired.push_back({nullptr, std::move(entry.upload), 0, fence});
        return &cache.emplace(image.get(), std::move(entry)).first->second;
    }
};

OverlayRenderer::OverlayRenderer(ID3D12Device* device, std::shared_ptr<OverlaySource> source)
    : impl_(std::make_unique<Impl>()) {
    impl_->device = device; impl_->source = std::move(source);
    impl_->build();
}
OverlayRenderer::~OverlayRenderer() = default;
bool OverlayRenderer::prepare(uint32_t w, uint32_t h) {
    auto& p = *impl_;
    p.sprites.clear(); p.width = w; p.height = h;
    if (!p.source || !w || !h) return false;
    const float scale = overlay_scale(w, h);
    p.source->frame(scale, p.sprites, float(w) / scale);
    return !p.sprites.empty() || !p.cache.empty() || !p.retired.empty();
}
void OverlayRenderer::draw(ID3D12GraphicsCommandList* list, const D3D12_CPU_DESCRIPTOR_HANDLE& target, uint64_t completed, uint64_t submit) {
    auto& p = *impl_;
    ++p.serial;
    p.release(completed);
    if (!p.sprites.empty()) {
        // Upload first (copies), then draw.
        std::vector<uint32_t> slots(p.sprites.size(), 0);
        for (size_t i = 0; i < p.sprites.size(); ++i)
            if (p.sprites[i].image) {
                auto* entry = p.entry_for(list, p.sprites[i].image, completed, submit);
                slots[i] = entry ? entry->slot : UINT32_MAX;
            }
        D3D12_VIEWPORT viewport{0, 0, float(p.width), float(p.height), 0, 1};
        D3D12_RECT scissor{0, 0, LONG(p.width), LONG(p.height)};
        list->RSSetViewports(1, &viewport); list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        list->SetPipelineState(p.pso.Get()); list->SetGraphicsRootSignature(p.root.Get());
        ID3D12DescriptorHeap* heaps[] = {p.heap.Get()}; list->SetDescriptorHeaps(1, heaps);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        for (size_t i = 0; i < p.sprites.size(); ++i) {
            const auto& s = p.sprites[i];
            if (slots[i] == UINT32_MAX || s.tint[3] <= 0 || s.reveal <= 0) continue;
            const auto r = overlay_pixels(s, p.width, p.height);
            const float constants[12] = {r.left / p.width * 2 - 1, 1 - r.top / p.height * 2, r.right / p.width * 2 - 1,
                                         1 - r.bottom / p.height * 2, s.tint[0], s.tint[1], s.tint[2], (std::min)(s.tint[3], 1.0f),
                                         (std::min)(s.reveal, 1.0f), s.image ? 1.0f : 0.0f, 0, 0};
            auto gpu = p.heap->GetGPUDescriptorHandleForHeapStart(); gpu.ptr += uint64_t(slots[i]) * p.stride;
            list->SetGraphicsRootDescriptorTable(0, gpu);
            list->SetGraphicsRoot32BitConstants(1, 12, constants, 0);
            list->DrawInstanced(4, 1, 0, 0);
        }
    }
    // Release textures that have not been shown for a while.
    for (auto it = p.cache.begin(); it != p.cache.end();)
        if (p.serial - it->second.used > idle_frames) { p.retire(it->second, submit); it = p.cache.erase(it); }
        else ++it;
}
}  // namespace core::live
