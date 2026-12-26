// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/recorder.h"
#include "live/state.h"
#include "shaders/container.h"
#include <string_view>
#include <thread>

namespace c=core::capture;
using core::live::require;
struct Sink:core::GraphicsBackend {
    std::vector<c::Command> commands;
    std::vector<std::byte> bytes;
    double ms=-1;
    core::live::TextureReader reader;
    core::live::TextureWriter writer;
    unsigned readbacks=0;
    std::vector<uint32_t> calibs,gpnexts;
    bool skip_next=false,racing=false,running=false,paused=false;
    bool race_skip_next() const override {return skip_next;}
    void frame_racing(bool r,bool p,bool held) override {racing=r;running=p;paused=held;}
    void pso_calib(uint32_t id) override {calibs.push_back(id);}
    void pso_gpnext(uint32_t id) override {gpnexts.push_back(id);}
    void texture_reader(core::live::TextureReader value) override {reader=std::move(value);}
    void texture_writer(core::live::TextureWriter value) override {writer=std::move(value);}
    void readback(uint32_t,uint32_t) override {++readbacks;}
    void create(uint32_t,uint32_t) override {}
    void present() override {}
    void record_stats(const core::live::Timing::Recording& stats) override {ms=stats.record_ms;}
    void record(std::span<const c::Command> batch,std::span<const std::byte> data) override {
        for(auto command:batch){command.offset+=uint32_t(bytes.size());commands.push_back(command);}
        bytes.insert(bytes.end(),data.begin(),data.end());
    }
};
static void on_thread(auto action) {
    std::exception_ptr error;
    std::thread thread([&]{try{action();}catch(...){error=std::current_exception();}});thread.join();
    if(error)std::rethrow_exception(error);
}
static void rejects(auto action,const char* why) {
    bool rejected=false;
    try{action();}catch(const std::runtime_error& e){require(std::string_view(e.what())==why,"wrong foreign producer error");rejected=true;}
    require(rejected,"second graphics producer must be rejected");
}
static void stream_burst() {
    c::Stream stream,part;std::vector<std::byte> bytes(c::Stream::capacity,std::byte{0x5A});
    stream.push(c::Op::bytes,1,0,bytes);part.push(c::Op::bytes,2,0,bytes);stream.append(part);
    const c::DeviceSlice slice{0,uint32_t(bytes.size()),c::Category::inputs};stream.device(3,bytes,{&slice,1});
    require(stream.data.size()==3*c::Stream::capacity && stream.commands.size()==3,"3x-capacity stream must grow across push, append and device");
    bytes.front()=bytes.back()=std::byte{};
    for(auto command:stream.commands){auto payload=stream.payload(command);
        require(payload.size()==c::Stream::capacity && payload.front()==std::byte{0x5A} && payload.back()==std::byte{0x5A},"grown stream must retain owned payloads and adjusted offsets");}
    stream.reset();require(stream.commands.empty() && stream.data.empty(),"grown stream reset");
}
static int run() {
    stream_burst();
    GuestMemory memory;Sink sink;core::live::Recorder recorder(memory,sink);
    constexpr uint32_t device=0x71600000,up=0x10000000,header=up+256;
    memory.commit(device,0x6000);memory.commit(up,4096);
    auto word=[&](uint32_t address,uint32_t n){n=__builtin_bswap32(n);memory.write(address,&n,4);};
    recorder.site(0x824F0F18,0);
    recorder.leave(recorder.enter(0x824F0F18,0,{4096}),header);
    const auto address=memory.allocate_physical(4096);
    word(address,0x12345678);
    const auto physical=core::live::physical_offset(address);auto texture=sink.reader(physical,4);
    require(core::live::be_word(texture,0)==0x12345678,"render-thread texture reader must translate the E view and retain BE bytes");
    const auto life=memory.physical_lifetime(address,4);sink.writer(physical,life.generation,texture);
    rejects([&]{sink.writer(physical,life.generation+1,texture);},"GPU readback has no live physical allocation");
    recorder.lock(header,address,4);word(header,0x100);word(address,0x01020304);
    const auto locks=sink.readbacks;recorder.lock(header,address,4);require(sink.readbacks==locks,"nested Lock must not overwrite active CPU writes with GPU bytes");
    auto setup_unlock=recorder.enter(0x824F0B68,0,{header});word(header,0);recorder.leave(setup_unlock,0);
    word(address,0x05060708);
    const auto burst_size=uint32_t(3*c::Stream::capacity),burst_address=memory.allocate_physical(burst_size),burst_header=header+64;
    word(burst_address,0x13579BDF);word(burst_address+burst_size-4,0x2468ACE0);
    recorder.lock(burst_header,burst_address,burst_size);word(burst_header,0x100);
    auto burst_unlock=recorder.enter(0x824F0B68,0,{burst_header});word(burst_header,0);recorder.leave(burst_unlock,0);
    word(burst_address,0);word(burst_address+burst_size-4,0);
    require(sink.commands.empty(),"setup resource observers/writers must not claim the producer or submit work");
    on_thread([&] {
        recorder.end_frame();
        require(!sink.commands.empty() && sink.ms>=0,"first Present on another thread must drain setup observers and report timing");
        bool setup_completed=false;
        for(auto command:sink.commands)if(command.type==c::Op::bytes && command.value && command.address==address)
            setup_completed=core::live::be_word(std::span(sink.bytes).subspan(command.offset,command.length),0)==0x01020304;
        require(setup_completed,"first Present must consume the setup writer's owned completion snapshot");
        bool burst_owned=false;
        for(auto command:sink.commands)if(command.type==c::Op::bytes && command.value && command.address==burst_address) {
            const auto payload=std::span(sink.bytes).subspan(command.offset,command.length);
            burst_owned=payload.size()==burst_size && core::live::be_word(payload,0)==0x13579BDF && core::live::be_word(payload,burst_size-4)==0x2468ACE0;
        }
        require(burst_owned,"3x-capacity loading writer must survive mailbox, drain and backend submission without borrowing guest bytes");
        require(memory.free_physical(burst_address),"release burst fixture allocation");
        std::array<std::byte,36> vertices;vertices.fill(std::byte{0xAB});memory.write(up,vertices.data(),vertices.size());
        recorder.draw(device,4,0,3,0,false,up,12,true);
        vertices.fill(std::byte{0xCD});memory.write(up,vertices.data(),vertices.size());
        bool owned=false;
        for(auto command:sink.commands)if(command.type==c::Op::bytes && command.address==up)owned=sink.bytes[command.offset]==std::byte{0xAB};
        require(owned,"UP bytes must be owned before guest mutation");
        // Valid fetch metadata beside an unsupported memory export: input planning must not emit HLSL.
        std::vector<uint8_t> shader(512+36);auto put=[&](size_t at,uint32_t v){sfr::shaders::store_be32(shader,at,v);};
        put(0,0x102a1101);put(4,512);put(8,36);put(16,128);put(24,36);put(40,36);put(64,1);
        put(128,160);put(132,28);put(136,28);put(148,32);
        put(512,0x12001);put(516,0x2000);put(524,(31u<<20)|(2u<<25));put(528,(57u<<16)|0xA88);put(532,3);
        put(536,0xC80F8020);put(544,0xE0000000);
        memory.write(up+512,shader.data(),shader.size());
        recorder.leave(recorder.enter(0x824ED770,0,{up+512}),0x8000);
        word(device+12872,0x8000);word(device+1152+95*8,uint32_t(uint64_t(address)-0xDFFFF000ull)|3);word(device+1156+95*8,4);
        word(address,0x11223344);const auto before=sink.commands.size();
        recorder.draw(device,4,0,1,0,false);
        bool planned=false;
        for(size_t i=before;i<sink.commands.size();++i) {
            auto command=sink.commands[i];if(command.type==c::Op::bytes && command.value && command.address==address)
                planned=core::live::be_word(std::span(sink.bytes).subspan(command.offset,command.length),0)==0x11223344;
        }
        require(planned,"fetch inputs must be recorded independently of shader translation readiness");
        word(device+12616,header+128);std::array<std::byte,48> surface{};surface[3]=std::byte{4};memory.write(header+128,surface.data(),surface.size());
        recorder.clear(device,0,0,1,0xFF112233,0,0);surface[3]=std::byte{9};memory.write(header+128,surface.data(),surface.size());
        bool surface_owned=false,clear_recorded=false;
        for(auto command:sink.commands) {
            if(command.type==c::Op::bytes && command.address==header+128)surface_owned=sink.bytes[command.offset+3]==std::byte{4};
            if(command.type==c::Op::clear)clear_recorded=true;
        }
        require(surface_owned && clear_recorded,"Clear must own target headers before guest mutation");word(device+12616,0);
        recorder.lock(header,address,4);word(header,0x100);word(address,0x12345678);
        on_thread([&] {
            rejects([&]{recorder.draw(device,4,0,3,0,false,up,12,true);},"live draw on foreign thread");
            rejects([&]{recorder.end_frame();},"live Present on foreign thread");
            for(auto pc:{0x827FBF08u,0x827FBF38u,0x827FBFB8u})
                rejects([&]{recorder.enter(pc,0,{});},"live ring observer on foreign thread");
            auto call=recorder.enter(0x824F0B68,0,{header});word(header,0);recorder.leave(call,0);
        });
        word(address,0x87654321);recorder.end_frame();
        bool completed=false;
        for(auto command:sink.commands)if(command.type==c::Op::bytes && command.value && command.address==address)
            completed=core::live::be_word(std::span(sink.bytes).subspan(command.offset,command.length),0)==0x12345678;
        require(completed,"foreign writer must snapshot before mailbox consumption");require(sink.ms>=0,"live record_ms must be reported");
        require(memory.free_physical(address),"release fixture physical allocation");
        // F4b: each Present reads the scene manager's pending race request once; garbage never reaches the backend.
        constexpr uint32_t manager=0x30000000;memory.commit(core::live::pso_calib_manager&~0xFFFu,4096);memory.commit(manager,0x3000);
        auto request=[&](uint32_t kind,uint8_t course,uint8_t variant) {
            word(manager+core::live::pso_calib_request,kind);
            memory.write(manager+core::live::pso_calib_course,&course,1);memory.write(manager+core::live::pso_calib_variant,&variant,1);
        };
        const auto present=[&](std::vector<uint32_t> expected,const char* why){recorder.end_frame();require(sink.calibs==expected,why);};
        present({},"no scene manager: no request");
        word(core::live::pso_calib_manager,manager);request(0,1,2);present({},"idle scene manager: no request");
        request(2,1,2);present({2},"race request course 1 d");present({2},"a pending request is reported once");
        request(2,4,1);present({2,9},"a changed request is reported");
        request(0,4,1);present({2,9},"consumed request");request(2,4,1);present({2,9,9},"the same course rearms after consumption");
        request(0,0,0);present({2,9,9},"cleared");
        for(auto [kind,course,variant]:{std::tuple{2u,1,0},{2u,0,2},{2u,9,2},{3u,1,2},{1u,1,2}}){request(kind,uint8_t(course),uint8_t(variant));present({2,9,9},"no proven course phase");}
        request(2,3,2);word(core::live::pso_calib_manager,manager+2);present({2,9,9},"unaligned scene manager");
        word(core::live::pso_calib_manager,0x5FFFF000);present({2,9,9},"uncommitted scene manager");
        word(core::live::pso_calib_manager,manager);present({2,9,9,6},"valid again");
        // B7: a Grand Prix race ending reports the next course once; other race kinds report nothing.
        constexpr uint32_t race=0x30004000,controller=0x30005000,pointer=0x83E52F8C;
        memory.commit(race,0x1000);memory.commit(controller,0x1000);
        const auto gpnext=[&](std::vector<uint32_t> expected,const char* why){recorder.end_frame();require(sink.gpnexts==expected,why);};
        word(pointer,0);gpnext({},"menus: nothing");
        word(pointer,race);gpnext({},"race without controller yet");
        word(race+80,controller);word(controller,core::live::pso_gp_vtable);word(controller+12,1);word(race+128,2);word(race+160,2);
        gpnext({},"GP race in progress");gpnext({},"GP race in progress again");
        word(pointer,0);gpnext({6},"GP course 2d ended: course 3d");gpnext({6},"reported once");
        word(pointer,race);word(controller,0x8219EB78);word(controller+12,4);gpnext({6},"Time Attack race");
        word(pointer,0);gpnext({6},"Time Attack end: nothing");
        word(pointer,race);word(controller,core::live::pso_gp_vtable);word(controller+12,1);word(race+128,8);gpnext({6},"GP course 8");
        word(pointer,0);gpnext({6},"after course 8: nothing");
        // Each Present reports the race word and the race proper.
        word(pointer,race);word(race+80,controller);word(controller+8,1);recorder.end_frame();require(sink.racing && !sink.running,"a course loading is not the race proper");
        word(controller+8,10);recorder.end_frame();require(sink.racing && sink.running,"the countdown is");
        word(controller+8,11);recorder.end_frame();require(sink.running,"racing is");
        word(controller+2088,race);std::byte held{1};memory.write(race+123,&held,1);recorder.end_frame();require(sink.racing && !sink.running && sink.paused,"pause retains presence but disables interpolation");
        held=std::byte{0};memory.write(race+123,&held,1);recorder.end_frame();require(sink.racing && sink.running && !sink.paused,"resume restores eligibility");
        word(controller+2088,0);word(controller+8,12);recorder.end_frame();require(sink.racing && !sink.running,"the results are not");
        require(!sink.paused,"the finish scene may blend");
        word(controller+8,14);word(controller+2088,race);recorder.end_frame();require(sink.racing && !sink.running && sink.paused,"the results ring is a menu");
        word(controller+2088,0);word(controller+8,12);
        word(pointer,0);recorder.end_frame();require(!sink.racing && !sink.running,"menus are not");
        // Race frame skipping: an undrawn update records no draw, clear or resolve; what it writes still reaches the renderer,
        // and the state it set arrives with the next drawn update's draw.
        const auto count=[&](size_t from,c::Op type){size_t n=0;for(size_t i=from;i<sink.commands.size();++i)n+=sink.commands[i].type==type;return n;};
        const auto device_range=[&](size_t from,uint32_t at,uint32_t value) {
            for(size_t i=from;i<sink.commands.size();++i) {
                const auto command=sink.commands[i];if(command.type!=c::Op::device || at<command.address || uint64_t(at)+4>uint64_t(command.address)+command.length)continue;
                if(core::live::be_word(std::span(sink.bytes).subspan(command.offset,command.length),at-command.address)==value)return true;
            }
            return false;
        };
        recorder.draw(device,4,0,3,0,false,up,12,true);recorder.end_frame();    // baseline: the device state is known to the renderer
        require(!recorder.skipping(),"nothing skipped yet");
        sink.skip_next=true;recorder.after_present();require(recorder.skipping(),"the backend's decision applies to the next update");
        sink.skip_next=false;
        const auto skip_start=sink.commands.size();
        const auto skip_address=memory.allocate_physical(4096),skip_header=header+256;word(skip_address,0x0A0B0C0D);
        word(device+12868,0x7777);                                              // a shader bound in the undrawn update
        recorder.layout(0x1234);recorder.draw(device,4,0,3,0,false,up,12,true); // its layout word must not reach a later draw
        word(device+12616,0);recorder.clear(device,0,0,1,0xFF00FF00,0,0);
        std::array<uint32_t,8> resolve{device,0,0,uint32_t(skip_address)};recorder.resolve(resolve,0,0,0);
        recorder.lock(skip_header,skip_address,4096);word(skip_header,0x100);word(skip_address,0x0E0F1011);
        {auto call=recorder.enter(0x824F0B68,0,{skip_header});word(skip_header,0);recorder.leave(call,0);}
        recorder.end_frame();sink.skip_next=false;recorder.after_present();
        require(count(skip_start,c::Op::draw)==0 && count(skip_start,c::Op::clear)==0 && count(skip_start,c::Op::resolve)==0,"an undrawn update hands over no draw, clear or resolve");
        bool written=false;for(size_t i=skip_start;i<sink.commands.size();++i) {
            const auto command=sink.commands[i];if(command.type==c::Op::bytes && command.value && command.address==skip_address)
                written=core::live::be_word(std::span(sink.bytes).subspan(command.offset,command.length),0)==0x0E0F1011;
        }
        require(written,"a texture written during an undrawn update must reach the renderer");
        require(!device_range(skip_start,12868,0x7777),"no device state without a draw");
        const auto next_start=sink.commands.size();
        recorder.draw(device,4,0,3,0,false,up,12,true);recorder.end_frame();
        require(count(next_start,c::Op::draw)==1 && device_range(next_start,12868,0x7777),"the next drawn update sends the state set while undrawn");
        for(size_t i=next_start;i<sink.commands.size();++i)if(sink.commands[i].type==c::Op::draw)require(!sink.commands[i].value,"no stale layout word");
        word(device+12868,0x8000);require(memory.free_physical(skip_address),"release skip fixture allocation");
    });
    // CORE_LIVE_PSO_CALIB=off: the recorder performs no request reads.
    require(!_putenv_s("CORE_LIVE_PSO_CALIB","off"),"set CORE_LIVE_PSO_CALIB");
    Sink quiet;core::live::Recorder silent(memory,quiet);
    on_thread([&]{silent.end_frame();require(quiet.calibs.empty(),"CORE_LIVE_PSO_CALIB=off must not report requests");});
    require(!_putenv_s("CORE_LIVE_PSO_CALIB","on"),"reset CORE_LIVE_PSO_CALIB");
    return 0;
}
// B10: the mapping marker says whether pages were only added; only the production recorder uses it, and the switch turns it off.
static void mapping_marker() {
    GuestMemory memory;
    const auto last_mapping=[](core::capture::Recorder& r) {
        r.stream.reset();r.sync_mapping();
        for(const auto& c:r.stream.commands)if(c.type==core::capture::Op::mapping)return int(c.address);
        return -1;
    };
    const auto check=[](bool value,const char* what){if(!value)throw std::runtime_error(what);};
    _putenv_s("CORE_LIVE_MAPPING_KEEP","");
    core::capture::Recorder production(memory,true),plain(memory);
    check(last_mapping(production)==0 && last_mapping(plain)==0,"first marker is a full invalidation");
    check(last_mapping(production)==-1,"no change, no marker");
    const auto first=memory.allocate_physical(4096,4096,4);
    check(last_mapping(production)==1,"an allocation only adds pages");
    check(last_mapping(plain)==0,"non-production recorders keep the old marker");
    const auto second=memory.allocate_physical(4096,4096,4);
    check(memory.free_physical(first),"free");
    check(last_mapping(production)==0,"a free in the same window means a full invalidation");
    check(last_mapping(production)==-1,"marker consumed");
    _putenv_s("CORE_LIVE_MAPPING_KEEP","off");
    const auto third=memory.allocate_physical(4096,4096,4);
    check(last_mapping(production)==0,"switch off");
    _putenv_s("CORE_LIVE_MAPPING_KEEP","maybe");
    const auto fourth=memory.allocate_physical(4096,4096,4);
    bool rejected=false;try{production.sync_mapping();}catch(const std::runtime_error&){rejected=true;}check(rejected,"invalid switch value");
    _putenv_s("CORE_LIVE_MAPPING_KEEP","");
    production.invalidate();check(last_mapping(production)==0,"after invalidate() the next marker is full");
    check(memory.free_physical(second) && memory.free_physical(third) && memory.free_physical(fourth),"free the rest");
}
int main() {try{mapping_marker();return run();}catch(const std::exception& e){std::fprintf(stderr,"live_recorder_test: %s\n",e.what());return 1;}}
