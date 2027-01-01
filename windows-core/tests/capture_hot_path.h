// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/capture.h"
#include "capture_dirty.h"
#include "shaders/container.h"
#include <Windows.h>

inline void capture_registry_retention_fixture() {
    using namespace core::capture;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    Registry registry(2u<<20);std::vector<BlockPtr> persistent;
    std::array<core::m6::LeasePtr,4> delayed;
    std::array<std::byte,8192> garbage{};std::array<std::byte,16> data{};
    uint64_t flat_bytes=0,flat_blocks=0;
    for(uint32_t frame=1;frame<=20000;++frame) {
        registry.blob(garbage);
        if(frame<=256)persistent.push_back(registry.blob(data));
        data.fill(std::byte(frame&255));auto current=registry.blob(data);
        std::array roots{current,persistent[(frame-1)%persistent.size()]};
        const auto& lease=registry.synchronous_lease(roots);
#if CORE_CAPTURE_MODE >= 2
        const auto imported=registry.definitions_imported;
#endif
        for(unsigned draw=0;draw<850;++draw)registry.synchronous_lease(roots);
#if CORE_CAPTURE_MODE >= 2
        check(registry.definitions_imported==imported,"850 repeated draws import no definitions");
#endif
        delayed[frame%delayed.size()]=registry.lease(roots);
        check(lease.block(Registry::id(current),c::BlockKind::byte_blob).back()==data.back(),"retained lease creation must not disturb active frame definitions");
        persistent.push_back(current);registry.end_frame(persistent);persistent.pop_back();
        check(registry.live_bytes()==registry.live_block_bytes(),"small persistent roots must never pin dead arena siblings");
        if(frame==512){flat_bytes=registry.live_bytes();flat_blocks=registry.live_blocks();}
        if(frame>512)check(registry.live_bytes()==flat_bytes && registry.live_blocks()==flat_blocks,"20,000 frames with transient allocations and delayed leases stay exactly flat");
    }
    delayed={};registry.end_frame({});
    check(!registry.live_bytes() && !registry.live_blocks(),"all registry storage retires after the last retained lease");
}

