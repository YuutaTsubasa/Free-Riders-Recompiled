// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/recorder.h"
#include "live/tap.h"
#include "live_shader_fixture.h"
#include "live_l4_fixture.h"
#include <iostream>
#include <thread>

using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
void put_word(GuestMemory& memory,uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);}
template<class F> void rejects(F action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}
void writer_pages() {
    GuestMemory memory;c::Recorder recorder(memory,true);c::Stream mailbox;
    const auto address=memory.allocate_physical(3*4096),length=3*4096u;const auto life=memory.physical_lifetime(address,length);
    std::array<std::byte,3*4096> bytes;bytes.fill(std::byte{0x31});memory.write(address,bytes.data(),bytes.size());
    recorder.physical(address,length,life);recorder.stream.reset();recorder.poll();
    GuestMemory::CaptureStamp other;memory.capture_changed(other,address,length,true);
    bytes.fill(std::byte{0x52});memory.write(address,bytes.data(),bytes.size());
    recorder.writer(address,length,life.generation,mailbox);
    CHECK(mailbox.payload(mailbox.commands.back())[0]==bytes[0]);
    recorder.completed(life,address,length);recorder.poll();
    const bool clean=l4e_flags()&l4e_writer_clean;
    CHECK((recorder.pending_bytes(address,length,life)==0)==clean);
    CHECK(memory.capture_changed(other,address,length,true)); // Reset publishes to other observers too.
    CHECK(recorder.recording.rec_writer_pages_cleared==(clean?3:0));

    // A different guest thread writes AFTER the owned send, before mailbox drain and the frame poll.
    mailbox.reset();recorder.writer(address,length,life.generation,mailbox);
    std::thread guest([&]{put_word(memory,address+4096,0xAABBCCDD);});guest.join();
    recorder.poll();recorder.completed(life,address,length);
    if(clean)CHECK(recorder.pending_bytes(address+4096,4096,life)==4096);
    recorder.stream.reset();recorder.physical(address+4096,4096,life);
    bool found=false;for(auto command:recorder.stream.commands)if(command.type==c::Op::bytes && command.address==address+4096)
        found=be_word(recorder.stream.payload(command),0)==0xAABBCCDD;
    if(clean)CHECK(found);

    // Same-thread stores in the same frame survive as well, including the direct-stream writer.
    recorder.writer(address,length,life.generation,recorder.stream);
    put_word(memory,address,0x12345678);recorder.poll();CHECK(recorder.pending_bytes(address,4096,life)==4096);

    memory.write(address,bytes.data(),bytes.size());mailbox.reset();
    // Without TAIL1 writer_edges, partial edge pages keep their watch bits; with it, whole edge pages are sent and reset.
    const bool edges=clean && (tail1_flags()&tail1_writer_edges);
    recorder.writer(address+1,length-2,life.generation,mailbox);recorder.completed(life,address+1,length-2);recorder.poll();
    CHECK((recorder.pending_bytes(address,4096,life)>0)==!edges && (recorder.pending_bytes(address+8192,4096,life)>0)==!edges);
    CHECK((recorder.pending_bytes(address+4096,4096,life)==0)==clean);
    if(edges)CHECK(mailbox.commands.back().address==address && mailbox.commands.back().length==length);
    memory.write(address,bytes.data(),4096);mailbox.reset();recorder.writer(address,2048,life.generation,mailbox);recorder.writer(address+2048,2048,life.generation,mailbox);
    recorder.completed(life,address,4096);recorder.poll();CHECK((recorder.pending_bytes(address,4096,life)>0)==!edges);
    rejects([&]{recorder.writer(address,4096,life.generation+1,mailbox);});
    CHECK(memory.free_physical(address));CHECK(memory.allocate_physical(length)==address);
    rejects([&]{recorder.writer(address,4096,life.generation,mailbox);});
}
void pooled_streams() {
    c::Stream filled;const std::vector<std::byte> bytes((3u<<20)+17,std::byte{0x65});
    filled.push(c::Op::bytes,19,5,bytes);CHECK(filled.grows==1);
    const auto capacity=filled.data.capacity();CHECK(capacity>=bytes.size());
    RecordingArena arena;auto& pooled=arena.take();
    std::swap(pooled,filled);pooled.in_flight=true;
    const auto* pointer=pooled.data.data();CHECK(std::ranges::equal(pooled.payload(pooled.commands[0]),bytes));
    rejects([&]{pooled.reserve_payload(capacity);});rejects([&]{pooled.reset();});rejects([&]{pooled.recycle_payload();});
    CHECK(&arena.take()!=&pooled);arena.reset();
    auto& reused=arena.take();CHECK(&reused==&pooled);
    reused.push(c::Op::bytes,19,5,bytes);CHECK(!reused.grows && reused.data.data()==pointer);
    c::Stream appended;appended.append(reused);CHECK(appended.payload(appended.commands[0]).back()==bytes.back());
    appended.reset();const c::DeviceSlice slice{0,uint32_t(bytes.size()),c::Category::fetch};appended.device(0,bytes,{&slice,1});
    CHECK(std::ranges::equal(appended.payload(appended.commands[0]),bytes) && !appended.grows);
    rejects([&]{appended.reserve_payload(uint64_t(UINT32_MAX)+1);});
}
using Inst=std::array<uint32_t,3>;
std::vector<uint8_t> shader(std::initializer_list<std::pair<Inst,bool>> instructions) {
    auto bytes=live_fixture::fixture(true);bytes.resize(512+12*(1+instructions.size()));
    store_be32(bytes,8,uint32_t(bytes.size()-512));store_be32(bytes,40,uint32_t(bytes.size()-512));
    uint32_t sequence=0,i=0;for(auto [inst,fetch]:instructions) {
        sequence|=uint32_t(fetch)<<(2*i);for(unsigned word=0;word<3;++word)store_be32(bytes,524+12*i+4*word,inst[word]);++i;
    }
    CHECK(i<=7);store_be32(bytes,512,1|(i<<12)|(sequence<<16));store_be32(bytes,516,0x2000);store_be32(bytes,520,0);return bytes;
}
std::vector<uint8_t> normalized_shader(bool placeholder=false) {
    const Inst fetch{(31u<<20)|(2u<<25)|(1u<<30),((placeholder?0u:57u)<<16)|0xA88,placeholder?0u:3u};
    auto bytes=shader({{{0x4C240000,0x006C6C6C,0x8000FEE7},false},{{0xC8020000,0x00C6B100,0xE1000000},false},
        {{0x30200000,0x000000B1,0xE2000000},false},{{0xC8020000,0x04B16C6C,0xAB00E700},false},
        {fetch,true},{{0xF803E,0,0xE0000000},false}});
    store_be32(bytes,72,5);store_be32(bytes,144,1);store_be32(bytes,164,80);store_be32(bytes,168,(2u<<16)|231);
    store_be32(bytes,172,1u<<16);store_be32(bytes,176,120);bytes[212]='u';
    const auto physical=uint32_t(bytes.size()-512);bytes.resize(bytes.size()+16);store_be32(bytes,8,physical+16);store_be32(bytes,20,300);
    store_be32(bytes,316,40);store_be32(bytes,320,(254u<<16)|4);store_be32(bytes,324,physical);store_be32(bytes,512+physical,0x3F000000);
    return bytes;
}
void reflection() {
    const Inst fetch{(31u<<20)|(2u<<25),(57u<<16)|0xA88,3}; // Reads r0.x, writes r0.xyz.
    const Inst overwrite{1u<<16,0,0};
    CHECK(!reflect_vertex_fetches(shader({{fetch,true}}))[0].plain_index);
    CHECK(reflect_vertex_fetches(shader({{fetch,true}}),true)[0].plain_index);
    CHECK(reflect_vertex_fetches(shader({{fetch,true},{overwrite,false}}),true)[0].plain_index);
    auto repeated=reflect_vertex_fetches(shader({{fetch,true},{fetch,true}}),true);
    CHECK(repeated[0].plain_index && !repeated[1].plain_index);
    const Inst copy{2u|(2u<<16),0x000C0C00,(2u<<24)|(1u<<30)|(1u<<31)}; // max r2.y, r0.x, r0.x.
    auto alias=fetch;alias[0]|=(2u<<5)|(1u<<30);
    CHECK(reflect_vertex_fetches(shader({{copy,false},{overwrite,false},{alias,true}}),true)[0].plain_index);
    auto bad=copy;bad[2]&=~(31u<<24); // Addition changes the index.
    CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    bad=copy;bad[0]|=1u<<24;CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    bad=copy;bad[1]|=1u<<26;CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    bad=copy;bad[1]|=1u<<28;CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    bad=copy;bad[0]|=1u<<6;CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    bad=copy;bad[2]&=~(1u<<31);CHECK(!reflect_vertex_fetches(shader({{bad,false},{alias,true}}),true)[0].plain_index);
    const Inst floor{1u|(1u<<16),0,(10u<<24)|(1u<<31)};
    auto rounded=fetch;rounded[0]|=1u<<5;
    CHECK(reflect_vertex_fetches(shader({{floor,false},{rounded,true}}),true)[0].plain_index);
    const Inst scalar_copy{(1u<<20)|(5u<<26),0x6C,1u<<29}; // maxs r0.x, r0.x, r0.x.
    CHECK(reflect_vertex_fetches(shader({{scalar_copy,false},{fetch,true}}),true)[0].plain_index);
    const auto flow=[](auto bytes,const std::array<uint64_t,4>& clauses) {
        bytes.insert(bytes.begin()+524,12,0);store_be32(bytes,8,uint32_t(bytes.size()-512));store_be32(bytes,40,uint32_t(bytes.size()-512));
        for(unsigned i=0;i<4;i+=2){const auto a=clauses[i],b=clauses[i+1];const auto at=512+6*i;
            store_be32(bytes,at,uint32_t(a));store_be32(bytes,at+4,uint32_t(a>>32)|(uint32_t(b)<<16));store_be32(bytes,at+8,uint32_t(b>>16));}
        return bytes;
    };
    const uint64_t exec=(1ull<<44)|2|(1<<12)|(1<<16),end=2ull<<44;
    for(uint64_t branch:{8ull<<44,11ull<<44}) {
        CHECK(!reflect_vertex_fetches(flow(shader({{fetch,true}}),{exec,branch,end,0}),true)[0].plain_index);
        const auto preserved=Inst{fetch[0]|(1u<<12),fetch[1],fetch[2]};
        CHECK(reflect_vertex_fetches(flow(shader({{preserved,true}}),{exec,branch,end,0}),true)[0].plain_index);
    }
    const auto conditional=(3ull<<44)|2|(1<<12),fetch_end=(2ull<<44)|3|(1<<12)|(1<<16);
    CHECK(!reflect_vertex_fetches(flow(shader({{overwrite,false},{fetch,true}}),{conditional,fetch_end,0,0}),true)[0].plain_index);
    CHECK(reflect_vertex_fetches(flow(shader({{scalar_copy,false},{fetch,true}}),{conditional,fetch_end,0,0}),true)[0].plain_index);
    CHECK(!reflect_vertex_fetches(flow(shader({{fetch,true}}),{9ull<<44,exec,end,0}),true)[0].plain_index);
    auto mini=fetch;mini[1]|=1u<<30;
    auto inherited=reflect_vertex_fetches(shader({{Inst{fetch[0]|(1u<<12),fetch[1],fetch[2]},true},{mini,true}}),true);
    CHECK(inherited.size()==2 && inherited[0].plain_index && inherited[1].plain_index);
    CHECK(!narrow_fetch(UINT32_MAX,4,0,4,0x800001,0x800001,true).eligible);
    CHECK(narrow_fetch(UINT32_MAX,4,0,4,0x7FFFFF,0x7FFFFF,true).eligible);
    auto placeholder=shader({{Inst{fetch[0],fetch[1]&~(63u<<16),fetch[2]},true}});store_be32(placeholder,72,1);
    const auto f=reflect_vertex_fetches(placeholder,true)[0];CHECK(f.usage==0 && f.usage_index==0 && f.plain_index && !f.format);
    std::array<std::byte,12> element{};std::array<std::byte,0x5E8C> shadow{};shadow[12704]=std::byte{8};
    element[3]=std::byte{4};const uint32_t type=__builtin_bswap32(0x2A23B9);std::memcpy(element.data()+4,&type,4);
    const auto resolved=resolved_vertex_fetch(f,element,shadow);CHECK(resolved.format==57 && resolved.stride_words==8 && resolved.offset_words==1);
    element[3]=std::byte{3};CHECK(!resolved_vertex_fetch(f,element,shadow).format);element[3]=std::byte{4};
    element[10]=std::byte{1};CHECK(!resolved_vertex_fetch(f,element,shadow).format);element[10]=std::byte{};
    element[1]=std::byte{16};CHECK(!resolved_vertex_fetch(f,element,shadow).format);element[1]=std::byte{};
    element[4]=std::byte{0xFF};CHECK(!resolved_vertex_fetch(f,element,shadow).format);
    auto normalized=normalized_shader();const auto conditional_index=reflect_vertex_fetches(normalized,true)[0];
    CHECK(conditional_index.plain_index && conditional_index.divisor_constant==231*4);
    CHECK(!vertex_index_bound(conditional_index,shadow,2));
    const auto divisor=__builtin_bswap32(std::bit_cast<uint32_t>(128.f));std::memcpy(shadow.data()+1920+231*16,&divisor,4);
    CHECK(vertex_index_bound(conditional_index,shadow,63) && !vertex_index_bound(conditional_index,shadow,64));
    CHECK(!vertex_index_bound(conditional_index,shadow,0x800000));
    for(unsigned hi=0;hi<1024;hi+=13)for(unsigned index=0;index<=hi;++index) {
        const float divisor=float(2*(hi+1)),v=float(index);
        CHECK(v-std::trunc((v+.5f)*(1.f/divisor))*divisor==v);
    }
    store_be32(normalized,528,be32(normalized,528)|(1u<<30));CHECK(!reflect_vertex_fetches(normalized,true)[0].plain_index);
    const auto indexed_fetch=Inst{fetch[0]|(2u<<5),fetch[1],fetch[2]};
    const Inst add_zero{2u|(1u<<16),0,(254u<<8)|(1u<<31)};
    auto literal=shader({{add_zero,false},{indexed_fetch,true}});const auto physical=uint32_t(literal.size()-512);
    literal.resize(literal.size()+16);store_be32(literal,8,physical+16);store_be32(literal,20,300);
    store_be32(literal,316,40);store_be32(literal,320,(254u<<16)|4);store_be32(literal,324,physical);
    CHECK(reflect_vertex_fetches(literal,true)[0].plain_index);
    store_be32(literal,512+physical,0x3F800000);CHECK(!reflect_vertex_fetches(literal,true)[0].plain_index);
}
struct Sink:core::GraphicsBackend {
    c::Stream stream;Recording stats;Device* device=nullptr;
    void create(uint32_t,uint32_t) override{}void present() override{}
    void record_stats(const Recording& r) override{stats=r;}
    void record(std::span<const c::Command> commands,std::span<const std::byte> bytes) override {
        if(device)device->record({commands,bytes});
        for(auto command:commands)stream.push(command.type,command.address,command.value,bytes.subspan(command.offset,command.length));
    }
};
void writers(bool ring,bool foreign) {
    GuestMemory memory;Sink sink;Recorder recorder(memory,sink);
    constexpr uint32_t header=0x10000000,device=0x71600000;
    memory.commit(header,4096);memory.commit(device,0x6000);
    const auto address=memory.allocate_physical(8192);
    const auto word=[&](uint32_t a,uint32_t n){put_word(memory,a,n);};
    recorder.end_frame();
    if(ring) {
        word(header+24,address);recorder.leave(recorder.enter(0x827FBF08,0,{header,8192}),0);
        word(header+32,address);recorder.leave(recorder.enter(0x827FBF38,0,{header+32,8192}),0);
    } else recorder.lock(header,address,8192);
    word(header,0x100);word(address,0x12345678);
    const auto finish=[&] {auto call=recorder.enter(ring?0x827FBFB8:0x824F0B68,0,{header});word(header,0);recorder.leave(call,0);};
    if(foreign){std::exception_ptr error;std::thread guest([&]{try{finish();}catch(...){error=std::current_exception();}});guest.join();if(error)std::rethrow_exception(error);}
    else finish();
    word(address,0xAABBCCDD);recorder.end_frame();
    CHECK(sink.stats.rec_writer_pages_cleared==((l4e_flags()&l4e_writer_clean)?2:0));
    bool owned=false;for(auto command:sink.stream.commands)if(command.type==c::Op::bytes && command.value && command.address==address)
        owned=be_word(sink.stream.payload(command),0)==0x12345678;CHECK(owned);
    // Draw the changed bytes after the poll: both writer paths must re-send the later guest store.
    const auto code=live_fixture::fixture(true);memory.write(header+128,code.data(),code.size());
    recorder.leave(recorder.enter(0x824ED770,0,{header+128}),0x8000);word(device+12872,0x8000);
    word(device+1152+95*8,physical_offset(address)|3);word(device+1156+95*8,8192|2);
    recorder.draw(device,4,0,1,0,false);recorder.end_frame();
    bool updated=false;for(auto command:sink.stream.commands)if(command.type==c::Op::bytes && command.value && command.address==address)
        updated=be_word(sink.stream.payload(command),0)==0xAABBCCDD;CHECK(updated);
}
void warp(const char* output) {
    FixtureCapture transcript(output);
    const auto root=std::filesystem::path(std::string(output)+".artifacts");
    CHECK(std::filesystem::create_directory(root));
    CHECK(!_putenv_s("CORE_SHADER_CACHE",(root/"shaders.cache").string().c_str()));
    const auto tap=root/"tap";
    {
        Options options;options.warp=true;options.window=options.vsync=false;options.width=128;options.height=72;options.debug=0;options.tap=tap.string()+",1";
        Device device(options);Sink sink;sink.device=&device;GuestMemory memory;Recorder recorder(memory,sink);
        constexpr uint32_t state=0x71600000,input=0x10000000;memory.commit(state,0x6000);memory.commit(input,4096);
        const auto word=[&](uint32_t at,uint32_t v){put_word(memory,state+at,v);};
        for(bool vertex:{true,false}){auto code=vertex?normalized_shader(true):live_fixture::fixture(false);
            memory.write(input,code.data(),code.size());
            recorder.leave(recorder.enter(vertex?0x824ED770:0x824ED588,0,{input}),vertex?0x8000:0x9000);}
        word(12872,0x8000);word(12868,0x9000);word(1920+231*16,std::bit_cast<uint32_t>(128.f));word(12616,0x71700000);word(12036,15);word(0x2938,0x10001);word(10572,0x43F);
        word(12832,std::bit_cast<uint32_t>(1280.f));word(12836,std::bit_cast<uint32_t>(720.f));word(12840,std::bit_cast<uint32_t>(1.f));
        for(unsigned i=0;i<4;++i)word(6016+4*i,std::bit_cast<uint32_t>(.5f));
        const auto declaration=input+2048;word(11992,declaration);word(12704,0x03000000);
        put_word(memory,declaration+24,1);put_word(memory,declaration+56,0x2A23B9);
        const auto address=memory.allocate_physical(64u<<10);word(1152+95*8,physical_offset(address)|3);word(1156+95*8,(64u<<10)|2);
        recorder.clear(state,0,0,1,0xff000000,0,0);
        const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};
        const auto raw=std::as_bytes(std::span(vertices));std::vector<std::byte> bytes(raw.begin(),raw.end());swap_endian(bytes,4);memory.write(address,bytes.data(),bytes.size());
        recorder.lock(input+1024,address,4096);put_word(memory,input+1024,0x100);
        const auto call=recorder.enter(0x824F0B68,0,{input+1024});put_word(memory,input+1024,0);recorder.leave(call,0);
        recorder.draw(state,4,0,3,0,false);recorder.end_frame();device.end_frame(1,0,0,true);device.drain();
        const auto timings=device.poll();CHECK(timings.size()==1 && !timings[0].recording.l4c_check_mismatches);
        CHECK(sink.stats.rec_narrow_eligible_draws==((l4e_flags()&l4e_narrow2)?1:0));
        const auto image=fixture_readback(device,false);const auto at=(size_t(image.height/2)*image.width+image.width/2)*4;
        CHECK(image.bgra[at]>240 && image.bgra[at+1]>240 && image.bgra[at+2]>240);
        for(bool native:{false,true})for(auto& [frame,dump]:device.take_dumps(native))write_png(root/(native?"native.png":"output.png"),dump);
    }
    CHECK(replay_live(tap/"stream.livetap",root/"replay")==1);
    const auto read=[](const auto& path){std::ifstream file(path,std::ios::binary);CHECK(file.is_open());return std::vector<char>((std::istreambuf_iterator<char>(file)),{});};
    CHECK(read(root/"native.png")==read(root/"replay"/"frame-1-native.png"));CHECK(read(root/"output.png")==read(root/"replay"/"frame-1.png"));
}
void corpus(const char* path) {
    std::ifstream file(path,std::ios::binary);CHECK(file.is_open());
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});size_t at=0;
    const auto take=[&](size_t n){CHECK(at<=bytes.size() && n<=bytes.size()-at);const auto result=std::span(bytes).subspan(at,n);at+=n;return result;};
    const auto word=[&]{const auto v=take(4);return uint32_t(v[0])|(uint32_t(v[1])<<8)|(uint32_t(v[2])<<16)|(uint32_t(v[3])<<24);};
    const auto magic=take(8);CHECK(!std::memcmp(magic.data(),"SFRSHPK2",8) && word()==12);
    const auto count=word();uint64_t vertices=0,old_fetches=0,new_fetches=0;
    for(uint32_t i=0;i<count;++i) {
        const auto stage=word();word();const auto ns=word(),nd=word(),np=word(),nr=word();
        const auto source=take(ns);take(nd);take(np);take(nr);if(stage)continue;++vertices;
        for(const auto& f:reflect_vertex_fetches(source))old_fetches+=f.plain_index;
        for(const auto& f:reflect_vertex_fetches(source,true))new_fetches+=f.plain_index;
    }
    CHECK(at==bytes.size() && vertices && new_fetches>old_fetches);
    std::cout<<"L4E corpus vertex_shaders="<<vertices<<" old_fetches="<<old_fetches<<" new_fetches="<<new_fetches<<'\n';
}
int main(int argc,char** argv) try {
    if(argc==4 && std::string_view(argv[1])=="--replay"){CHECK(replay_live(argv[2],argv[3])==1);return 0;}
    if(argc==3 && std::string_view(argv[1])=="--warp"){warp(argv[2]);return 0;}
    if(argc==3 && std::string_view(argv[1])=="--corpus") {
        if(!*argv[2] || !std::filesystem::is_regular_file(argv[2])) {
            std::cout<<"SKIP L4E private corpus: supply SFR_SHADER_PACK\n";return 77;
        }
        corpus(argv[2]);return 0;
    }
    CHECK(argc==1);CHECK(l4e_flags("all")==15 && !l4e_flags("none") && !l4e_flags("off"));
    CHECK(l4e_flags("writer_clean,narrow2")==5);for(auto value:{"","all,writer_clean","stream_pool,","bogus"})rejects([&]{l4e_flags(value);});
    writer_pages();pooled_streams();reflection();writers(false,false);writers(false,true);writers(true,false);
    std::cout<<"L4E CPU checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
