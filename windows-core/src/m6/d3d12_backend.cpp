// SPDX-License-Identifier: GPL-3.0-or-later
#include "d3d12_backend.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <cassert>
#include <bit>
#include <map>
#include <string>

namespace core::m6 {
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("M6 D3D12 HRESULT " + std::to_string(uint32_t(hr)));
}
static void range(uint64_t offset, uint64_t length, uint64_t size) {
    if (offset > size || length > size - offset) throw std::runtime_error("D3D12 range out of bounds");
}
class D3D12 final : public Backend {
    const std::thread::id owner_ = std::this_thread::get_id();
    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE event_ = nullptr;
    uint64_t next_ = 0;
#ifdef CORE_M6_DIAGNOSTICS
    uint64_t logical_frame_ = 0, frequency_ = 0;
    std::vector<GpuTiming> timings_;
#endif
    struct Batch {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        std::vector<ComPtr<ID3D12Resource>> resources;
        std::vector<std::pair<uint64_t, uint64_t>> upload_charges;
        uint64_t fence = 0;
#ifdef CORE_M6_DIAGNOSTICS
        ComPtr<ID3D12QueryHeap> timestamps;
        ComPtr<ID3D12Resource> timestamp_bytes;
        uint64_t logical_frame = 0;
#endif
    };
    std::unique_ptr<Batch> current_;
    std::deque<std::unique_ptr<Batch>> submitted_;
    struct Image {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12DescriptorHeap> rtv;
        D3D12_RESOURCE_STATES state;
        uint64_t lease, allocation, length;
        uint32_t width = 0, height = 0;
    };
    std::map<uint64_t, Image> images_;
    std::map<uint64_t, Bytes> used_;
    struct Readback {
        ComPtr<ID3D12Resource> resource;
        uint64_t length, row_pitch = 0, row_bytes = 0;
        uint32_t rows = 0;
        uint64_t lease = 0, charge = 0;
    };
    std::map<uint64_t, Readback> readbacks_;
    void owner() const {
        assert(std::this_thread::get_id() == owner_);
        if (std::this_thread::get_id() != owner_) throw std::runtime_error("D3D12 call outside M6");
    }
    void reserve(const Lease& lease, Bytes add) {
        auto& used = used_[lease.id];
        auto fits = [](uint64_t used, uint64_t add, uint64_t limit) { return used <= limit && add <= limit - used; };
        if (!fits(used.payload, add.payload, lease.charge.payload) || !fits(used.upload, add.upload, lease.charge.upload) ||
            !fits(used.descriptors, add.descriptors, lease.charge.descriptors))
            throw CapacityError("D3D12 storage exceeds immutable lease budget");
        used.payload += add.payload; used.upload += add.upload; used.descriptors += add.descriptors;
    }
    Batch& commands() {
        owner();
        if (!current_) {
            current_ = std::make_unique<Batch>();
            check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&current_->allocator)));
            check(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, current_->allocator.Get(), nullptr, IID_PPV_ARGS(&current_->list)));