inline void capture_dirty_ranges_fixture() {
    using namespace core::capture;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
    memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
    auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
    set(device+0x35BC,1280);set(device+0x35C0,720);
    const auto address=memory.allocate_physical(4096);set(header+24,address);set(device+12612,header);
    Capture capture(memory);
    capture.draw(device,4,0,8,0,true); // Claim the owner before the writer.
    auto unlock=[&]{set(header,0x100);auto call=capture.enter(0x824F0B68,0,{header});set(header,0);capture.leave(call,0);};
    capture.lock(header,address,4096);std::memset(memory.base()+address,0,4096);unlock();
    capture.draw(device,4,0,8,0,true);
    auto index=capture.registry().find(capture.last_packet().draw.index_binding_id.value);
    c::IndexBinding binding;std::memcpy(&binding,index->bytes.data(),sizeof(binding));
    auto block=capture.registry().find(binding.version.value);c::ResourceVersion old;std::memcpy(&old,block->bytes.data(),sizeof(old));
    std::array roots{block};auto retained=capture.registry().lease(roots);
    memory.base()[address+10]=0x51;memory.base()[address+100]=0x62;
    set(device+0x3148,surface);capture.end_frame(device);set(device+0x3148,0);
    const auto queries=memory.capture_watch_queries();
    capture.draw(device,4,48,8,0,true); // Consume the middle of the dirty page first.
#if CORE_CAPTURE_MODE == 2
    check(capture.resource_compare_bytes()==16,"a dirty page compares only the middle consumed index span");
#endif
    const auto middle=capture.last_packet().draw.index_binding_id.value;
    capture.draw(device,4,0,8,0,true);
#if CORE_CAPTURE_MODE == 2
    check(capture.resource_compare_bytes()==32,"unconsumed dirty bytes on the same page survive the first draw");
#endif
    const auto first=capture.last_packet().draw.index_binding_id.value;
    check(first!=middle,"a second dirty span publishes its own version");
    capture.draw(device,4,4,16,0,true); // [8,40) overlaps the already consumed [0,16).
#if CORE_CAPTURE_MODE == 2
    check(capture.resource_compare_bytes()==56,"overlapping fetches compare only their previously unconsumed dirty bytes");
#endif
#if CORE_CAPTURE_MODE != 3
    DWORD protection=0,ignored=0;
    check(VirtualProtect(memory.base()+address,4096,PAGE_NOACCESS,&protection)!=0,"protect clean resource bytes");
    for(unsigned draw=0;draw<200;++draw)capture.draw(device,4,4,16,0,true);
    check(VirtualProtect(memory.base()+address,4096,protection,&ignored)!=0,"restore clean resource bytes");
#if CORE_CAPTURE_MODE == 2
    check(capture.resource_compare_bytes()==56,"clean draws must compare zero resource bytes");
#endif
#endif
    check(memory.capture_watch_queries()==queries,"dirty or clean draws never poll write watch");
    const auto before=capture.last_packet().draw.index_binding_id.value;
    capture.lock(header,address+8,32);memory.base()[address+20]=0x73;unlock();
    capture.draw(device,4,4,16,0,true);
    check(capture.last_packet().draw.index_binding_id.value!=before,"a synchronized partial writer publishes a new consumed version");
#if CORE_CAPTURE_MODE == 2
    check(capture.resource_compare_bytes()==56,"a completed writer's clean bytes need no draw comparison");
#endif
    const auto bytes=retained->block(old.bytes.value,c::BlockKind::byte_blob);
    check(bytes[sizeof(c::ByteBlob)+10]==std::byte{0} && bytes[sizeof(c::ByteBlob)+20]==std::byte{0} && bytes[sizeof(c::ByteBlob)+100]==std::byte{0},"dirty-span updates and writer completions preserve the retained version");
#if CORE_CAPTURE_MODE == 3
    check(capture.contract_violations()==0,"polled changes and completed writers satisfy the contract");
    capture.site(0x824F56E8,0);memory.base()[address+20]=0x74;
    capture.draw(device,4,4,16,0,true);
    check(capture.contract_violations()==1,"diagnostic detects an injected unhooked clean-range write");
    capture.draw(device,4,4,16,0,true);
    check(capture.contract_violations()==1,"diagnostic records one violation and owns the corrected bytes");
#endif
    constexpr uint32_t texture=header+128;
    set(texture+28,2|(1u<<22));set(texture+32,address|6);set(texture+36,7|(7u<<13));set(texture+48,1u<<9);
    set(device+0x3148,surface);capture.resolve(device,{device,0,0,texture},0,0,0);set(device+0x3148,0);
    capture.draw(device,4,4,16,0,true);
    index=capture.registry().find(capture.last_packet().draw.index_binding_id.value);std::memcpy(&binding,index->bytes.data(),sizeof(binding));
    c::ResourceVersion resolved;std::memcpy(&resolved,capture.registry().find(binding.version.value)->bytes.data(),sizeof(resolved));
    check(resolved.origin==c::ContentOrigin::gpu_resolve,"Resolve publishes its output to every physical alias before clean reuse");
    check(!capture.failures(),"dirty-range and verification observations must not fail capture");
}

inline std::vector<uint8_t> capture_shader(bool vertex) {
    std::vector<uint8_t> b(vertex?196:184);auto word=[&](size_t at,uint32_t n){sfr::shaders::store_be32(b,at,n);};
    word(0,vertex?0x102a1101:0x102a1100);word(4,160);word(8,vertex?36:24);word(16,80);word(24,36);
    word(40,vertex?36:24);word(64,1);word(80,32);word(84,28);word(88,28);word(160,vertex?0x12001:0x1001);word(164,0x2000);
    if(vertex){word(72,1);word(172,31u<<20);word(176,(57u<<16)|0xa88);word(180,3);word(184,0xf803e);word(192,0xe0000000);}
    else{word(172,0xf8000);word(180,0xe0000000);}return b;
}
inline std::vector<uint8_t> capture_texture_shader() {
    // The vertex tf16/setTexLOD fixture from shaders/shader_test.cpp; reflection only, no DXC.
    std::vector<uint8_t> bytes(560);auto set=[&](size_t at,uint32_t v){sfr::shaders::store_be32(bytes,at,v);};
    set(0,0x102a1101);set(4,512);set(8,48);set(16,128);set(24,36);set(40,48);
    set(128,160);set(132,28);set(136,28);set(144,2);set(148,32);
    for(uint32_t i=0;i<2;++i) {
        auto at=164+20*i;set(at,80+16*i);set(at+4,(2u<<16)|(i?8:0));set(at+8,(i?4u:1u)<<16);set(at+12,120);
        const std::string_view name=i?"array":"single";std::copy(name.begin(),name.end(),bytes.begin()+212+16*i);
    }
    set(168,3u<<16);set(176,120);set(512,0x53001);set(516,0x2000);
    const uint32_t instructions[]={0xfc080018,0x8f1fffff,0x80000000,0x11084001,0xaf1ff688,0x80004000,0xc80f803e,0,0xe0000000};
    for(size_t i=0;i<std::size(instructions);++i)set(524+i*4,instructions[i]);
    return bytes;
}

