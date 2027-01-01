// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "registry.h"
#include "observer.h"
#include "probe.h"
#include "recorder.h"
#include "../guest_memory.h"
#include "../shaders/shader_library.h"
#if CORE_CAPTURE_MODE >= 2
#include "shader_use.h"
#endif
#include <array>
#include <chrono>
#include <mutex>
#include <thread>
#include <future>
#include <condition_variable>
#include <deque>
#include <functional>

namespace core::capture {
class Writer;
class Decoder {
public:
    explicit Decoder(RecordedMemory&);
    ~Decoder();
    void site(uint32_t pc,uint32_t lr) { pc_=pc;lr_=lr; }
    void leave(const Call&,uint32_t result);
    void lock(uint32_t resource,uint32_t address,uint32_t length);
    void draw(uint32_t device,uint32_t primitive,uint32_t start,uint32_t count,int32_t base,
              bool indexed,uint32_t up=0,uint32_t stride=0,bool up_draw=false);
    void clear(uint32_t device,uint32_t count,uint32_t rectangles,uint32_t flags,uint32_t color,uint64_t depth,uint32_t stencil);
    void resolve(uint32_t device,std::array<uint32_t,8> args,uint64_t depth,uint32_t stack92,uint32_t stack100);
    void end_frame(uint32_t device);
    void callback(uint32_t type,uint32_t routine,uint32_t argument);
    void failure(const char* reason="explicit capture failure") noexcept;
    void report_summary() noexcept;
    const Null& consumer() const { return null_; }
    Registry& registry() { return registry_; }
    const c::RingSlot& last_packet() const { return last_; }
    uint64_t failures() const { return failures_; }
#if CORE_CAPTURE_MODE >= 2
    uint64_t resource_compare_bytes() const { return resource_compare_bytes_; }
#endif
#if CORE_CAPTURE_MODE == 3
    uint64_t contract_violations() const { return contract_violations_; }
#endif
private:
    friend class Capture;
    class Scope;
    RecordedMemory& memory_;
    Registry registry_;
    Null null_;
    std::atomic<bool> foreign_failure_{false};
    std::atomic<uint32_t> owner_{0};
    std::atomic<uint64_t> foreign_calls_{0},foreign_frames_{0},rejected_calls_{0};
    std::atomic<uint64_t> summary_frames_{0},summary_draws_{0},summary_packets_{0},skipped_frames_{0};
    std::atomic_flag summary_reported_=ATOMIC_FLAG_INIT;
    std::atomic_flag failure_reported_=ATOMIC_FLAG_INIT;
    struct WriterRange { uint32_t address,length; uint64_t generation; };
    struct CompletedWrite { WriterRange range; std::vector<std::byte> bytes; };
    bool on_owner() const;
    bool producer(const char* entry);
    void reject(const char* entry) noexcept;
    uint32_t guest_word(uint32_t address);
    void check_readback(uint32_t address,uint32_t length);
    void unlock(uint32_t header,const std::vector<CompletedWrite>& captured={});
    static thread_local uint32_t pc_,lr_;
    uint32_t ring_=0;
    uint32_t ring_address_=0,ring_length_=0;
    uint64_t ring_generation_=0;
    std::optional<std::tuple<uint64_t,uint32_t,uint32_t,c::ResourceKind>> ring_key_;
    uint32_t extent_width_=0,extent_height_=0;
    uint64_t extent_epoch_=0;
    uint64_t frame_=1,sequence_=0,synthetic_=UINT64_C(1)<<63;
    c::RingSlot last_{};
    struct Program {
        BlockPtr block; sfr::shaders::Reflection reflection;
#if CORE_CAPTURE_MODE >= 2
        mutable ShaderUse use;
#endif
    };
#if CORE_CAPTURE_MODE >= 2
    uint64_t race_first_=0,race_last_=0;
#endif
    struct Reflections {
        sfr::shaders::ShaderKey key;
        std::array<sfr::shaders::Reflection,2> values;
        std::array<bool,2> valid{};
    };
    struct Shader {
        sfr::shaders::ShaderKey key;
        BlockPtr container;
        std::array<Program,2> programs;
        std::shared_future<Reflections> pending;
        bool ready=false;
    };
    std::map<uint32_t,std::shared_ptr<Shader>> programs_;
    std::map<std::vector<uint8_t>,std::shared_ptr<Shader>> shaders_;
    using ResourceKey=std::tuple<uint64_t,uint32_t,uint32_t,c::ResourceKind>;
    std::map<ResourceKey,Registry::Resource> resources_;
    std::map<uint64_t,BlockPtr> physical_allocations_;
    std::map<std::tuple<uint32_t,uint32_t,c::ResourceKind>,Registry::Resource> unmapped_;
    struct PhysicalLookup {
        uint32_t address,length; uint64_t mapping; GuestMemory::PhysicalLifetime life; uint64_t frame=0;
        c::ResourceKind kind{};Registry::Resource* resource=nullptr;
    };
    std::vector<PhysicalLookup> physical_cache_;
    uint64_t collected_mapping_=UINT64_MAX;
    struct ResourceDraw { uint64_t sequence=0,first=0,end=0; };
    std::map<uint64_t,ResourceDraw> resource_draws_;
    struct SurfaceDescription {
        c::StorageKind storage=c::StorageKind::unclassified;
        c::Extent extent{};
        uint64_t offset=0,length=1;
        uint32_t pitch=0,format=0,aspects=0;
        bool same(const SurfaceDescription&) const;
    };
    std::map<uint32_t,std::shared_ptr<Registry::Resource>> surfaces_;
    std::map<uint32_t,std::array<uint32_t,16>> surface_keys_;
    std::map<uint32_t,SurfaceDescription> surface_descriptions_;
    std::map<uint32_t,std::pair<std::array<uint32_t,16>,BlockPtr>> surface_views_;
    std::vector<Registry::Resource*> surface_invalidated_;
    BlockPtr edram_;
    std::map<uint32_t,c::ResourceKind> kinds_;
    struct Locked { uint32_t address,length; uint64_t generation; c::ResourceKind kind; ResourceKey resource; };
    std::map<uint32_t,std::vector<Locked>> locks_;
    std::vector<std::pair<uint32_t,uint32_t>> ring_ranges_;
    std::vector<c::CallbackOperand> callbacks_;
    std::array<BlockPtr,6> constant_blobs_{};
    std::array<std::array<std::byte,4096>,6> constant_bytes_{};
    std::vector<c::RawConstantWrite> raw_writes_;
    std::vector<BlockPtr> raw_write_bytes_;
    BlockPtr constants_,plain_constants_,raw_constants_,state_,declaration_,index_,empty_targets_;
    std::vector<c::RawConstantWrite> raw_constant_key_;
    std::array<uint64_t,6> raw_constant_groups_{};
    struct RawCache { uint64_t mask=0; uint32_t address=0; BlockPtr bytes; };
    std::array<RawCache,2> raw_cache_{};
    GuestMemory::CaptureStamp immediate_stamp_;
    std::optional<Registry::Resource> immediate_;
    BlockPtr immediate_bytes_;
    std::array<uint64_t,6> device_dirty_{};
    bool device_changed(uint32_t offset,uint32_t length) const;
    void snapshot(uint32_t device);
    uint64_t program_generation_=0,state_program_generation_=0;
    std::vector<std::byte> state_bytes_,declaration_bytes_;
    std::vector<c::RawState> raw_states_;
    BlockPtr bindings_,vertices_,targets_;
    std::vector<c::TargetBinding> target_entries_;
    std::array<uint32_t,5> active_targets_{};
    void flush_surface(Registry::Resource&);
    std::vector<c::TextureBinding> binding_entries_;
    std::vector<c::VertexFetch> vertex_entries_;
    std::vector<c::TextureBinding> binding_scratch_;
    std::vector<c::VertexFetch> vertex_scratch_;
    std::vector<BlockPtr> binding_deps_,vertex_deps_;
    struct TextureCache {
        uint32_t handle=0;
        uint64_t version=0;
        std::array<uint32_t,6> fetch{};
        std::array<std::byte,52> header{};
        BlockPtr view,sampler,header_blob,fetch_blob;
        uint64_t mip_version=0;
    };
    std::array<TextureCache,32> texture_cache_{};
    std::array<std::byte,0x5E8C> device_bytes_{};
    uint32_t mirrored_device_=0;
    uint32_t snapshot_device_=0;
    bool failed_=false;
    std::atomic<uint64_t> failures_{0};
    uint64_t frame_failures_=0,capture_failures_first_frame_=0,dirty_pages_=0;
#if CORE_CAPTURE_MODE >= 2
    uint64_t snapshot_bytes_=0,copies_=0,largest_copy_=0,writer_events_=0;
    uint64_t constant_events_=0,raw_constant_events_=0,up_draws_=0,direct_invalidations_=0,physical_misses_=0;
    uint64_t counts_[8]{};
    double capture_cpu_=0,capture_wall_=0,consumer_cpu_=0,consumer_wall_=0,writer_wall_=0,largest_copy_ms_=0;
    std::atomic<double> worker_cpu_{0},worker_wall_{0};
    unsigned scope_depth_=0;
    double registration_ms_=0;
    std::atomic<double> registration_worker_ms_{0},registration_worker_cpu_ms_{0};
    double state_ms_=0,constants_ms_=0,bindings_ms_=0,vertices_ms_=0;
    double up_ms_=0,raw_sources_ms_=0,frame_watch_ms_=0,collect_ms_=0;
    double snapshot_ms_=0,index_ms_=0,targets_ms_=0,definitions_ms_=0,packet_ms_=0,handoff_ms_=0,observers_ms_=0;
    double input_plan_ms_=0,device_apply_ms_=0,decode_dispatch_ms_=0;
    uint64_t resource_compare_bytes_=0,watch_queries_=0,watch_pages_=0,watch_writer_queries_=0;
#endif
#if CORE_CAPTURE_MODE == 3
    std::unique_ptr<Writer> writer_;
    std::atomic<uint64_t> contract_violations_{0};
    uint64_t frame_contract_violations_=0;
#endif
    std::mutex registration_mutex_;
    std::condition_variable registration_ready_;
    std::deque<std::packaged_task<Reflections()>> registration_jobs_;
    std::jthread registration_worker_;
    uint32_t word(uint32_t address);
    const Program* program(uint32_t device,bool vertex,bool definitions=true);
    std::vector<std::byte> bytes(uint32_t address,uint32_t length);
    std::vector<std::byte> physical_bytes(uint32_t address,uint32_t length,uint64_t generation);
    void read(uint32_t address,std::span<std::byte>);
    BlockPtr own(uint32_t address,uint32_t length);
    void materialize_constants();
    Registry::Resource& resource(uint32_t address,uint32_t length,c::ResourceKind,uint32_t writer_header=0,uint32_t consumed_offset=0);
    Registry::Resource& surface(uint32_t handle,uint32_t slot,uint32_t device);
    void surface_write(uint32_t handle);
    BlockPtr surface_view(uint32_t handle,uint32_t slot,uint32_t device);
    BlockPtr texture_view(uint32_t handle,uint32_t fetch_address,const uint32_t* fetch,Registry::Resource&,BlockPtr header={},BlockPtr raw_fetch={});
    BlockPtr targets(uint32_t device,uint32_t mask);
    BlockPtr state(uint32_t device,uint32_t primitive);
    BlockPtr bindings(uint32_t device,const Program*,const Program*);
    BlockPtr vertices(uint32_t device,const Program*,BlockPtr immediate,uint32_t stride,uint32_t up,BlockPtr up_bytes);
    void complete(uint32_t resource,uint32_t address,uint32_t length,c::ResourceKind,std::span<const std::byte> captured={});
    void submit(c::RingSlot,std::initializer_list<BlockPtr> roots);
    void unverified();
    void handle_failure();
    void report_failure(const char*) noexcept;
    void collect();
    void report_frame();
    void requirements(std::vector<InputRange>&,uint32_t device,bool indexed,uint32_t start,uint32_t count,bool up,bool drawing=true,uint32_t targets=31);
    struct InputKey {
        std::array<std::byte,1040> layout;
        uint64_t programs;
        uint32_t device,targets;
        bool indexed,up,drawing;
        bool operator==(const InputKey&) const = default;
    };
    std::optional<InputKey> input_key_;
    std::vector<InputRange> input_cache_;
    void apply_device(uint32_t device,uint32_t offset,std::span<const std::byte>);
public:
    static uint32_t texture_length(const uint32_t*);
    uint64_t record_bytes=0,record_commands=0,dirty_misses=0;
    uint64_t total_record_bytes=0,total_record_commands=0,total_dirty_misses=0;
    uint64_t frame_watch_queries=0,frame_watch_pages=0;
    double record_ms=0,decode_ms=0,total_record_ms=0,total_decode_ms=0;
    uint64_t reader_exits=0,total_reader_exits=0;
#if CORE_CAPTURE_MODE >= 2
    std::array<Volume,size_t(Category::count)> record_volume{},total_record_volume{};
    double command_append_ms=0;
#endif
};
}
