// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/recorder.h"
#include "live/commands.h"
#include "live/state.h"
#include <iostream>
#include <thread>

using namespace core::live;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}
const bool presize=tail1_flags()&tail1_presize,adaptive=tail1_flags()&tail1_hash_adaptive,edges=tail1_flags()&tail1_writer_edges;

void flags() {
    CHECK(tail1_flags("all")==7 && !tail1_flags("none") && !tail1_flags("off"));
    CHECK(tail1_flags("presize,writer_edges")==5 && tail1_flags("hash_adaptive")==2);
    for(auto value:{"","all,presize","presize,","bogus"})rejects([&]{tail1_flags(value);});
}
void policy() {
    HashPolicy p;
    for(uint64_t f=10;f<10+HashPolicy::window;++f)CHECK(p.active(f));
    CHECK(!p.active(10+HashPolicy::window));                    // A window without hits pauses hashing ...
    CHECK(!p.active(10+2*HashPolicy::window-1));
    CHECK(p.active(10+2*HashPolicy::window));                   // ... for one window, then probes again.
    p.hit();CHECK(p.active(10+3*HashPolicy::window));           // A probe with a hit keeps hashing.
    CHECK(!p.active(10+4*HashPolicy::window));
    CHECK(p.active(10+50*HashPolicy::window));                  // A long gap always ends in a probe.

    BurstHighWater w;
    CHECK(!w.target(0));w.observe(3,5u<<20);CHECK(w.target(4)==(5u<<20));
    w.observe(10,2u<<20);CHECK(w.target(BurstHighWater::window+1)==(5u<<20)); // Previous window still counts.
    CHECK(w.target(3*BurstHighWater::window)==0);                            // Two quiet windows forget it.
}
void stream_presize() {
    // A burst stream that grows while holding bytes jumps to the last burst's class in one step.
    if(!(l4e_flags()&l4e_stream_pool))return;
    const std::vector<std::byte> chunk(100u<<10,std::byte{1}),big((5u<<20)+3,std::byte{2}),mid((1u<<20)+5,std::byte{3});
    {
        c::Stream burst;burst.push(c::Op::bytes,0,0,chunk);burst.push(c::Op::bytes,0,0,big);
        CHECK(burst.data.size()==chunk.size()+big.size());burst.reset();   // Final burst size is observed on reset.
    }
    c::Stream next;next.push(c::Op::bytes,0,0,chunk);
    const auto before=next.data.capacity();next.push(c::Op::bytes,0,0,mid);
    CHECK(std::ranges::equal(next.payload(next.commands[0]),chunk) && std::ranges::equal(next.payload(next.commands[1]),mid));
    if(presize)CHECK(next.data.capacity()>=chunk.size()+big.size() && next.presized==1);
    else CHECK(next.data.capacity()<chunk.size()+big.size() && !next.presized);
    CHECK(next.data.capacity()>before);
    // Small streams never take the burst class.
    c::Stream quiet;quiet.push(c::Op::bytes,0,0,chunk);quiet.push(c::Op::bytes,0,0,chunk);
    CHECK(quiet.data.capacity()<(1u<<20) && !quiet.presized);
    // Append carries the counter like grows.
    c::Stream sum;sum.append(next);CHECK(sum.presized==next.presized);
}
size_t checks(const c::Stream& s){size_t n=0;for(auto command:s.commands)n+=command.type==c::Op::check && command.value==3;return n;}
size_t bytes_sent(const c::Stream& s){size_t n=0;for(auto command:s.commands)if(command.type==c::Op::bytes)n+=command.length;return n;}
void hash_skip() {
    // Equal dirty pages are skipped by hash only while the adaptive policy is hashing; otherwise they are copied.
    GuestMemory memory;c::Recorder recorder(memory,true);
    const uint32_t length=4*4096;const auto address=memory.allocate_physical(length);const auto life=memory.physical_lifetime(address,length);
    std::vector<std::byte> bytes(length,std::byte{0x44});memory.write(address,bytes.data(),bytes.size());
    const auto redirty=[&] {
        recorder.stream.reset();memory.write(address,bytes.data(),bytes.size());recorder.poll();
        recorder.physical(address,length,life);
    };
    recorder.frame=100;recorder.physical(address,length,life);CHECK(bytes_sent(recorder.stream)==length);
    redirty();CHECK(checks(recorder.stream)==4 && !bytes_sent(recorder.stream));          // Window 1: four hits.
    recorder.frame+=HashPolicy::window;redirty();CHECK(checks(recorder.stream)==4);       // Hits keep hashing.
    // A window with no equal pages: the bytes change every time.
    recorder.frame+=HashPolicy::window;
    bytes.assign(length,std::byte{0x55});redirty();CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length);
    recorder.frame+=HashPolicy::window;recorder.recording={};
    redirty();
    if(adaptive) {
        CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length && recorder.recording.rec_hash_skipped_pages==8);
        CHECK(!recorder.recording.rec_hash_pages);
    } else CHECK(checks(recorder.stream)==4 && !recorder.recording.rec_hash_skipped_pages);
    // The paused window sent pages without hashes; the probe window re-learns them and then skips again.
    recorder.frame+=HashPolicy::window;redirty();
    if(adaptive){CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length);redirty();}
    CHECK(checks(recorder.stream)==4 && !bytes_sent(recorder.stream));
    // Bytes sent while paused drop the old hash: returning to the hashed content later must copy, not skip.
    recorder.frame+=HashPolicy::window;bytes.assign(length,std::byte{0x77});redirty();   // hashing, no hits: H77 learned
    CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length);
    recorder.frame+=HashPolicy::window;bytes.assign(length,std::byte{0x55});redirty();   // paused if adaptive
    CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length);
    recorder.frame+=HashPolicy::window;bytes.assign(length,std::byte{0x77});redirty();   // probe
    if(adaptive)CHECK(!checks(recorder.stream) && bytes_sent(recorder.stream)==length);  // stale H77 must not match
}
void put_word(GuestMemory& memory,uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);}
void writer_edges() {
    const bool clean=l4e_flags()&l4e_writer_clean,widen=clean && edges;
    GuestMemory memory;c::Recorder recorder(memory,true);c::Stream mailbox;
    const uint32_t length=3*4096;const auto address=memory.allocate_physical(length);const auto life=memory.physical_lifetime(address,length);
    std::vector<std::byte> bytes(length,std::byte{0x31});memory.write(address,bytes.data(),length);
    recorder.physical(address,length,life);recorder.stream.reset();recorder.poll();
    // A store outside the writer range but before its snapshot travels in the widened snapshot.
    put_word(memory,address+16,0xCAFEF00D);
    std::vector<std::byte> owned(length-200,std::byte{0x52});memory.write(address+100,owned.data(),owned.size());
    recorder.recording={};recorder.writer(address+100,length-200,life.generation,mailbox);
    const auto command=mailbox.commands.back();const auto payload=mailbox.payload(command);
    if(widen) {
        CHECK(command.address==address && command.length==length && be_word(payload,16)==0xCAFEF00D);
        CHECK(recorder.recording.rec_writer_edge_pages==2 && recorder.recording.rec_writer_edge_bytes==200);
        CHECK(recorder.recording.rec_writer_pages_cleared==3);
    } else CHECK(command.address==address+100 && command.length==length-200 && !recorder.recording.rec_writer_edge_pages);
    recorder.completed(life,command.address,command.length);                              // as the mailbox drain does
    // A store after the snapshot, outside the original range, stays watched in every mode.
    put_word(memory,address+length-8,0x0BADBEEF);recorder.poll();
    CHECK(recorder.pending_bytes(address+length-4096,4096,life)>0);
    CHECK((recorder.pending_bytes(address,4096,life)>0)==!widen);  // Old mode re-dirties the head page it already sent.
    recorder.stream.reset();recorder.physical(address,length,life);
    bool late=false,head=false;
    for(auto cmd:recorder.stream.commands)if(cmd.type==c::Op::bytes) {
        const auto p=recorder.stream.payload(cmd);
        if(cmd.address<=address+length-8 && cmd.address+cmd.length>=address+length-4)late=be_word(p,address+length-8-cmd.address)==0xBADBEEF;
        if(cmd.address<=address+16 && cmd.address+cmd.length>=address+20)head=be_word(p,address+16-cmd.address)==0xCAFEF00D;
    }
    CHECK(late && head!=widen);
    // A writer inside one page widens to that page once.
    mailbox.reset();recorder.recording={};recorder.writer(address+4096+10,20,life.generation,mailbox);
    if(widen)CHECK(mailbox.commands.back().address==address+4096 && mailbox.commands.back().length==4096 && recorder.recording.rec_writer_edge_pages==1);
    else CHECK(mailbox.commands.back().length==20);
    // Bytes never sent (not known) are never widened into: they may be data the guest CPU does not own.
    const auto fresh=memory.allocate_physical(2*4096);const auto fresh_life=memory.physical_lifetime(fresh,2*4096);
    mailbox.reset();recorder.recording={};recorder.writer(fresh+100,4096,fresh_life.generation,mailbox);
    CHECK(mailbox.commands.back().address==fresh+100 && mailbox.commands.back().length==4096 && !recorder.recording.rec_writer_edge_pages);
    // Adjacent ranges of one ring finish share a page: the page is widened once, then the next range sends itself.
    recorder.poll();memory.write(address,bytes.data(),length);mailbox.reset();recorder.recording={};
    recorder.writer(address+100,4096,life.generation,mailbox);recorder.completed(life,mailbox.commands.back().address,mailbox.commands.back().length);
    recorder.writer(address+4196,50,life.generation,mailbox);recorder.completed(life,mailbox.commands.back().address,mailbox.commands.back().length);
    if(widen)CHECK(mailbox.commands[0].length==8192 && mailbox.commands.back().address==address+4196 && mailbox.commands.back().length==50 && recorder.recording.rec_writer_edge_pages==2);
    recorder.poll();
    CHECK((recorder.pending_bytes(address,8192,life)==0)==widen);
}
int main(int argc,char**) try {
    CHECK(argc==1);
    flags();policy();stream_presize();hash_skip();writer_edges();
    std::cout<<"TAIL1 CPU checks passed flags="<<tail1_flags()<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