// Shared by production, cost and diagnostic: a real reflected binding/range on every draw.
inline void capture_hot_path_fixture() {
    using namespace core::capture;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    capture_registry_retention_fixture();capture_dirty_ranges_fixture();
    for(bool texture:{true,false}) {
        GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
        memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
        set(device+0x35BC,1280);set(device+0x35C0,720);
        const auto address=memory.allocate_physical(8192);
        Capture capture(memory);auto shader=texture?capture_texture_shader():capture_shader(true);
        auto end_frame=[&]{set(device+0x3148,surface);capture.end_frame(device);set(device+0x3148,0);};
        constexpr uint32_t shader_address=0x90000200;memory.commit(shader_address,4096);memory.write(shader_address,shader.data(),shader.size());
        const auto factory=capture.enter(0x824ED770,0,{UINT64_C(0xFFFFFFFF00000000)|shader_address});
        check(factory.shader==shader,"shader entry uses the 32-bit guest pointer even when its PPC register is sign-extended");
        capture.leave(factory,header+32);set(device+12872,header+32);
        if(texture) {
            constexpr uint32_t fetch=0x480+16*24;
            set(device+fetch,2|(1u<<22));set(device+fetch+4,address|6);
            set(device+fetch+8,7|(31u<<13));set(device+fetch+20,1u<<9);
        } else {
            for(uint32_t slot=0;slot<96;++slot){set(device+0x480+slot*8,(address-0xE0000000u+0x1000)|3);set(device+0x484+slot*8,64|2);}
        }
        capture.draw(device,4,0,3,0,false);
        auto first=capture.last_packet().draw;
        if(texture) {
            c::BindingBlock b;std::memcpy(&b,capture.registry().find(first.bindings_id.value)->bytes.data(),sizeof(b));
            check(b.textures.count!=0,"syscall fixture must bind a reflected texture");
        } else {
            c::VertexSet v;std::memcpy(&v,capture.registry().find(first.vertex_set_id.value)->bytes.data(),sizeof(v));
            check(v.fetches.count!=0,"syscall fixture must consume a reflected vertex range");
        }
        end_frame();
        const auto queries=memory.capture_watch_queries();
        capture.draw(device,4,0,3,0,false);const auto blocks=capture.registry().created_blocks();
        for(unsigned draw=1;draw<200;++draw) {
            capture.leave(capture.enter(0x824EB758,0,{device}),0);
            capture.draw(device,4,0,3,0,false);
        }
        check(!capture.failures() && capture.registry().created_blocks()==blocks,"200 unchanged draws must reuse definitions");
        check(memory.capture_watch_queries()==queries,"200 unchanged draws must make zero memory tracking syscalls");
        end_frame();
        check(memory.capture_watch_queries()==queries+1,"one write-watch syscall at the frame boundary");
        check(!memory.capture_writer_queries(),"draw-only frames have no writer queries");
        // UP and raw-source observations also compare bytes without querying the OS.
        auto up_draw=[&]{capture.leave(capture.enter(0x82508890,0,{device,UINT64_C(1)<<63,0x4000,header+2048}),0);capture.draw(device,4,0,4,0,false,header+2048,16);};
        up_draw();const auto up_blocks=capture.registry().created_blocks(),up_queries=memory.capture_watch_queries();
        for(unsigned draw=0;draw<200;++draw)up_draw();
        check(capture.registry().created_blocks()==up_blocks && memory.capture_watch_queries()==up_queries,"unchanged UP/raw inputs must allocate no blocks or memory tracking syscalls");
        memory.base()[header+2048]=0x72;up_draw();
        check(capture.registry().created_blocks()>up_blocks && !capture.failures(),"UP/raw comparisons must still detect direct stores");
        end_frame();
    }
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
        memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
        const auto address=memory.allocate_physical(8u<<20);
        set(header+24,address);set(device+12612,header);set(device+0x3148,surface);
        set(device+0x35BC,1280);set(device+0x35C0,720);
        Capture capture(memory);
        capture.draw(device,4,0,16,0,true);capture.draw(device,4,8192,16,0,true);
        const auto original_index=capture.last_packet().draw.index_binding_id.value;
        auto index=capture.registry().find(original_index);std::array roots{index};auto retained=capture.registry().lease(roots);
        const auto queries=memory.capture_watch_queries(),pages=memory.capture_watch_pages();
        capture.end_frame(device);
        check(!capture.failures() && memory.capture_watch_queries()==queries+1,"disjoint observed spans in one allocation use one frame query");
        check(memory.capture_watch_pages()==pages+5,"allocation batching covers observed span bounds, never unused eight-MiB capacity");
        check(!memory.capture_writer_queries(),"allocation batching issues no writer or draw query");
        check(memory.free_physical(address) && memory.allocate_physical(8u<<20)==address,"resource cache reuse fixture keeps the same guest address");
        memory.base()[address]=0x57;capture.draw(device,4,0,16,0,true);
        check(!capture.failures() && capture.last_packet().draw.index_binding_id.value!=original_index,"mapping changes invalidate cached Resource pointers before same-address reuse");
        capture.end_frame(device);
        check(retained->block(original_index,c::BlockKind::index_binding).size()==sizeof(c::IndexBinding),"retained definitions survive resource-cache invalidation and collection");
    }
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000,length=32768;
        memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
        set(device+0x3148,surface);set(device+0x35BC,1280);set(device+0x35C0,720);
        const auto address=memory.allocate_physical(length);set(header+24,address);set(device+12612,header);
        Capture capture(memory);capture.leave(capture.enter(0x824F0FF0,0,{length}),header);
        capture.draw(device,4,0,length/2,0,true);
        auto ix=capture.registry().find(capture.last_packet().draw.index_binding_id.value);c::IndexBinding binding;std::memcpy(&binding,ix->bytes.data(),sizeof(binding));
        auto version=capture.registry().find(binding.version.value);c::ResourceVersion old;std::memcpy(&old,version->bytes.data(),sizeof(old));
        std::array roots{version};auto retained=capture.registry().lease(roots);capture.end_frame(device);
        auto update=[&] {
            capture.lock(header,address,length);memory.base()[address+4096+17]=0x63;
            set(header,0x100);auto unlock=capture.enter(0x824F0B68,0,{header});set(header,0);capture.leave(unlock,0);
        };
        const auto before=capture.registry().created_blocks(),writer_queries=memory.capture_writer_queries();update();
        check(memory.capture_writer_queries()==writer_queries,"full-allocation Unlock never polls write watch");
        check(capture.registry().created_blocks()==before+3,"full-allocation Unlock copies its completed span and decoder publishes one version");
