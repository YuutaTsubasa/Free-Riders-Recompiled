// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/capture.h"
#include "capture/writer.h"
#include "capture_threads.h"
#include "capture_hot_path.h"
#include "capture_probe.h"
#include "capture_recorder.h"
#include "capture_reference.h"
#include "shaders/container.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <functional>

using namespace core::capture;
namespace {
void check(bool b,const char* why){if(!b)throw std::runtime_error(why);}
void rejects(const std::function<void()>& f){try{f();}catch(const std::runtime_error&){return;}throw std::runtime_error("expected rejection");}
template<class T> T value(const BlockPtr& p){T v;std::memcpy(&v,p->bytes.data(),sizeof(v));return v;}
void set(GuestMemory& memory,uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,0x71600000,address);}
core::trace::Bytes header() {
    core::trace::Bytes b(256);std::copy_n("S2TRACE\0",8,b.begin());
    for(auto [at,v]:{std::pair{8u,1u},{12u,256u},{16u,1u},{20u,c::block_schema},{24u,1u},{28u,7u},{128u,sfr::shaders::translator_version},{132u,1u},{152u,1280u},{156u,720u},{160u,1280u},{164u,720u},{176u,60u},{180u,1u},{184u,60u},{188u,1u}})core::trace::put(b,at,v,4);
    b[32]=b[64]=b[192]=1;return b;
}
core::trace::Bytes verified_trace() {
    Registry registry;auto r=registry.create(0xE0000000,64,1,c::ResourceKind::color_surface);
    std::vector<std::byte> pixels(32);
    for(uint32_t offset:{0u,32u}){registry.begin(r,1);registry.complete(r,1,offset,pixels);}
    auto before=registry.gpu(r,900,c::ContentOrigin::gpu_write);
    c::SurfaceView view{};view.storage={Registry::id(r.allocation)};view.byte_length=64;view.extent={4,4,1,1};view.pitch=4;view.aspects=1;
    auto surface=registry.add(c::BlockKind::surface_view,view,{r.allocation});
    c::TargetBinding target{0,1,{Registry::id(before)},{Registry::id(r.version)},{Registry::id(surface)}};
    auto targets=registry.section(c::BlockKind::target_set,c::TargetSet{},&c::TargetSet::targets,std::span<const c::TargetBinding>(&target,1),{before,r.version,surface});
    c::ClearPayload clear{};clear.targets={Registry::id(targets)};clear.flags=1;auto payload=registry.add(c::BlockKind::clear_payload,clear,{targets});
    Writer writer(header(),12,1);c::RingSlot p{};p.clear.header={12,900,c::PacketKind::clear,0,0x824F6DC8,0x82223344};p.clear.target_set_id={Registry::id(targets)};p.clear.payload_id={Registry::id(payload)};p.clear.capture_batch_id={1};std::array roots{targets,payload};writer.packet(p,roots);
    c::FrameInfo f{};f.extent_epoch=1;f.guest=f.internal=f.window={4,4,1,1};f.timing_policy=1;f.simulation_rate_num=f.presentation_rate_num=60;f.simulation_rate_den=f.presentation_rate_den=1;f.color_space=1;
    auto info=registry.add(c::BlockKind::frame_info,f);p={};p.end_frame.header={12,901,c::PacketKind::end_frame,0,0x824E65A0,0x82223344};p.end_frame.frame_info_id={Registry::id(info)};p.end_frame.final_image={Registry::id(r.version)};p.end_frame.capture_batch_id={2};std::array end_roots{info,r.version};writer.packet(p,end_roots);
    auto bytes=writer.finish();check(core::trace::decode(bytes).replayable(),"fully classified synthetic trace is replay eligible");return bytes;
}
void texture_page_reuse() {
    GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
    memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
    const auto address=memory.allocate_physical(8192);Capture capture(memory);
    auto shader_bytes=capture_texture_shader();memory.write(header+512,shader_bytes.data(),shader_bytes.size());
    capture.leave(capture.enter(0x824ED770,0,{header+512}),header+32);set(memory,device+12872,header+32);
    constexpr uint32_t fetch=0x480+16*24;
    set(memory,device+fetch,2|(1u<<22));set(memory,device+fetch+4,address|6);
    set(memory,device+fetch+8,7|(31u<<13));set(memory,device+fetch+20,1u<<9);
    capture.draw(device,4,0,3,0,false);const auto first=capture.last_packet().draw;
    auto binding=capture.registry().find(first.bindings_id.value);auto block=value<c::BindingBlock>(binding);
    check(block.textures.count==1,"texture shader reflects one physical slot");
    c::TextureBinding entry;std::memcpy(&entry,binding->bytes.data()+block.textures.offset,sizeof(entry));
    auto version=value<c::ResourceVersion>(capture.registry().find(entry.version.value));
    std::array roots{binding};auto retained=capture.registry().lease(roots);
    const auto before=capture.registry().created_blocks();memory.base()[address+4096+17]=0x6b;
    capture.draw(device,4,0,3,0,false);const auto changed=capture.last_packet().draw;
    check(capture.registry().created_blocks()-before==6,"one dirty texture page creates leaf, segmented blob, provenance, version, view and bindings only");
    check(changed.bindings_id.value!=first.bindings_id.value && changed.state_id.value==first.state_id.value && changed.constants_id.value==first.constants_id.value && changed.vertex_set_id.value==first.vertex_set_id.value,"texture page leaves unrelated blocks unchanged");
    check(retained->block(version.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+4096+17]==std::byte{0},"draw overwrite preserves retained texture bytes");
    const auto stable=capture.registry().created_blocks();memory.base()[address+4096+17]=0x6b;capture.draw(device,4,0,3,0,false);
    check(capture.registry().created_blocks()==stable,"same-value stores on a watched page create no definitions");
    set(memory,device+0x3148,surface);capture.end_frame(device);set(memory,device+0x3148,0);
    memory.base()[address+19]=0x7c;capture.draw(device,4,0,3,0,false);
    check(capture.last_packet().draw.bindings_id.value!=changed.bindings_id.value,"next-frame overwrite creates another texture version");
    check(retained->block(version.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+19]==std::byte{0},"frame reclamation preserves the earlier lease");
}
void ownership() {
    Registry registry;std::vector<std::byte> source(64,std::byte{0x41});
    for(auto kind:{c::ResourceKind::immediate,c::ResourceKind::vertex_buffer,c::ResourceKind::index_buffer,c::ResourceKind::texture}) {
        auto r=registry.create(0xE0000000,64,1,kind);registry.begin(r,1);registry.complete(r,1,0,source);
        auto a=r.version;std::array roots{a};auto retained=registry.lease(roots);auto old=value<c::ResourceVersion>(a);
        source.assign(64,std::byte{0x42});registry.begin(r,1);rejects([&]{registry.check(r,1,0,1);});registry.complete(r,1,0,source);
        auto current=value<c::ResourceVersion>(r.version);check(current.bytes.value!=old.bytes.value,"overwrite must publish a different blob");
        auto bytes=retained->block(old.bytes.value,c::BlockKind::byte_blob);check(bytes.back()==std::byte{0x41},"retained frame observes its own bytes");
        auto patch=std::vector<std::byte>(4,std::byte{0x63});registry.begin(r,1);registry.complete(r,1,8,patch);
        auto patch_bytes=value<c::ResourceVersion>(r.version).bytes.value;std::array patched_roots{r.version};auto patched=registry.lease(patched_roots);
        const auto contents=patched->block(patch_bytes,c::BlockKind::byte_blob).subspan(sizeof(c::ByteBlob));check(contents[7]==std::byte{0x42} && contents[8]==std::byte{0x63} && contents[12]==std::byte{0x42},"partial patch keeps exterior");
        rejects([&]{registry.check(r,2,0,1);});rejects([&]{registry.check(r,1,63,2);});
        auto reused=registry.create(0xE0000000,64,2,kind);registry.begin(reused,2);registry.complete(reused,2,0,source);
        check(value<c::Allocation>(reused.allocation).generation==2,"reused address receives a new lifetime");
        check(retained->block(old.bytes.value,c::BlockKind::byte_blob).back()==std::byte{0x41},"free/reuse cannot corrupt a delayed lease");
        source.assign(64,std::byte{0x41});
    }
    Registry tiny_registry(128);rejects([&]{tiny_registry.blob(std::vector<std::byte>(129));});
    Registry bounded(600);auto retained_blob=bounded.blob(std::vector<std::byte>(128,std::byte{0x6a}));
    std::array roots{retained_blob};auto lease=bounded.lease(roots);roots[0].reset();retained_blob.reset();
    rejects([&]{bounded.blob(std::vector<std::byte>(400));});
    lease.reset();bounded.collect({});check(bool(bounded.blob(std::vector<std::byte>(400))),"payload budget reclaims only after the delayed lease retires");
    core::m6::LeasePtr survivor;uint64_t survivor_id=0;
    {Registry transient;auto b=transient.blob(source);survivor_id=Registry::id(b);std::array roots{b};survivor=transient.lease(roots);}
    check(survivor->block(survivor_id,c::BlockKind::byte_blob).back()==std::byte{0x41},"retained blocks own their allocator after registry destruction");
    Registry split;
    auto large=split.blob(std::vector<std::byte>(1u<<20)),small_blob=split.blob(source);
    std::array large_roots{large};auto held=split.lease(large_roots);
    std::array small_roots{small_blob};split.end_frame(small_roots);
    check(split.live_blob_bytes()>=(1u<<20),"a retained lease must pin its large snapshot");
    held.reset();split.end_frame(small_roots);
    check(split.live_bytes()<65536 && split.live_blob_bytes()==source.size(),"a small persistent root must not pin a dead large snapshot");
    check(split.live_block_bytes()<=split.live_bytes(),"live payload and pinned arena accounting must agree");
    Registry gpu;
    auto output=gpu.create(0xE0000000,64,1,c::ResourceKind::texture);
    gpu.begin(output,1);gpu.complete(output,1,0,source);gpu.gpu(output,1,c::ContentOrigin::gpu_resolve);
    std::array gpu_roots{output.version};gpu.end_frame(gpu_roots);
    check(blob(output.cpu_observation).front()==std::byte{0x41},"GPU versions retain the CPU comparison baseline across collection");
    const std::array direct{std::byte{0x62}};gpu.begin(output,1);gpu.complete(output,1,8,direct,0,0,false);
    check(value<c::ResourceVersion>(output.version).origin==c::ContentOrigin::unclassified,"a partial CPU observation cannot establish GPU exterior bytes");
    auto baseline=materialize(output.cpu_observation);
    check(baseline[sizeof(c::ByteBlob)+7]==std::byte{0x41} && baseline[sizeof(c::ByteBlob)+8]==std::byte{0x62},"the CPU comparison baseline preserves unchanged exterior without classifying it as GPU content");
}
void frame_definitions() {
    Registry registry;std::array<std::byte,4> data{};
    auto first=registry.blob(data);const auto first_id=Registry::id(first);std::array roots{first};
    const auto batch=registry.synchronous_lease(roots).id;
    for(uint32_t draw=0;draw<850;++draw) {
        check(registry.synchronous_lease(roots).id==batch,"unchanged draws share one frame definition table");
        registry.retire_lease();
    }
    data[0]=std::byte{0x61};auto second=registry.blob(data);std::array next{second};
    const auto& lease=registry.synchronous_lease(next);
    check(lease.id==batch && lease.block(Registry::id(first),c::BlockKind::byte_blob).back()==std::byte{0},"incremental definitions preserve earlier draw roots");
    registry.collect(next);
    check(lease.block(Registry::id(first),c::BlockKind::byte_blob).back()==std::byte{0},"mid-frame garbage collection preserves all submitted roots");
    registry.end_frame(next);
    check(registry.synchronous_lease(next).id!=batch,"next frame starts a new table and imports persistent roots once");
    rejects([&]{registry.synchronous_lease(next).block(first_id,c::BlockKind::byte_blob);});
    registry=Registry();
    check(registry.live_bytes()==0,"registry replacement destroys the frame before its backing pool");
}
void segmentation_and_reclamation() {
    Registry registry;constexpr uint32_t length=8u<<20;
    auto r=registry.create(0xE0000000,length,1,c::ResourceKind::vertex_buffer);
    std::vector<std::byte> initial(length,std::byte{0x41});registry.begin(r,1);registry.complete(r,1,0,initial);
    std::array original_roots{r.version};auto retained=registry.lease(original_roots);const auto original=value<c::ResourceVersion>(r.version);
    original_roots[0].reset();
    const auto obsolete=Registry::id(r.version);
    const auto before=registry.copy_bytes;
    std::array<std::byte,7> patch;patch.fill(std::byte{0x62});registry.begin(r,1);registry.complete(r,1,4093,patch);
    check(registry.copy_bytes-before<4096,"seven-byte ring patch never copies eight MiB");
    {
        std::array roots{r.version};auto current=registry.lease(roots);auto v=value<c::ResourceVersion>(r.version);
        const auto data=current->block(v.bytes.value,c::BlockKind::byte_blob).subspan(sizeof(c::ByteBlob));
        check(data[4092]==std::byte{0x41} && data[4093]==std::byte{0x62} && data[4099]==std::byte{0x62} && data[4100]==std::byte{0x41},"cross-boundary span keeps both exteriors");
        check(retained->block(original.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+4093]==std::byte{0x41},"retained lease keeps bytes before partial overwrite");
    }
    std::array live_roots{r.version};registry.end_frame(live_roots);
    check(registry.contains(obsolete),"retained lease pins the old version");retained.reset();registry.end_frame(live_roots);check(!registry.contains(obsolete),"superseded version retires at the next owner epoch");
    // Reset to an unwritten ring; only the completed spans become owned/initialized.
    r=registry.create(0xE0000000,length,2,c::ResourceKind::vertex_buffer);
    c::StateBlock state{};state.unclassified=1;auto st=registry.add(c::BlockKind::state,state);
    auto binding=registry.add(c::BlockKind::binding,c::BindingBlock{}),constants=registry.add(c::BlockKind::constant,c::ConstantBlock{});
    auto targets=registry.add(c::BlockKind::target_set,c::TargetSet{}),info=registry.add(c::BlockKind::frame_info,c::FrameInfo{});
    Null consumer;uint64_t sequence=0,flat_bytes=0,flat_blocks=0;
    core::m6::LeasePtr previous;
    std::vector<std::byte> span(4096);
    for(uint32_t frame=1;frame<=20000;++frame) {
        std::fill(span.begin(),span.end(),std::byte(frame&255));const uint32_t offset=(frame%256)*4096;
        registry.begin(r,2);registry.complete(r,2,offset,span);
        c::VertexFetch fetch{};fetch.version={Registry::id(r.version)};fetch.byte_offset=offset;fetch.byte_length=4096;
        auto vertices=registry.section(c::BlockKind::vertex_set,c::VertexSet{},&c::VertexSet::fetches,std::span<const c::VertexFetch>(&fetch,1),{r.version});
        std::array roots{st,binding,constants,vertices,targets};auto lease=registry.lease(roots);
        for(unsigned draw=0;draw<4;++draw) {
            c::RingSlot p{};p.draw.header={frame,++sequence,c::PacketKind::draw};p.draw.state_id={Registry::id(st)};p.draw.bindings_id={Registry::id(binding)};p.draw.constants_id={Registry::id(constants)};p.draw.vertex_set_id={Registry::id(vertices)};p.draw.target_set_id={Registry::id(targets)};
            consumer.consume(p,*lease);
        }
        c::RingSlot end{};end.end_frame.header={frame,++sequence,c::PacketKind::end_frame};end.end_frame.frame_info_id={Registry::id(info)};end.end_frame.final_image={Registry::id(r.version)};
        std::array end_roots{info,r.version};auto end_lease=registry.lease(end_roots);consumer.consume(end,*end_lease);
        previous=std::move(lease);
        std::array persistent{st,binding,constants,targets,info,r.version};registry.end_frame(persistent);
        if(frame==512){flat_bytes=registry.live_bytes();flat_blocks=registry.live_blocks();}
        if(frame>512)check(registry.live_bytes()==flat_bytes && registry.live_blocks()==flat_blocks,"20,000 frames keep a flat live registry after warmup");
    }
    check(consumer.take_unclassified()==2 && consumer.take_unclassified()==0,"repeated draws count the unknown resource and state once per reporting interval");
    previous.reset();r={};st.reset();binding.reset();constants.reset();targets.reset();info.reset();
    registry.end_frame({});
    check(registry.live_bytes()==0 && registry.live_blocks()==0,"all storage is reclaimed when roots/leases retire");
}
void memory_lifetimes() {
    GuestMemory memory;const auto address=memory.allocate_physical(4096);const auto first=memory.physical_lifetime(address+20,4);
    GuestMemory::PhysicalLifetime missing{};
    check(!memory.try_physical_lifetime(0x1234,64,missing) && !missing.generation,"missing physical lifetime is a nonthrowing result");
    check(!memory.try_physical_lifetime(UINT32_MAX,2,missing),"nonthrowing lookup rejects wrapped ranges");
    check(first.address==address && first.size==4096 && first.generation,"range uses owning allocation generation");
    rejects([&]{memory.physical_lifetime(address+4095,2);});
    check(memory.free_physical(address),"free allocation");rejects([&]{memory.physical_lifetime(address,1);});
    check(memory.allocate_physical(4096)==address,"same-address physical reuse fixture");
    check(memory.physical_lifetime(address,1).generation>first.generation,"allocation generation is monotonic");
}
void write_generations() {
    GuestMemory memory;memory.commit(0x1000,12288);
    GuestMemory::CaptureStamp watched,other;
    check(memory.capture_changed(watched,0x1ffc,8),"first observation registers both pages");
    check(!memory.capture_changed(watched,0x1ffc,8),"unchanged ranges reuse generations");
    memory.capture_changed(other,0x3100,16);
    std::array<std::byte,8> bytes{};memory.write(0x1ffc,bytes.data(),bytes.size());
    memory.capture_end_frame();
    check(memory.capture_changed(watched,0x1ffc,8) && !memory.capture_changed(other,0x3100,16),"bulk writes dirty intersecting pages and preserve other pages");
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_MUTEX
    memory.store_scalar<uint64_t>(0x1ffc,17);
    memory.capture_end_frame();
    check(memory.capture_changed(watched,0x1ffc,8),"cross-page scalar store advances generations");
    memory.store_scalar<uint32_t>(0x2000,19);
    memory.capture_end_frame();
    check(memory.capture_changed(watched,0x1ffc,8),"inline scalar store advances generations");
#endif
    ReservationTable::Token token;memory.load_reserved(0x2000,4,token);
    check(memory.store_conditional(0x2000,23,4,token),"successful conditional store");memory.capture_end_frame();
    check(memory.capture_changed(watched,0x1ffc,8),"frame poll publishes the successful conditional store");
    check(!memory.store_conditional(0x2000,29,4,token) && !memory.capture_changed(watched,0x1ffc,8),"failed conditional store leaves generations unchanged");
    memory.capture_end_frame();
    // Direct-base stores have no capture hooks; overlapping observers share reset epochs.
    GuestMemory::CaptureStamp overlap;memory.capture_changed(overlap,0x2008,4);
    memory.base()[0x1fff]=0x72;memory.base()[0x2008]=0x71;
    check(memory.capture_end_frame()==2,"dirty pages count distinct pages at the frame boundary");
    check(memory.capture_changed(watched,0x1ffc,8) && memory.capture_changed(overlap,0x2008,4),"one observer cannot consume another observer's write watch");
    check(!memory.capture_end_frame(),"frame boundary resets dirty page reporting");
    const auto queries=memory.capture_watch_queries();
    for(unsigned draw=0;draw<200;++draw)memory.capture_changed(watched,0x1ffc,8);
    check(memory.capture_watch_queries()==queries,"stamp checks only read the frame's page table");
    const auto address=memory.allocate_physical(4096);GuestMemory::CaptureStamp physical;
    memory.capture_changed(physical,address,4096,true);const auto mapping=memory.mapping_generation();
    check(memory.free_physical(address) && memory.mapping_generation()>mapping,"free invalidates negative/positive lifetime caches");
    check(memory.allocate_physical(4096)==address && memory.capture_changed(physical,address,4096,true),"same-address reuse dirties prior observations");
    memory.capture_end_frame();
    // A batched reset retains untracked gap writes in the page table until they are observed.
    memory.commit(0x100000,4096);memory.base()[0x100000]=0x63;
    memory.base()[address]=0x64;
    memory.capture_poll();
    check(memory.capture_changed(physical,address,4096,true),"a segment poll publishes a direct overwrite without per-store hooks");
    GuestMemory::CaptureStamp later;memory.capture_changed(later,0x100000,1);
    GuestMemory::CaptureStamp later_overlap;memory.capture_changed(later_overlap,0x100000,1);
    check(memory.capture_end_frame()==2,"tracked polling preserves dirty pages outside its queried ranges");
    check(memory.capture_changed(later,0x100000,1),"newly tracked dirty page advances its own observer");
    check(memory.capture_changed(later_overlap,0x100000,1),"promoted gap epochs reach every observer");
    check(!memory.capture_changed(later,0x100000,1) && !memory.capture_end_frame() &&
          !memory.capture_changed(later,0x100000,1),"promoted gap writes are published only once");
    memory.base()[0x100000]=0x65;
    check(memory.capture_end_frame()==1 && memory.capture_changed(later,0x100000,1) &&
          memory.capture_changed(later_overlap,0x100000,1),"later direct writes still advance both promoted observers");
}
void input_reuse() {
    GuestMemory memory;constexpr uint32_t device=0x71600000,surface=0x71700000,header=0x10000000;
    memory.commit(device,0x6000);memory.commit(surface,4096);memory.commit(header,4096);
    set(memory,device+0x35BC,1280);set(memory,device+0x35C0,720);
    const auto physical=memory.allocate_physical(4096);
    Capture capture(memory);
    for(bool vertex:{true,false}) {
        const auto source=header+(vertex?512:1024),object=header+(vertex?32:64);auto raw=capture_shader(vertex);
        memory.write(source,raw.data(),raw.size());capture.leave(capture.enter(vertex?0x824ED770:0x824ED588,0,{source}),object);
        set(memory,device+(vertex?12872:12868),object);
    }
    for(uint32_t slot=0;slot<96;++slot){set(memory,device+0x480+slot*8,(physical-0xE0000000u+0x1000)|3);set(memory,device+0x484+slot*8,64|2);}
    capture.leave(capture.enter(0x824F0F18,0,{64}),header);
    auto complete=[&](uint32_t offset,uint32_t length,uint8_t byte) {
        capture.lock(header,physical+offset,length);std::array<uint8_t,64> data;data.fill(byte);memory.write(physical+offset,data.data(),length);
        set(memory,header,0x100);auto unlock=capture.enter(0x824F0B68,0,{header});set(memory,header,0);capture.leave(unlock,0);
    };
    complete(0,64,0x41);capture.draw(device,4,0,3,0,false);
    auto first=capture.last_packet().draw;
    for(unsigned frame=0;frame<16;++frame) {
        const auto before=capture.registry().created_blocks();
        for(unsigned draw=0;draw<850;++draw){set(memory,device,draw);capture.draw(device,4,0,3,0,false);}
        const auto current=capture.last_packet().draw;
        check(capture.registry().created_blocks()==before,"850 unchanged draws allocate zero input/output blocks with no bound targets");
        check(current.state_id.value==first.state_id.value && current.constants_id.value==first.constants_id.value && current.bindings_id.value==first.bindings_id.value && current.vertex_set_id.value==first.vertex_set_id.value,"unchanged inputs keep IDs across frames");
        set(memory,device+0x3148,surface);capture.end_frame(device);set(memory,device+0x3148,0);
    }
    const auto before_constant=capture.registry().created_blocks();set(memory,device+1920,0x11223344);capture.draw(device,4,0,3,0,false);
    auto changed=capture.last_packet().draw;
    check(capture.registry().created_blocks()-before_constant==3,"one changed constant creates a 64-byte leaf, segmented group and ConstantBlock");
    check(changed.constants_id.value!=first.constants_id.value && changed.state_id.value==first.state_id.value && changed.vertex_set_id.value==first.vertex_set_id.value,"constant change leaves other inputs intact");
    const auto before_vertex=capture.registry().created_blocks();complete(16,4,0x42);capture.draw(device,4,0,3,0,false);
    auto vertex=capture.last_packet().draw;
    check(capture.registry().created_blocks()-before_vertex==5,"one partial vertex write creates a leaf, segmented blob, provenance, version and VertexSet");
    check(vertex.vertex_set_id.value!=first.vertex_set_id.value && vertex.constants_id.value==changed.constants_id.value && vertex.state_id.value==first.state_id.value,"vertex write changes only affected input definitions");
    std::array<std::byte,4> overwrite{};memory.write(physical+16,overwrite.data(),overwrite.size());capture.draw(device,4,0,3,0,false);
    check(capture.last_packet().draw.vertex_set_id.value!=vertex.vertex_set_id.value,"uncovered overwrite between draws cannot reuse stale content");
    const auto after_invalidation=capture.registry().created_blocks();capture.draw(device,4,0,3,0,false);
    check(capture.registry().created_blocks()==after_invalidation && !capture.consumer().replayable(),"uncovered content stays unknown and stable until a verified completion");
    // Completed raw observations reuse bytes and the annotated ConstantBlock on repeated traffic.
    std::array<uint64_t,8> args{device,UINT64_C(1)<<63,0x4000,header+2048};
    auto raw_draw=[&]{capture.leave(capture.enter(0x82508890,0,args),device);capture.draw(device,4,0,3,0,false);};
    raw_draw();const auto raw_blocks=capture.registry().created_blocks();raw_draw();
    check(capture.registry().created_blocks()==raw_blocks,"identical raw constants reuse owned bytes and definitions");
    for(uint32_t slot=0;slot<96;++slot)set(memory,device+0x480+slot*8,(physical+4096-0xE0000000u+0x1000)|3);
    capture.draw(device,4,0,3,0,false);const auto missed=capture.last_packet().draw;const auto miss_blocks=capture.registry().created_blocks();
    for(unsigned draw=0;draw<500;++draw)capture.draw(device,4,0,3,0,false);
    check(capture.registry().created_blocks()==miss_blocks && capture.last_packet().draw.vertex_set_id.value==missed.vertex_set_id.value,"negative physical lookups reuse one distinct unknown resource");
    check(memory.allocate_physical(4096)==physical+4096,"allocate the previously missing mapping in the same frame");capture.draw(device,4,0,3,0,false);
    check(capture.last_packet().draw.vertex_set_id.value!=missed.vertex_set_id.value,"mapping generation invalidates a cached miss before the next draw");
    capture.draw(device,4,0,4,0,false,header+2048,16);const auto up=capture.last_packet().draw;const auto up_blocks=capture.registry().created_blocks();
    for(unsigned draw=0;draw<500;++draw)capture.draw(device,4,0,4,0,false,header+2048,16);
    check(capture.registry().created_blocks()==up_blocks,"unchanged UP inputs reuse their owned immediate version");
    uint8_t byte=0x61;memory.write(header+2048,&byte,1);capture.draw(device,4,0,4,0,false,header+2048,16);
    check(capture.last_packet().draw.vertex_set_id.value!=up.vertex_set_id.value,"UP overwrite between draws publishes new owned bytes");
}
void recorder_equivalence() {
    const auto root=std::filesystem::temp_directory_path()/("s2-r1-equivalence-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    const auto header_path=root.string()+".header";auto h=header();
    {std::ofstream out(header_path,std::ios::binary);out.write(reinterpret_cast<const char*>(h.data()),h.size());}
    _putenv_s("CORE_S2_TRACE_HEADER",header_path.c_str());_putenv_s("CORE_S2_TRACE_FIRST","1");_putenv_s("CORE_S2_TRACE_FRAMES","2");
    auto sequence=[&]<class CapturePath>(const char* name) {
        const auto path=root.string()+name;_putenv_s("CORE_S2_TRACE",path.c_str());
        {
            GuestMemory memory;constexpr uint32_t device=0x71600000,header_address=0x10000000,surface=0x71700000;
            memory.commit(device,0x6000);memory.commit(header_address,4096);memory.commit(surface,4096);
            const auto address=memory.allocate_physical(8192);set(memory,header_address+24,address);set(memory,device+12612,header_address);set(memory,device+12616,surface);
            set(memory,device+13756,1280);set(memory,device+13760,720);
            CapturePath capture(memory);auto shader=capture_texture_shader();memory.write(header_address+512,shader.data(),shader.size());
            capture.leave(capture.enter(0x824ED770,0,{header_address+512}),header_address+32);set(memory,device+12872,header_address+32);
            constexpr uint32_t fetch=1152+16*24;
            set(memory,device+fetch,2|(1u<<22));set(memory,device+fetch+4,address|6);set(memory,device+fetch+8,7|(31u<<13));set(memory,device+fetch+20,1u<<9);
            capture.draw(device,4,0,3,0,false);
            set(memory,device+1920,0x11223344);set(memory,device+10564,0x55667788);
            memory.base()[device+1159]=0x71; // The verified fallback must catch an unmasked fetch change.
            std::memset(memory.base()+header_address+2048,0x42,64);capture.draw(device,6,0,4,0,false,header_address+2048,16);
            capture.lock(header_address,address+128,32);std::memset(memory.base()+address+128,0x61,32);
            set(memory,header_address,0x100);auto unlock=capture.enter(0x824F0B68,0,{header_address});set(memory,header_address,0);capture.leave(unlock,0);
            capture.draw(device,4,64,16,-7,true);capture.clear(device,0,0,1,0x12345678,0,0);capture.end_frame(device);
            for(unsigned i=0;i<16;++i)capture.callback(1,0x82223344,i);
            const auto reader=capture.enter(0x824F9758,0,{device});set(memory,device+1920+255*16,0xaabbccdd);capture.leave(reader,0);
            capture.leave(capture.enter(0x82508890,0,{device,UINT64_C(1)<<63,0x4000,header_address+2048}),0);
            capture.draw(device,4,0,3,0,false);capture.draw(device,4,0,3,0,false);
            set(memory,device+fetch+4,(address+4096)|6);capture.draw(device,4,0,3,0,false);
            capture.end_frame(device);
            check(!capture.failures(),"both paths capture the complete synthetic sequence");
            if constexpr(std::is_same_v<CapturePath,Capture>)check(!capture.decoder_guest_reads() && !capture.dirty_misses(),"recorder path is pure and complete");
        }
        return core::trace::read(path);
    };
    const auto old=sequence.operator()<ReferenceCapture>("-old.s2trace"),current=sequence.operator()<Capture>("-new.s2trace");
    const auto difference=core::trace::compare(old,current);
    if(!difference.empty())throw std::runtime_error("B4g reference/dirty recorder equivalence failed: "+difference+" traces="+root.string());
    std::filesystem::remove(root.string()+"-old.s2trace");std::filesystem::remove(root.string()+"-new.s2trace");
    _putenv_s("CORE_S2_TRACE","");_putenv_s("CORE_S2_TRACE_HEADER","");_putenv_s("CORE_S2_TRACE_FIRST","");_putenv_s("CORE_S2_TRACE_FRAMES","");std::filesystem::remove(header_path);
}
void capture(const std::filesystem::path& trace_path) {
    const auto header_path=trace_path.string()+".header";auto h=header();
    {std::ofstream out(header_path,std::ios::binary);out.write(reinterpret_cast<const char*>(h.data()),h.size());}
    _putenv_s("CORE_S2_TRACE",trace_path.string().c_str());_putenv_s("CORE_S2_TRACE_HEADER",header_path.c_str());
    _putenv_s("CORE_S2_TRACE_FIRST","2");_putenv_s("CORE_S2_TRACE_FRAMES","1");
    GuestMemory memory;constexpr uint32_t device=0x71600000,surface=0x71700000,depth=0x71701000;
    memory.commit(device,0x6000);memory.commit(surface,0x3000);memory.commit(0x10000000,0x1000);
    set(memory,device+0x3148,surface);set(memory,device+0x3158,depth);set(memory,device+0x35BC,1280);set(memory,device+0x35C0,720);
    const auto physical=memory.allocate_physical(4096);
    const uint8_t raster_mode=1;memory.write(device+0x2ABC,&raster_mode,1);
    Capture c(memory);c.site(0x824F6DC8,0x82223344);
    c.clear(device,0,0,0x3f,0x12345678,0x3fe0000000000001ull,0x9a);
    c.end_frame(device);
    // The selected frame bootstraps versions; it does not need the first frame's guest memory.
    c.clear(device,0,0,1,0xaabbccdd,0x3fe0000000000001ull,0x65);
    auto p=c.last_packet();check(p.clear.header.kind==c::PacketKind::clear && p.clear.header.logical_frame_id==2,"logical frame and clear operation retained");
    set(memory,device+0x778,(physical-0xE0000000u+0x1000)|3);set(memory,device+0x77C,4096|2);
    c.draw(device,6,0,4,0,false,0x10000000,16);
    p=c.last_packet();check(p.draw.primitive==6 && p.draw.vertex_count==4 && p.draw.header.flags==2,"UP operands");
    set(memory,surface+4,99); // Refcounts are raw evidence, not a new eDRAM/default content lifetime.
    std::vector<uint8_t> changed(64,0x42);memory.write(0x10000000,changed.data(),changed.size());set(memory,device+1920,0x11223344);set(memory,device+1920+255*16,0xa1b2c3d4);
    c.leave(c.enter(0x824EB758,0,{device}),device);c.draw(device,6,0,4,0,false,0x10000000,16);
    const uint32_t index_header=0x10000080;set(memory,index_header,0x80000000);set(memory,index_header+24,physical+128);set(memory,device+12612,index_header);
    c.draw(device,4,7,3,-19,true);p=c.last_packet();check(p.draw.base_vertex==-19 && p.draw.first_index==7 && p.draw.index_count==3 && p.draw.primitive==4,"all indexed operands");
    // Registration owns entry bytes even if the factory's source changes before return.
    for(bool vertex:{true,false}) {
        const uint32_t source=vertex?0x10000400:0x10000600,object=vertex?0x10000200:0x10000220;
        auto raw=capture_shader(vertex);memory.write(source,raw.data(),raw.size());auto call=c.enter(vertex?0x824ED770:0x824ED588,0x82223344,{source});
        std::fill(raw.begin(),raw.end(),0);memory.write(source,raw.data(),raw.size());c.leave(call,object);set(memory,device+(vertex?12872:12868),object);
    }
    for(uint32_t slot=0;slot<96;++slot){set(memory,device+0x480+slot*8,(physical-0xE0000000u+0x1000)|3);set(memory,device+0x484+slot*8,4096|2);}
    c.draw(device,6,0,4,0,false,0x10000000,16);
    const auto registered_blocks=c.registry().live_blocks();
    auto duplicate=capture_shader(true);memory.write(0x10000400,duplicate.data(),duplicate.size());
    c.leave(c.enter(0x824ED770,0,{0x10000400}),0x10000240);
    check(c.registry().live_blocks()==registered_blocks,"duplicate shader container reuses registration and owned blocks");
    // A raw source can differ from the ordinary shadow; preserve the selected group before retirement.
    std::array<uint64_t,8> raw_args{device,UINT64_C(1)<<63,0x4000,0x10000000};auto raw_call=c.enter(0x82508890,0x82223344,raw_args);c.leave(raw_call,device);
    set(memory,device+10556,8);
    c.draw(device,6,0,4,0,false,0x10000000,16);
    c.draw(device,6,0,0,0,false,0,0,true);
    // Complete a real writer, then overwrite and patch the same allocation.
    c.leave(c.enter(0x824F0F18,0,{64}),0x10000280);
    for(auto byte:{uint8_t(0x51),uint8_t(0x72)}) {
        c.lock(0x10000280,physical,64);std::vector<uint8_t> data(64,byte);memory.write(physical,data.data(),data.size());set(memory,0x10000280,0x100);
        auto unlock=c.enter(0x824F0B68,0x82223344,{0x10000280});set(memory,0x10000280,0);c.leave(unlock,0);
    }
    c.lock(0x10000280,physical,32);c.lock(0x10000280,physical+32,32);
    rejects([&]{c.lock(0x10000290,physical,16);});
    set(memory,0x10000280,0x100);auto nested=c.enter(0x824F0B68,0,{0x10000280});set(memory,0x10000280,0);c.leave(nested,0);
    // The dynamic writer finishes without standard Unlock and can wrap after completion.
    set(memory,0x10000300+24,physical);c.leave(c.enter(0x827FBF08,0,{0x10000300,64}),0);
    for(uint32_t offset:{0u,32u,0u}) {
        set(memory,0x10000380,physical+offset);set(memory,0x10000300,0x100);c.leave(c.enter(0x827FBF38,0,{0x10000380,32}),4096);
        rejects([&]{c.leave(c.enter(0x827FBF38,0,{0x10000380,32}),4096);});
        auto finish=c.enter(0x827FBFB8,0,{});set(memory,0x10000300,0);c.leave(finish,0);
    }
    // Raw Resolve operands retain signed high bits and both pointer-referenced payloads.
    const auto texture=0x100002a0u;set(memory,texture+28,2|(1u<<22));set(memory,texture+32,physical|6);set(memory,texture+36,7|(7u<<13));set(memory,texture+48,1u<<9);
    std::array<uint32_t,8> args{device,0,0,texture,0x80000000,0x89abcdef,0x76543210,0x100003cf};
    c.resolve(device,args,0x3fe0000000000001ull,0xdeadbeef,0x10000300);
    const auto resolved=c.last_packet().resolve;
    rejects([&]{c.enter(0x824F1C08,0,{texture,0,0,0,0,0,physical,64});c.registry();});
    check(c.registry().find(resolved.recipe_id.value) && c.last_packet().resolve.header.sequence==resolved.header.sequence,"rejected readback is consumed once without publishing a packet");
    const uint32_t edram=0x71702000;set(memory,edram,0x80100004);set(memory,edram+24,64|(2u<<16));set(memory,edram+28,2|(1u<<16));set(memory,edram+36,(63u<<18)|(31u<<3));set(memory,edram+40,6);set(memory,edram+44,4*5120);set(memory,device+0x314C,edram);c.clear(device,0,0,2,0,0,0);
    check(c.last_packet().clear.header.kind==c::PacketKind::clear && c.last_packet().clear.header.sequence==resolved.header.sequence+1 && !c.failures() && !c.decoder_guest_reads(),"Clear after a caught readback rejection preserves packet order and decoder purity");
    std::vector<uint8_t> overwritten(64,0xee);memory.write(0x10000300,overwritten.data(),64);
    c.callback(7,0x829337A8,0x11223344);c.end_frame(device);
    auto decoded=core::trace::read(trace_path);check(decoded.frames().size()==1 && !decoded.replayable(),"selected actual capture has a complete, explicitly unverified frame");
    check(decoded.frames()[0].counts[1]==6 && decoded.frames()[0].counts[3]==1,"no skipped draw or Resolve in owned window");
    bool depth_seen=false,base_seen=false,raw_seen=false,callback_seen=false,texture_seen=false,surface_seen=false;
    std::map<uint64_t,std::vector<uint8_t>> blobs;std::vector<uint64_t> up_blobs,vs_constants;uint32_t color_resources=0;
    for(const auto& record:decoded.records()) {
        const auto& b=record.payload;
        if(record.kind==1 && core::trace::u32(b,8)==3 && core::trace::u32(b,40)==4)++color_resources;
        if(record.kind==1 && core::trace::u32(b,8)==1)blobs[core::trace::u64(b,0)]={b.begin()+core::trace::u32(b,40),b.end()};
        if(record.kind==1 && core::trace::u32(b,8)==9){auto at=core::trace::u32(b,32);vs_constants.push_back(core::trace::u64(b,at+16));}
        if(record.kind==1 && core::trace::u32(b,8)==10 && core::trace::u32(b,60)==16)up_blobs.push_back(core::trace::u64(b,64));
        if(record.kind==1 && core::trace::u32(b,8)==14 && !core::trace::u32(b,184)) {auto at=core::trace::u32(b,152);texture_seen|=core::trace::u32(b,88)==8 && core::trace::u32(b,92)==8 && core::trace::u32(b,at+36)==256 && core::trace::u32(b,at+16)==2048 && core::trace::u32(b,220)==1;}
        if(record.kind==1 && core::trace::u32(b,8)==16 && core::trace::u32(b,88)==edram)surface_seen|=!core::trace::u32(b,104) && core::trace::u32(b,56)==64 && core::trace::u32(b,60)==32 && core::trace::u32(b,68)==4 && core::trace::u32(b,76)==1 && core::trace::u32(b,116)==1;
        if(record.kind==2 && core::trace::u32(b,16)==1 && int32_t(core::trace::u32(b,100))==-19)base_seen=true;
        if(record.kind==1 && core::trace::u32(b,8)==17)depth_seen|=core::trace::u64(b,128)==0x3fe0000000000001ull && core::trace::u32(b,124)==1;
        if(record.kind==1 && core::trace::u32(b,8)==9)raw_seen|=core::trace::u32(b,52)!=0;
        if(record.kind==1 && core::trace::u32(b,8)==19 && core::trace::u32(b,124)==1) {auto at=core::trace::u32(b,120);callback_seen|=core::trace::u32(b,at)==7 && core::trace::u32(b,at+8)==0x11223344;}
    }
    check(up_blobs.size()>=2 && blobs.at(up_blobs[0])[0]==0 && blobs.at(up_blobs[1])[0]==0x42,"UP same-address overwrite retains independent owned bytes");
    check(vs_constants.size()>=2 && blobs.at(vs_constants[0])[0]==0 && blobs.at(vs_constants[1])[0]==0x11 && blobs.at(vs_constants[1])[255*16]==0xa1,"constants and high palette slots retain A and B independently");
    check(color_resources==2,"header refcount changes do not invent a new target content lifetime");
    check(texture_seen && surface_seen,"classified linear texture row and original eDRAM surface/MSAA decoding");
    check(depth_seen && base_seen && raw_seen && callback_seen,"operands, raw producer bytes and callback type survive serialization");
    _putenv_s("CORE_S2_TRACE","");_putenv_s("CORE_S2_TRACE_HEADER","");_putenv_s("CORE_S2_TRACE_FIRST","");_putenv_s("CORE_S2_TRACE_FRAMES","");
    std::filesystem::remove(trace_path);std::filesystem::remove(header_path);
}
}
int main(int argc,char** argv) try {
    capture_recorder_fixture();capture_recorder_retention_fixture();
    capture_probe_fixture();capture_thread_fixture();capture_hot_path_fixture();
    recorder_equivalence();
    ownership();frame_definitions();segmentation_and_reclamation();memory_lifetimes();write_generations();input_reuse();texture_page_reuse();
    capture(std::filesystem::temp_directory_path()/("s2-capture-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+".s2trace"));
    // A minimal writer fixture also validates rebased windows with no guest available.
    Registry registry;auto r=registry.create(0x71700000,64,1,c::ResourceKind::color_surface);
    c::FrameInfo f{};f.extent_epoch=1;f.guest=f.internal=f.window={1280,720,1,1};f.timing_policy=1;f.simulation_rate_num=f.presentation_rate_num=60;f.simulation_rate_den=f.presentation_rate_den=1;f.color_space=1;
    auto info=registry.add(c::BlockKind::frame_info,f);c::RingSlot p{};p.end_frame.header={12,900,c::PacketKind::end_frame,0,0x824E65A0,0x82223344};p.end_frame.frame_info_id={Registry::id(info)};p.end_frame.final_image={Registry::id(r.version)};p.end_frame.capture_batch_id={1};
    Writer writer(header(),12,1);std::array roots{info,r.version};writer.packet(p,roots);auto encoded=writer.finish();auto decoded=core::trace::decode(encoded);
    check(decoded.frames().size()==1 && decoded.frames()[0].id==1 && !decoded.replayable(),"unclassified initial version is inspectable, not replayable");
    check(core::trace::encode(decoded)==encoded,"diagnostic writer exact wire round trip");
    auto verified=verified_trace();
    if(argc==2) {
        std::filesystem::create_directories(argv[1]);
        for(auto [name,bytes]:{std::pair{"unclassified.s2trace",encoded},std::pair{"verified.s2trace",verified}}) {
            std::ofstream out(std::filesystem::path(argv[1])/name,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());check(bool(out),"owned trace fixture write");
        }
    }
    std::cout<<"S2 capture ownership and writer tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