#ifdef CORE_M6_DIAGNOSTICS
            D3D12_QUERY_HEAP_DESC query{}; query.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; query.Count = 2;
            check(device_->CreateQueryHeap(&query, IID_PPV_ARGS(&current_->timestamps)));
            current_->timestamp_bytes = buffer(16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            current_->logical_frame = logical_frame_;
            current_->list->EndQuery(current_->timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
#endif
        }
        return *current_;
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
        if (!size) throw std::runtime_error("empty D3D12 buffer");
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = size;
        desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
        desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return desc;
    }
    uint64_t allocation_bytes(const D3D12_RESOURCE_DESC& desc) {
        auto size = device_->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        if (size == UINT64_MAX) throw std::runtime_error("invalid D3D12 allocation size");
        return size;
    }
    ComPtr<ID3D12Resource> buffer(uint64_t size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
        owner();
        D3D12_HEAP_PROPERTIES properties{}; properties.Type = heap;
        auto desc = buffer_desc(size);
        ComPtr<ID3D12Resource> resource;
        check(device_->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)));
        return resource;
    }
    void transition(Image& image, D3D12_RESOURCE_STATES state) {
        owner();
        if (state == image.state) return;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {image.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, image.state, state};
        commands().list->ResourceBarrier(1, &barrier); image.state = state;
    }
    c::Allocation allocation(const Lease& lease, const c::ResourceVersion& version) {
        auto resource = definition<c::Resource>(lease, version.resource.value, c::BlockKind::resource);
        auto a = definition<c::Allocation>(lease, resource.allocation.value, c::BlockKind::allocation);
        if (!a.generation || a.reserved || resource.reserved || version.reserved || !version.version || a.backing.value ||
            a.backing_offset || a.storage != c::StorageKind::host_default)
            throw std::runtime_error("unsupported synthetic allocation/version");
        range(version.byte_offset, version.byte_length, a.byte_length);
        return a;
    }
    void upload(const c::UploadPacket& p, const Lease& lease) {
        auto recipe = definition<c::UploadRecipe>(lease, p.recipe_id.value, c::BlockKind::upload_recipe);
        auto v = definition<c::ResourceVersion>(lease, p.version_id.value, c::BlockKind::resource_version);
        auto resource = definition<c::Resource>(lease, v.resource.value, c::BlockKind::resource);
        auto a = allocation(lease, v);
        auto bytes = blob(lease, p.bytes_id);
        if (recipe.destination.value != p.version_id.value || recipe.bytes.value != p.bytes_id.value || v.bytes.value != p.bytes_id.value ||
            v.origin != c::ContentOrigin::cpu_snapshot || v.previous.value || v.producer_sequence ||
            recipe.texture_view.value || recipe.mip || recipe.layer || recipe.destination_offset || v.byte_offset ||
            recipe.source_offset || recipe.byte_length != v.byte_length || recipe.byte_length != bytes.size() ||
            a.byte_length != v.byte_length || images_.contains(p.version_id.value) ||
            (resource.kind != c::ResourceKind::vertex_buffer && resource.kind != c::ResourceKind::index_buffer && resource.kind != c::ResourceKind::immediate))
            throw std::runtime_error("unsupported/mismatching synthetic raw upload");
        auto storage = allocation_bytes(buffer_desc(bytes.size()));
        reserve(lease, {storage, storage, 0});
        auto staging = buffer(bytes.size(), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* data; D3D12_RANGE empty{0, 0}; check(staging->Map(0, &empty, &data));
        std::memcpy(data, bytes.data(), bytes.size()); staging->Unmap(0, nullptr);
        Image image{buffer(bytes.size(), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST), {},
                    D3D12_RESOURCE_STATE_COPY_DEST, lease.id, a.header.id, uint64_t(bytes.size())};
        auto& batch = commands();
        batch.list->CopyBufferRegion(image.resource.Get(), 0, staging.Get(), 0, bytes.size());
        batch.resources.push_back(staging);
        batch.upload_charges.emplace_back(lease.id, storage);
        images_.emplace(p.version_id.value, std::move(image));
    }
    void clear(const c::ClearPacket& p, const Lease& lease) {
        auto payload = definition<c::ClearPayload>(lease, p.payload_id.value, c::BlockKind::clear_payload);
        auto targets = definition<c::TargetSet>(lease, p.target_set_id.value, c::BlockKind::target_set);
        auto target_bytes = lease.block(p.target_set_id.value, c::BlockKind::target_set);
        auto section = targets.targets;
        if (payload.targets.value != p.target_set_id.value || section.count != 1 || section.stride != sizeof(c::TargetBinding) ||
            section.offset != sizeof(targets) || section.byte_length != sizeof(c::TargetBinding) ||
            target_bytes.size() != sizeof(targets) + sizeof(c::TargetBinding))
            throw std::runtime_error("unsupported synthetic targets");
        c::TargetBinding target; std::memcpy(&target, target_bytes.data() + section.offset, sizeof(target));
        auto view = definition<c::SurfaceView>(lease, target.view.value, c::BlockKind::surface_view);
        auto v = definition<c::ResourceVersion>(lease, target.after.value, c::BlockKind::resource_version);
        auto resource = definition<c::Resource>(lease, v.resource.value, c::BlockKind::resource);
        auto a = allocation(lease, v);
        uint64_t length = uint64_t(view.extent.width) * view.extent.height * 4;
        // shortcut: only the declared full-surface synthetic profile, replace with G/E format/rectangle handling for real replay.
        if (resource.kind != c::ResourceKind::color_surface || target.slot || target.aspects != 1 || target.before.value || !target.after.value ||
            view.storage.value != a.header.id || view.aspects != 1 || view.reserved || view.format != 0 ||
            !view.extent.width || !view.extent.height || view.extent.width > 4096 || view.extent.height > 4096 ||
            view.extent.depth != 1 || view.extent.samples != 1 || view.pitch != view.extent.width * 4 ||
            view.byte_offset || view.byte_length != length || a.byte_length != length || v.byte_length != length ||
            v.byte_offset || v.bytes.value || v.previous.value || v.origin != c::ContentOrigin::gpu_write ||
            v.producer_sequence != p.header.sequence || payload.flags != 1 || payload.depth_bits || payload.stencil ||
            payload.rectangles.offset || payload.rectangles.count || payload.rectangles.stride || payload.rectangles.byte_length ||
            payload.header.byte_length != sizeof(payload) || payload.scissor_enable || payload.raster_rectangle_mode ||
            payload.scissor.left || payload.scissor.top || payload.scissor.right || payload.scissor.bottom ||
            payload.viewport_words[0] || payload.viewport_words[1] || payload.viewport_words[4] ||
            payload.viewport_words[2] != std::bit_cast<uint32_t>(float(view.extent.width)) ||
            payload.viewport_words[3] != std::bit_cast<uint32_t>(float(view.extent.height)) ||
            payload.viewport_words[5] != std::bit_cast<uint32_t>(1.0f) || images_.contains(target.after.value) ||
            !lease.charge.descriptors)
            throw std::runtime_error("unsupported synthetic clear profile");
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = view.extent.width; desc.Height = view.extent.height; desc.DepthOrArraySize = 1;
        desc.MipLevels = 1; desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        reserve(lease, {allocation_bytes(desc), 0, device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV)});
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        Image image{{}, {}, D3D12_RESOURCE_STATE_RENDER_TARGET, lease.id, a.header.id, length, view.extent.width, view.extent.height};
        check(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, image.state, nullptr, IID_PPV_ARGS(&image.resource)));
        D3D12_DESCRIPTOR_HEAP_DESC hd{}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 1;
        check(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&image.rtv)));
        auto handle = image.rtv->GetCPUDescriptorHandleForHeapStart();
        device_->CreateRenderTargetView(image.resource.Get(), nullptr, handle);
        auto color = payload.color;
        float rgba[] = {float((color >> 16) & 255) / 255, float((color >> 8) & 255) / 255,
                        float(color & 255) / 255, float(color >> 24) / 255};
        commands().list->ClearRenderTargetView(handle, rgba, 0, nullptr);
        images_.emplace(target.after.value, std::move(image));
    }