#if CORE_CAPTURE_MODE >= 2
        check(capture.registry().largest_copy==length,"full-allocation Unlock owns its completed span");
#endif
        const auto changed=capture.registry().created_blocks();update();
        check(capture.registry().created_blocks()==changed,"same-value full Unlock creates no content version");
        check(retained->block(old.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+4096+17]==std::byte{0},"partial Unlock preserves the retained pre-write bytes");
        capture.end_frame(device);check(!capture.failures(),"partial full-allocation Unlock must not fail");
    }
    // An eight-MiB ring starts unknown; completed spans and consumed packets fit a small pool.
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
        memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
        set(device+0x3148,surface);set(device+0x35BC,1280);set(device+0x35C0,720);
        const auto address=memory.allocate_physical(8u<<20);set(header+24,address);set(header+128,address);set(device+12612,header);
        Capture capture(memory);capture.registry()=Registry(256u<<10);
        capture.leave(capture.enter(0x827FBF08,0,{header,8u<<20}),0);
        check(!capture.failures() && capture.registry().live_blob_bytes()==0,"ring registration must not copy its eight-MiB capacity");
        for(unsigned update=0;update<1200;++update) {
            set(header,0x100);capture.leave(capture.enter(0x827FBF38,0,{header+128,32}),0);
            std::memset(memory.base()+address,int(update&255),32);
#if CORE_CAPTURE_MODE >= 2
            const auto copied=capture.registry().copy_bytes;
#endif
            auto finish=capture.enter(0x827FBFB8,0,{});set(header,0);capture.leave(finish,0);
#if CORE_CAPTURE_MODE >= 2
            check(capture.registry().copy_bytes-copied<=4096,"partial ring completion never copies the eight-MiB capacity");
#endif
            capture.draw(device,4,0,16,0,true);
            check(!capture.failures(),"consumed packet definitions must retire before the pool fills within a frame");
        }
        check(capture.last_packet().draw.header.sequence==1200,"pressure reclamation must capture every draw without changing packet order");
        capture.end_frame(device);
        check(!capture.failures() && capture.registry().live_blob_bytes()<16384,"partial ring updates retain only their owned span and small draw inputs");
    }
    // A first index fetch owns its small span; retained wire materialization can be larger.
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
        memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,device,address);};
        set(device+0x3148,surface);set(device+0x35BC,1280);set(device+0x35C0,720);
        const auto address=memory.allocate_physical(8u<<20);set(header+24,address+4096);set(device+12612,header);
        Capture capture(memory);capture.registry()=Registry(16u<<20);
        capture.draw(device,4,0,16,0,true);
        check(capture.registry().live_blob_bytes()<16384,"first index fetch copies only its consumed span");
        auto index=capture.registry().find(capture.last_packet().draw.index_binding_id.value);
        c::IndexBinding binding;std::memcpy(&binding,index->bytes.data(),sizeof(binding));
        auto block=capture.registry().find(binding.version.value);
        c::ResourceVersion version;std::memcpy(&version,block->bytes.data(),sizeof(version));
        check(version.origin==c::ContentOrigin::unclassified && version.initialized_ranges.count==1,"first fetch leaves unused allocation bytes unknown");
        const auto first_index=Registry::id(index);
        std::array roots{block};auto retained=capture.registry().lease(roots);
        memory.base()[address+4096]=0x62;capture.draw(device,4,0,16,0,true);
