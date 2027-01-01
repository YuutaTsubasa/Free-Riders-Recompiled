// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/recorder.h"
#include "live/tap.h"
#include "live/state.h"
#include "live_shader_fixture.h"
#include "live_l4_fixture.h"
#include <xxhash.h>
#include <fstream>
#include <iostream>
#include <random>
#include <thread>

using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}
void streams() {
    c::Stream a,b;const std::array bytes{std::byte{1},std::byte{7},std::byte{9}};
    a.push(c::Op::bytes,17,5,bytes);auto dest=b.push_uninitialized(c::Op::bytes,17,5,uint32_t(bytes.size()));std::ranges::copy(bytes,dest.begin());
    CHECK(a.commands.size()==b.commands.size() && !std::memcmp(a.commands.data(),b.commands.data(),sizeof(c::Command)) && a.data==b.data);
    c::Stream combined;combined.append(b);const c::DeviceSlice slice{1,2,c::Category::fetch};combined.device(21,bytes,{&slice,1});
    CHECK(combined.payload(combined.commands.back())[0]==bytes[1]);
    CHECK(combined.commands.back().offset==3 && combined.data.size()==5);
    RecordingArena arena;auto& pooled=arena.take();std::swap(pooled,combined);pooled.in_flight=true;
    const auto* owned=pooled.data.data();CHECK(combined.commands.empty() && owned==pooled.payload(pooled.commands[0]).data());
    rejects([&]{pooled.reset();});CHECK(&arena.take()!=&pooled);arena.reset();CHECK(&arena.take()==&pooled && pooled.commands.empty());
    CHECK(pooled.data.data()==owned);
}
void queue_stress() {
    Queue q(7);constexpr uint32_t count=50000;std::exception_ptr error;
    std::thread consumer([&]{try{for(uint32_t i=0;i<count;++i){Command command;
        while(!q.pop(command))CHECK(WaitForSingleObject(q.event(),5000)==WAIT_OBJECT_0);
        CHECK(command.type==Op::recorder && command.a==i);if(i%113==0)SwitchToThread();}
    }catch(...){error=std::current_exception();q.close(error);}});
    for(uint32_t i=0;i<count;++i)q.push({Op::recorder,0,0,i});consumer.join();if(error)std::rethrow_exception(error);
    CHECK(q.take_wakeups()<=count);q.close();CHECK(WaitForSingleObject(q.event(),0)==WAIT_OBJECT_0);
}
void regions() {
    GuestMemory memory;std::atomic<bool> stop=false;std::exception_ptr error;
    std::thread reader([&]{try{while(!stop.load()){GuestMemory::PhysicalLifetime life;
        if(memory.try_physical_lifetime(0xE0000000,4096,life)) {
            CHECK(life.address==0xE0000000 && life.size>=4096 && life.generation);
            std::array<std::byte,4096> bytes;
            try{memory.snapshot_physical(life.address,4096,life.generation,bytes.data());}
            catch(const std::runtime_error&){} // Free may win before the snapshot acquires its pin.
        }
        memory.owns_physical(0xE0000000,4096);
    }}catch(...){error=std::current_exception();}});
    for(unsigned i=0;i<2000;++i){const auto a=memory.allocate_physical(4096);CHECK(a==0xE0000000);
        const auto life=memory.physical_lifetime(a,4096);CHECK(memory.owns_physical(a,4096));CHECK(memory.free_physical(a));
        GuestMemory::PhysicalLifetime absent;CHECK(!memory.try_physical_lifetime(a,4096,absent));}
    stop=true;reader.join();if(error)std::rethrow_exception(error);
    const auto a=memory.allocate_physical(4096);const auto life=memory.physical_lifetime(a,4096);
    std::array<std::byte,4096> bytes;bytes.fill(std::byte{0x71});memory.write_physical(a,life.generation,bytes);
    std::array<std::byte,4096> snapshot;memory.snapshot_physical(a,4096,life.generation,snapshot.data());CHECK(snapshot==bytes);
    rejects([&]{memory.snapshot_physical(a,4096,life.generation+1,snapshot.data());});
    const auto next=memory.allocate_physical(4096);const auto next_life=memory.physical_lifetime(next,4096);
    CHECK(memory.physical_lifetime(a,1).generation==life.generation);
    CHECK(memory.physical_lifetime(next,0).generation==next_life.generation);
}
void narrowing() {
    // The stock fixture fetches into r0 (overwriting the index register), which is correctly ineligible;
    // the positive case writes r1 instead (fetch dword 0 bits 12..17 = destination register).
    const auto stock=live_fixture::fixture(true);CHECK(!reflect_vertex_fetches(stock)[0].plain_index);
    auto shader=stock;store_be32(shader,524,be32(shader,524)|(1u<<12));auto reflected=reflect_vertex_fetches(shader);
    CHECK(reflected.size()==1 && reflected[0].plain_index);
    auto changed=shader;store_be32(changed,536,1u<<16);CHECK(!reflect_vertex_fetches(changed)[0].plain_index);
    changed=shader;store_be32(changed,536,1u<<20);CHECK(!reflect_vertex_fetches(changed)[0].plain_index);
    changed=shader;store_be32(changed,524,be32(changed,524)|(1u<<30));CHECK(!reflect_vertex_fetches(changed)[0].plain_index);
    changed=shader;store_be32(changed,524,be32(changed,524)|32u);CHECK(!reflect_vertex_fetches(changed)[0].plain_index);
    changed=shader;store_be32(changed,524,be32(changed,524)&~(63u<<12));CHECK(!reflect_vertex_fetches(changed)[0].plain_index);
    CHECK(!narrow_fetch(4096,12,0,12,0,0x1000000).eligible);
    std::mt19937 rng(0x4c);constexpr uint32_t formats[]{2,6,7,16,17,25,26,31,32,33,34,35,36,37,38,57};
    for(unsigned trial=0;trial<10000;++trial) {
        const auto bytes=4*(1+rng()%8192),stride=4*(1+rng()%32);const auto offset=int32_t(rng()%24)-2;
        const auto size=format_bytes(formats[rng()%std::size(formats)]);
        const int32_t base=int32_t(rng()%64)-32;std::array<uint32_t,32> indices;
        uint64_t lo=UINT64_MAX,hi=0;
        for(auto& n:indices){n=rng()%4096;const auto vertex=int64_t(n)+base;
            if(vertex>=0){lo=std::min(lo,uint64_t(vertex));hi=std::max(hi,uint64_t(vertex));}}
        const uint32_t width=trial%2?2:4;std::vector<std::byte> packed(indices.size()*width);
        bool valid=true;for(size_t i=0;i<indices.size();++i){valid&=int64_t(indices[i])+base>=0;
            for(uint32_t b=0;b<width;++b)packed[i*width+b]=std::byte(indices[i]>>(8*(width-b-1)));}
        const auto actual=index_bounds(packed,width,base);CHECK(actual.valid==valid);
        if(valid)CHECK(actual.lo==lo && actual.hi==hi);
        const auto range=narrow_fetch(bytes,stride,offset,size,lo,hi);
        if(!range.eligible)continue;
        CHECK(uint64_t(range.first)+range.length<=bytes);
        for(auto n:indices){const auto vertex=int64_t(n)+base;if(vertex<0)continue;
            const uint64_t at=uint64_t(vertex)*stride+uint64_t(offset)*4;
            if(at+size<=bytes){CHECK(range.length && range.first<=at && uint64_t(range.first)+range.length>=((at+size+3)&~uint64_t(3)));}}
    }
    const std::array bad{std::byte{0xff},std::byte{0xff},std::byte{0xff},std::byte{0xff}};
    CHECK(!index_bounds(bad,4,1).valid && !index_bounds(bad,4,-1).valid && !index_bounds(bad,3,0).valid);
}
void hashes() {
    GuestMemory memory;c::Recorder recorder(memory,true);const auto address=memory.allocate_physical(8192);const auto life=memory.physical_lifetime(address,8192);
    std::array<std::byte,8192> bytes;bytes.fill(std::byte{0x33});memory.write(address,bytes.data(),bytes.size());
    CHECK(recorder.pending_bytes(address,8192,life)==8192);
    recorder.physical(address,8192,life);CHECK(!recorder.pending_bytes(address,8192,life));recorder.stream.reset();recorder.poll();
    memory.write(address,bytes.data(),bytes.size());recorder.poll();recorder.physical(address,8192,life);
    if(l4c_config().flags&l4c_hash_skip){CHECK(recorder.recording.rec_hash_equal_pages==2);
        CHECK(std::none_of(recorder.stream.commands.begin(),recorder.stream.commands.end(),[](auto command){return command.type==c::Op::bytes;}));}
    recorder.stream.reset();bytes[4095]=std::byte{0x77};memory.write(address,bytes.data(),bytes.size());recorder.poll();recorder.physical(address,8192,life);
    bool updated=false;for(auto command:recorder.stream.commands)if(command.type==c::Op::bytes && command.address<=address+4095 && uint64_t(command.address)+command.length>address+4095)
        updated=recorder.stream.payload(command)[address+4095-command.address]==std::byte{0x77};CHECK(updated);
    recorder.invalidate();recorder.stream.reset();recorder.physical(address,8192,life);
    CHECK(std::any_of(recorder.stream.commands.begin(),recorder.stream.commands.end(),[](auto command){return command.type==c::Op::bytes && command.length==8192;}));
    std::mt19937 rng(0x4c9);std::array<std::byte,8192> mirror=bytes;
    for(unsigned trial=0;trial<300;++trial) {
        recorder.stream.reset();const uint32_t page=rng()%2;
        if(trial%3)bytes[page*4096+rng()%4096]=std::byte(rng());
        memory.write(address+page*4096,bytes.data()+page*4096,4096);recorder.poll();
        const uint32_t first=trial%2?0:rng()%4096,length=trial%2?8192:1+rng()%(8192-first);
        recorder.physical(address+first,length,life);
        for(auto command:recorder.stream.commands)if(command.type==c::Op::bytes){const auto payload=recorder.stream.payload(command);std::memcpy(mirror.data()+command.address-address,payload.data(),payload.size());}
        CHECK(!std::memcmp(mirror.data()+first,bytes.data()+first,length));
    }
}
struct Sink:core::GraphicsBackend {
    c::Stream stream;RecordingArena pool;Recording stats;unsigned batches=0;
    void create(uint32_t,uint32_t) override{}void present() override{}
    void record_stats(const Recording& r) override{stats=r;}
    void record(std::span<const c::Command> commands,std::span<const std::byte> data) override {
        ++batches;for(auto command:commands)if(command.type!=c::Op::check)stream.push(command.type,command.address,command.value,data.subspan(command.offset,command.length));
    }
    void record(c::Stream& filled) override {auto& s=pool.take();std::swap(s,filled);s.in_flight=true;record(s.commands,s.data);}
};
void recorder_fixture(const char* path) {
    GuestMemory memory;Sink sink;core::live::Recorder recorder(memory,sink);
    constexpr uint32_t device=0x71600000,input=0x10000000,header=input+1024;
    memory.commit(device,0x6000);memory.commit(input,8192);
    const auto word=[&](uint32_t a,uint32_t v){v=__builtin_bswap32(v);memory.write(a,&v,4);};
    auto shader=live_fixture::fixture(true);memory.write(input,shader.data(),shader.size());
    recorder.leave(recorder.enter(0x824ED770,0,{input}),0x8000);
    const auto address=memory.allocate_physical(8192);std::array<std::byte,8192> vertices;vertices.fill(std::byte{0x63});memory.write(address,vertices.data(),vertices.size());
    word(device+12872,0x8000);word(device+1152+95*8,physical_offset(address)|3);word(device+1156+95*8,8192|2);
    word(header+24,physical_offset(address+4096));word(header+28,4096);word(device+12612,header);
    for(uint32_t n=0;n<65;++n){recorder.draw(device,4,n%3,3,0,n%2!=0);if(n==32)recorder.clear(device,0,0,0,0,0,0);}
    recorder.lock(header,address,64);word(header,0x100);word(address,0x12345678);
    const auto call=recorder.enter(0x824F0B68,0,{header});word(header,0);recorder.leave(call,0);
    recorder.end_frame();CHECK(sink.batches>0 && sink.stats.record_ms>=0);
    std::ofstream out(path,std::ios::binary);out.exceptions(std::ios::badbit|std::ios::failbit);
    const auto raw=std::as_bytes(std::span(sink.stream.commands));out.write(reinterpret_cast<const char*>(raw.data()),raw.size());out.write(reinterpret_cast<const char*>(sink.stream.data.data()),sink.stream.data.size());
}
void warp(const char* path) {
    FixtureCapture transcript(path);const auto root=std::filesystem::path(path).parent_path()/(std::string("l4c-")+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    CHECK(!_putenv_s("CORE_SHADER_CACHE",(root/"shader.cache").string().c_str()));
    CHECK(!_putenv_s("CORE_PSO_MANIFEST",(root/"live.manifest").string().c_str()));
    const auto tap=root/"tap";
    {
        Options options;options.warp=true;options.window=options.vsync=false;options.width=128;options.height=72;options.debug=0;options.tap=tap.string()+",1";
        Device device(options);live_fixture::Stream stream;stream.shader(0x1000,true);stream.shader(0x2000,false);
        std::array<std::byte,0x5E8C> shadow{};const auto put=[&](uint32_t at,uint32_t v){v=__builtin_bswap32(v);std::memcpy(shadow.data()+at,&v,4);};
        put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);
        put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
        constexpr uint32_t address=0x1FF0;put(1152+95*8,address|3);put(1156+95*8,36|2);
        for(unsigned i=0;i<4;++i)put(6016+4*i,std::bit_cast<uint32_t>(.5f));
        stream.push(c::Op::device,0,0x71600000,shadow);
        Clear clear;clear.flags=1;clear.color=0xff000000;clear.clip={0,0,1280,720};device.clear(clear);
        for(unsigned draw=0;draw<2;++draw) {
            const float x=draw?.5f:-.5f;
            const std::array<float,9> triangle{x-.35f,-.75f,.25f,x+.35f,-.75f,.25f,x,.75f,.25f};
            const auto raw=std::as_bytes(std::span(triangle));std::vector<std::byte> be(raw.begin(),raw.end());swap_endian(be,4);
            stream.push(c::Op::bytes,address,5,be);
            const c::payload::Check check{uint32_t(0xDFFFF000ull+address),uint32_t(be.size()),0,95,0,0,XXH3_64bits(be.data(),be.size())};
            stream.push(c::Op::check,0,4,std::as_bytes(std::span(&check,1)));
            stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});
        }
        c::Stream owned;for(auto command:stream.commands)owned.push(command.type,command.address,command.value,std::span(stream.bytes).subspan(command.offset,command.length));
        device.record({owned.commands,owned.data});device.end_frame(1,0,0,true);device.drain();const auto timing=device.poll();
        CHECK(timing.size()==1 && timing[0].draws_submitted==2 && !timing[0].recording.l4c_check_mismatches);
        const auto image=fixture_readback(device,false);
        for(auto x:{image.width/4,3*image.width/4}){const auto at=(size_t(image.height/2)*image.width+x)*4;CHECK(image.bgra[at]>240 && image.bgra[at+1]>240 && image.bgra[at+2]>240);}
        for(bool native:{false,true})for(auto& [frame,image]:device.take_dumps(native))write_png(root/(native?"native.png":"output.png"),image);
    }
    CHECK(replay_live(tap/"stream.livetap",root/"replay")==1);
    for(auto name:{"native","output"}) {
        const auto replay=root/"replay"/(std::string("frame-1")+(std::string_view(name)=="native"?"-native":"")+".png");
        const auto read=[](const auto& file){std::ifstream in(file,std::ios::binary);CHECK(in.is_open());return std::vector<char>((std::istreambuf_iterator<char>(in)),{});};
        CHECK(read(root/(std::string(name)+".png"))==read(replay));
    }
    std::filesystem::remove_all(root);
}
int main(int argc,char** argv) try {
    if(argc==3 && std::string_view(argv[1])=="--recorder"){recorder_fixture(argv[2]);return 0;}
    if(argc==3 && std::string_view(argv[1])=="--warp"){warp(argv[2]);return 0;}
    CHECK(argc==1);CHECK(l4c_flags("all")==1023 && !l4c_flags("none"));
    for(auto value:{"","wake,","all,wake","unknown"})rejects([&]{l4c_flags(value);});
    CHECK(!parse_l4c("none","1","8","256","off").big_emit_bytes);
    rejects([]{parse_l4c("all","2","0","256","");});
    streams();queue_stress();regions();narrowing();hashes();std::cout<<"L4C CPU checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