public:
    explicit D3D12(bool warp) {
        owner();
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)));
        ComPtr<IDXGIAdapter> adapter;
        if (warp) check(factory_->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)));
        D3D12_COMMAND_QUEUE_DESC desc{}; desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device_->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue_)));
#ifdef CORE_M6_DIAGNOSTICS
        check(queue_->GetTimestampFrequency(&frequency_));
#endif
        check(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event_) throw std::runtime_error("D3D12 fence event creation failed");
    }
    ~D3D12() override {
        assert(std::this_thread::get_id() == owner_);
        if (std::this_thread::get_id() != owner_) std::terminate();
        // Drain submitted GPU use before destroying descriptors, uploads or allocators.
        if (next_ && fence_->GetCompletedValue() < next_) {
            ResetEvent(event_);
            if (FAILED(fence_->SetEventOnCompletion(next_, event_)) || WaitForSingleObject(event_, 10000) != WAIT_OBJECT_0) {
                ComPtr<ID3D12Device5> removable;
                if (SUCCEEDED(device_.As(&removable))) removable->RemoveDevice();
            }
        }
        if (event_) CloseHandle(event_);
    }
    void record(const c::RingSlot& p, const Lease& lease) override {
        owner();
#ifdef CORE_M6_DIAGNOSTICS
        logical_frame_ = header(p).logical_frame_id;
#endif
        switch (header(p).kind) {
        case c::PacketKind::upload: upload(p.upload, lease); break;
        case c::PacketKind::clear: clear(p.clear, lease); break;
        case c::PacketKind::end_frame: {
            auto f = definition<c::FrameInfo>(lease, p.end_frame.frame_info_id.value, c::BlockKind::frame_info);
            if (!images_.contains(p.end_frame.final_image.value) || f.timing_policy != 1 || f.reserved ||
                !f.simulation_rate_num || !f.simulation_rate_den || !f.presentation_rate_num || !f.presentation_rate_den)
                throw std::runtime_error("unsupported synthetic EndFrame");
            break;
        }
        case c::PacketKind::release:
            if (!p.release.released_id || p.release.last_use_sequence >= p.release.header.sequence || p.release.reserved_word)
                throw std::runtime_error("invalid Release");
            // Registry association retirement belongs to B/I; engine retains the lease through fences/references.
            break;
        case c::PacketKind::readback: {
            auto t = lease.ticket(p.readback.ticket_id);
            auto recipe = definition<c::ReadbackRecipe>(lease, p.readback.recipe_id.value, c::BlockKind::readback_recipe);
            if (t.id.value != p.readback.ticket_id.value || t.kind != c::CompletionKind::readback ||
                t.version.value != recipe.source.value || t.byte_offset != recipe.byte_offset || t.byte_length != recipe.byte_length ||
                t.producer_dependency > t.published_cutoff || t.published_cutoff >= p.readback.header.sequence ||
                recipe.texture_view.value || recipe.mip || recipe.layer)
                throw std::runtime_error("invalid/unsupported synthetic readback marker");
            // The independent mailbox schedules this ticket; replaying the marker never repeats its side effect.
            break;
        }
        default: throw std::runtime_error("unsupported D3D12 skeleton packet (draw/resolve)");
        }
    }
    uint64_t submit() override {
        owner();
        if (current_) {
#ifdef CORE_M6_DIAGNOSTICS
            current_->list->EndQuery(current_->timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
            current_->list->ResolveQueryData(current_->timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, current_->timestamp_bytes.Get(), 0);
#endif
            check(current_->list->Close());
            ID3D12CommandList* lists[] = {current_->list.Get()}; queue_->ExecuteCommandLists(1, lists);
        }
        if (next_ == UINT64_MAX - 1) throw std::runtime_error("D3D12 fence exhaustion");
        check(queue_->Signal(fence_.Get(), ++next_));
        if (current_) { current_->fence = next_; submitted_.push_back(std::move(current_)); }
        return next_;
    }
    uint64_t completed() override {
        owner(); auto value = fence_->GetCompletedValue();
        if (value == UINT64_MAX) { check(device_->GetDeviceRemovedReason()); throw std::runtime_error("D3D12 device removed"); }
        while (!submitted_.empty() && submitted_.front()->fence <= value) {
#ifdef CORE_M6_DIAGNOSTICS
            auto& batch = *submitted_.front();
            void* data; D3D12_RANGE read{0, 16}; check(batch.timestamp_bytes->Map(0, &read, &data));
            uint64_t ticks[2]; std::memcpy(ticks, data, sizeof(ticks));
            D3D12_RANGE empty{0, 0}; batch.timestamp_bytes->Unmap(0, &empty);
            timings_.push_back({batch.logical_frame, double(ticks[1] - ticks[0]) * 1000 / frequency_});
#endif
            for (auto [lease, bytes] : submitted_.front()->upload_charges) used_.at(lease).upload -= bytes;
            submitted_.pop_front();
        }
        return value;
    }
    HANDLE event(uint64_t observed_completed) override {
        owner();
        // Arm from the caller's snapshot: completion between query and arm must still signal.
        if (observed_completed < next_) { check(fence_->SetEventOnCompletion(next_, event_)); return event_; }
        return nullptr;
    }
    void readback(const c::CompletionTicket& t, const Lease& lease) override {
        owner();
        auto it = images_.find(t.version.value);
        if (it == images_.end()) throw std::runtime_error("missing readback GPU version");
        auto v = definition<c::ResourceVersion>(lease, t.version.value, c::BlockKind::resource_version);
        auto a = allocation(lease, v);
        auto& image = it->second;
        if (t.allocation.value != a.header.id || t.allocation.value != image.allocation || readbacks_.contains(t.id.value))
            throw std::runtime_error("readback allocation lifetime mismatch");
        range(t.byte_offset, t.byte_length, image.length);
        transition(image, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Readback out{{}, t.byte_length};
        if (image.width) {
            if (t.byte_offset || t.byte_length != image.length) throw std::runtime_error("unsupported partial texture readback");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows; UINT64 row_bytes, total;
            auto desc = image.resource->GetDesc();
            device_->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rows, &row_bytes, &total);
            out.charge = allocation_bytes(buffer_desc(total));
            reserve(lease, {0, out.charge, 0}); out.lease = lease.id;
            out.resource = buffer(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            out.rows = rows; out.row_bytes = row_bytes; out.row_pitch = footprint.Footprint.RowPitch;
            D3D12_TEXTURE_COPY_LOCATION dst{}; dst.pResource = out.resource.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION src{}; src.pResource = image.resource.Get();
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            commands().list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        } else {
            out.charge = allocation_bytes(buffer_desc(t.byte_length));
            reserve(lease, {0, out.charge, 0}); out.lease = lease.id;
            out.resource = buffer(t.byte_length, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            commands().list->CopyBufferRegion(out.resource.Get(), 0, image.resource.Get(), t.byte_offset, t.byte_length);
        }
        commands().resources.push_back(out.resource);
        readbacks_.emplace(t.id.value, std::move(out));
    }
    std::vector<std::byte> readback_result(const c::CompletionTicket& t) override {
        owner(); auto it = readbacks_.find(t.id.value);
        if (it == readbacks_.end()) throw std::runtime_error("missing owned readback");
        auto& out = it->second;
        std::vector<std::byte> bytes(size_t(out.length));
        void* data; D3D12_RANGE read{0, SIZE_T(out.resource->GetDesc().Width)};
        check(out.resource->Map(0, &read, &data));
        if (out.rows) for (uint32_t row = 0; row < out.rows; ++row)
            std::memcpy(bytes.data() + row * out.row_bytes, static_cast<std::byte*>(data) + row * out.row_pitch, size_t(out.row_bytes));
        else std::memcpy(bytes.data(), data, bytes.size());
        D3D12_RANGE empty{0, 0}; out.resource->Unmap(0, &empty);
        used_.at(out.lease).upload -= out.charge; readbacks_.erase(it);
        return bytes;
    }
    void control(const c::CompletionTicket& t, const Lease& lease) override {
        owner();
        if (t.kind == c::CompletionKind::device_create || t.kind == c::CompletionKind::device_reset) {
            if (blob(lease, t.control_payload).size() != 31 * sizeof(uint32_t)) throw std::runtime_error("invalid presentation control payload");
            // Headless profile has no presentation state; reset is an ordered idle barrier.
        } else if (t.kind != c::CompletionKind::flush && t.kind != c::CompletionKind::callback && t.kind != c::CompletionKind::shutdown)
            throw std::runtime_error("unsupported D3D12 control");
        // Callback returns a ticket result only. Guest code runs exclusively in the guest scheduler.
    }
    void reclaim(uint64_t lease) override {
        owner(); std::erase_if(images_, [&](const auto& item) { return item.second.lease == lease; });
        used_.erase(lease);
    }
#ifdef CORE_M6_DIAGNOSTICS
    std::vector<GpuTiming> gpu_timings() override { owner(); auto out = std::move(timings_); timings_.clear(); return out; }
#endif
};
std::unique_ptr<Backend> make_d3d12_backend(bool warp) { return std::make_unique<D3D12>(warp); }
}