#if CORE_CAPTURE_MODE == 3
        check(capture.last_packet().draw.index_binding_id.value!=Registry::id(index) && capture.contract_violations()==1,"diagnostic detects an intervening unhooked overwrite of a partial first-use baseline");
#else
        check(capture.last_packet().draw.index_binding_id.value==Registry::id(index),"clean production ranges reuse the first-use baseline until a writer or frame boundary");
#endif
        check(retained->block(version.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+4096]==std::byte{0},"partial first-use retained bytes survive an overwrite");
        const auto pages=memory.capture_watch_pages();capture.end_frame(device);
        check(memory.capture_watch_pages()-pages==1,"frame watch queries the consumed page, never eight-MiB allocation capacity");
        capture.draw(device,4,0,16,0,true);
        check(capture.last_packet().draw.index_binding_id.value!=first_index,"the frame poll publishes the between-frame overwrite");
        check(!capture.failures() && capture.registry().live_blob_bytes()<16384,"first fetch never owns the eight-MiB allocation capacity");
#if CORE_CAPTURE_MODE == 3
        set(header+24,address+8192);capture.draw(device,4,0,16,0,true);
        check(capture.contract_violations()==1,"first use of an unknown exterior span establishes a verification baseline");
        memory.base()[address+8192]=0x73;capture.draw(device,4,0,16,0,true);
        check(capture.contract_violations()==2,"diagnostic also detects unhooked writes to previously unknown exterior bytes");
#endif
    }
}
