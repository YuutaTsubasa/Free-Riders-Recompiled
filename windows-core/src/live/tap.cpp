// SPDX-License-Identifier: GPL-3.0-or-later
#include "tap.h"
#include "state.h"
#include <xxhash.h>
#include <charconv>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <map>
#include <mutex>
#include <thread>

namespace core::live {
FrameSelection::FrameSelection(std::string_view value,const char* setting) {
    if(value.empty())return;
    const auto fail=[&] {throw std::runtime_error(std::string(setting)+" requires directory,frame[;frame|first-last...] (1..10000 selected frames)");};
    const auto comma=value.find(',');if(comma==value.npos || !comma || comma+1==value.size())fail();
    directory=std::string(value.substr(0,comma));value.remove_prefix(comma+1);
    const auto number=[&](std::string_view v){uint64_t n{};const auto [end,error]=std::from_chars(v.data(),v.data()+v.size(),n);if(error!=std::errc{} || end!=v.data()+v.size() || !n)fail();return n;};
    while(!value.empty()) {
        const auto separator=value.find_first_of(";,");const auto item=value.substr(0,separator);const auto dash=item.find('-');
        const auto first=number(item.substr(0,dash)),last=dash==item.npos?first:number(item.substr(dash+1));
        if(last<first || last-first>=10000 || frames.size()+last-first+1>10000)fail();
        for(auto n=first;;++n){frames.insert(n);if(n==last)break;}
        if(separator==value.npos)break;value.remove_prefix(separator+1);if(value.empty())fail();
    }
}
namespace {
constexpr uint32_t version=4,max_record=288u<<20;
struct Envelope {TapOp op;uint32_t length;uint64_t hash;};
static_assert(sizeof(Envelope)==16 && sizeof(TapEnd)==32);
struct TapClear {uint32_t flags,color,stencil,native_targets,foreign_targets;float depth;Rect clip;uint32_t count;};
static_assert(sizeof(TapClear)==44);
template<class T> void append_value(std::vector<std::byte>& bytes,const T& value) {
    auto raw=std::as_bytes(std::span(&value,1));bytes.insert(bytes.end(),raw.begin(),raw.end());
}
void append_bytes(std::vector<std::byte>& bytes,std::span<const std::byte> extra) {bytes.insert(bytes.end(),extra.begin(),extra.end());}
template<class T> T take(std::span<const std::byte>& bytes) {
    require(bytes.size()>=sizeof(T),"short live tap payload");T value;std::memcpy(&value,bytes.data(),sizeof(value));bytes=bytes.subspan(sizeof(T));return value;
}
struct Reader {
    using Record=std::pair<TapOp,std::vector<std::byte>>;
    std::ifstream file;
    // Optional read-ahead (tap playback): file reads and hashing stay off the thread being timed.
    std::thread ahead;std::mutex lock;std::condition_variable ready,room;std::deque<Record> queue;size_t queued=0;bool stopping=false,ended=false;std::exception_ptr failure;
    explicit Reader(const std::filesystem::path& path):file(path,std::ios::binary) {require(file.is_open(),"cannot open live tap");}
    ~Reader() {stop();}
    void exact(void* out,size_t size) {if(size)file.read(static_cast<char*>(out),size);require(bool(file),"truncated live tap");}
    void start_ahead(size_t limit) {
        ahead=std::thread([this,limit] {
            SetThreadDescription(GetCurrentThread(),L"Core tap read-ahead");
            try {
                for(;;) {
                    auto r=read();const bool done=r.first==TapOp::done;const size_t size=r.second.size()+sizeof(Envelope);
                    std::unique_lock guard(lock);room.wait(guard,[&]{return stopping || queued<limit;});if(stopping)return;
                    queue.push_back(std::move(r));queued+=size;ready.notify_one();
                    if(done){ended=true;return;}
                }
            } catch(...) {std::lock_guard guard(lock);failure=std::current_exception();ready.notify_one();}
        });
    }
    void stop() {
        if(!ahead.joinable())return;
        {std::lock_guard guard(lock);stopping=true;}room.notify_all();ahead.join();
    }
    Record next() {
        if(!ahead.joinable())return read();
        std::unique_lock guard(lock);ready.wait(guard,[&]{return !queue.empty() || failure;});
        if(queue.empty())std::rethrow_exception(failure);
        auto r=std::move(queue.front());queue.pop_front();queued-=r.second.size()+sizeof(Envelope);room.notify_one();return r;
    }
    Record read() {
        Envelope e;exact(&e,sizeof(e));require(e.length<=max_record,"live tap record exceeds limit");
        require(e.op>=TapOp::recorder && e.op<=TapOp::write,"unknown live tap record");
        std::vector<std::byte> data(e.length);exact(data.data(),data.size());require(XXH3_64bits(data.data(),data.size())==e.hash,"live tap record hash mismatch");return {e.op,std::move(data)};
    }
};
}
StreamTap::StreamTap(std::string_view setting,const Options& options):selection_(setting,"CORE_LIVE_TAP") {
    require(!selection_.frames.empty(),"empty live tap selection");std::filesystem::create_directories(selection_.directory);
    const auto path=selection_.directory/"stream.livetap.tmp";
    require(!std::filesystem::exists(path) && !std::filesystem::exists(selection_.directory/"stream.livetap"),"live tap destination already exists");
    file_.open(path,std::ios::binary|std::ios::trunc);file_.exceptions(std::ios::badbit|std::ios::failbit);
    file_.write("SFRL2TAP",8);
    const std::array<uint32_t,12> header{version,sfr::shaders::translator_version,sizeof(capture::Command),options.scale_x.numerator,options.scale_y.numerator,options.width,options.height,options.debug.value_or(0),
        // Word 8: bit 0 diagnostics, bits 8..15 anisotropy, bits 16..23 shadow scale, bits 24..27 MSAA, bits 28..29 transparency AA (0 in older taps).
        uint32_t(options.texture_diagnostics)|(options.anisotropy<<8)|(options.shadow_scale<<16)|(options.msaa<<24)|(uint32_t(options.transparency_aa)<<28),
        // Word 9 (reserved, 0 in older taps): the guest logical width when it is not 1280 (W1 widescreen).
        options.guest_width==1280?0u:options.guest_width,options.scale_x.denominator,options.scale_y.denominator};
    file_.write(reinterpret_cast<const char*>(header.data()),sizeof(header));
}
void StreamTap::append(TapOp op,std::span<const std::byte> bytes) {
    if(finished_)return;require(bytes.size()<=max_record,"live tap record exceeds limit");
    const Envelope e{op,uint32_t(bytes.size()),XXH3_64bits(bytes.data(),bytes.size())};file_.write(reinterpret_cast<const char*>(&e),sizeof(e));
    if(!bytes.empty())file_.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
}
void StreamTap::record(const RecordedBatch& batch) {
    if(finished_)return;
    std::vector<std::byte> data;const std::array<uint32_t,2> sizes{uint32_t(batch.commands.size()),uint32_t(batch.bytes.size())};append_value(data,sizes);
    append_bytes(data,std::as_bytes(batch.commands));append_bytes(data,batch.bytes);append(TapOp::recorder,data);
}
void StreamTap::clear(const Clear& c) {
    if(finished_)return;
    std::vector<std::byte> data;append_value(data,TapClear{c.flags,c.color,c.stencil,c.native_targets,c.foreign_targets,c.depth,c.clip,uint32_t(c.rectangles.size())});
    append_bytes(data,std::as_bytes(c.rectangles));append(TapOp::clear,data);
}
void StreamTap::resize(uint32_t w,uint32_t h) {const std::array<uint32_t,2> size{w,h};append(TapOp::resize,std::as_bytes(std::span(size)));}
void StreamTap::end(const TapEnd& input) {auto e=input;e.selected=selection_.frames.contains(e.frame);append(TapOp::end_frame,std::as_bytes(std::span(&e,1)));}
void StreamTap::read(uint32_t address,uint32_t length,std::span<const std::byte> bytes,bool success) {
    if(finished_)return;
    std::vector<std::byte> data;append_value(data,std::array<uint32_t,3>{address,length,uint32_t(success)});append_bytes(data,bytes);append(TapOp::read,data);
}
void StreamTap::memory_lock(uint32_t address,uint32_t length) {const std::array<uint32_t,2> range{address,length};append(TapOp::memory_lock,std::as_bytes(std::span(range)));}
void StreamTap::write(uint32_t address,uint64_t generation,std::span<const std::byte> bytes) {
    std::vector<std::byte> data;append_value(data,std::array<uint32_t,2>{address,uint32_t(bytes.size())});append_value(data,generation);append_bytes(data,bytes);append(TapOp::write,data);
}
void StreamTap::finish(uint64_t frame) {
    if(finished_ || frame!=*selection_.frames.rbegin())return;
    append(TapOp::done,{});file_.close();finished_=true;
    const auto from=selection_.directory/"stream.livetap.tmp",to=selection_.directory/"stream.livetap";
    require(MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_WRITE_THROUGH)!=0,"cannot finalize live tap");
}
namespace {
double steady_ms() {return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
// Logic pacing for real-time playback: high-resolution waitable timer, then a short spin; window messages keep flowing.
struct LogicClock {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    ~LogicClock(){if(timer)CloseHandle(timer);}
    void until(double target,Device& device) {
        for(;;) {
            device.messages();const DWORD present_due=device.service();
            const double left=target-steady_ms();if(left<=0)return;
            const double step=std::min(left,present_due==INFINITE?left:double(present_due)+0.05);
            if(step>1.2 && timer) {
                LARGE_INTEGER due;due.QuadPart=-LONGLONG((step-1.0)*10000.0);
                if(SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)){MsgWaitForMultipleObjectsEx(1,&timer,DWORD(left)+20,QS_ALLINPUT,MWMO_INPUTAVAILABLE);continue;}
            }
            YieldProcessor();
        }
    }
};
double percentile(std::vector<double> v,double q) {
    if(v.empty())return 0;std::sort(v.begin(),v.end());return v[std::min(v.size()-1,size_t(q*double(v.size()-1)+0.5))];
}
}
size_t replay_live(const std::filesystem::path& input,const std::filesystem::path& output,bool warp,const ReplayPlay* play) {
    Reader reader(input);char magic[8];reader.exact(magic,8);require(std::memcmp(magic,"SFRL2TAP",8)==0,"invalid live tap magic");
    std::array<uint32_t,12> header{};reader.exact(header.data(),3*sizeof(uint32_t));
    require(header[0]==version && header[1]==sfr::shaders::translator_version && header[2]==sizeof(capture::Command),"incompatible live tap ABI");
    reader.exact(header.data()+3,9*sizeof(uint32_t));
    const Scale sx(header[3],header[10]),sy(header[4],header[11]);
    const uint32_t logical=header[9]?header[9]:1280;
    require(logical>1280?logical<=8192:!header[9],"invalid live tap logical width");
    require(sx==sx.fitted(logical) && sy==sy.fitted(720),"invalid live tap scale");
    require(header[5] && header[5]<=16384 && header[6] && header[6]<=16384 && !(header[8]&~0x3FFFFF01u) && !(header[7]&~127u),"invalid live tap options");
    const uint32_t anisotropy=(header[8]>>8)&255,shadow_scale=(header[8]>>16)&255,msaa=(header[8]>>24)&15,transparency_aa=(header[8]>>28)&3;
    require(anisotropy<=16 && !(anisotropy&(anisotropy-1)) && anisotropy!=1,"invalid live tap anisotropy");
    require(shadow_scale<=4 && shadow_scale!=3,"invalid live tap shadow scale");
    require(transparency_aa!=2,"live tap transparency AA 2 (NOBLEND) was removed");
    require(msaa==0 || msaa==2 || msaa==4 || msaa==8,"invalid live tap MSAA");
    Options options;options.guest_width=logical;options.warp=warp;options.window=options.vsync=false;options.deterministic=true;options.scale_x=sx;options.scale_y=sy;options.width=header[5];options.height=header[6];options.debug=header[7];options.texture_diagnostics=(header[8]&1)!=0;options.anisotropy=anisotropy;options.shadow_scale=shadow_scale;options.msaa=msaa;options.transparency_aa=transparency_aa;
    if(play){options.window=true;options.vsync=play->vsync;options.width=play->width;options.height=play->height;options.interp=play->interp;options.present_log=true;}
    options.texture_reader=[&](uint32_t address,uint32_t length) {
        auto [op,owned]=reader.next();require(op==TapOp::read,"live tap guest-read order mismatch");std::span<const std::byte> bytes=owned;
        auto info=take<std::array<uint32_t,3>>(bytes);require(info[0]==address && info[1]==length && info[2]<=1,"live tap guest-read range mismatch");
        if(!info[2]){require(bytes.empty(),"live tap failed-read payload");throw TextureReadUnavailable("captured guest texture read failure");}
        require(bytes.size()==length,"live tap guest-read length mismatch");return std::vector<std::byte>(bytes.begin(),bytes.end());
    };
    options.texture_writer=[&](uint32_t address,uint64_t generation,std::span<const std::byte> written) {
        auto [op,owned]=reader.next();require(op==TapOp::write,"live tap guest-write order mismatch");std::span<const std::byte> bytes=owned;
        const auto info=take<std::array<uint32_t,2>>(bytes);
        const auto expected_generation=take<uint64_t>(bytes);
        require(info[0]==address && info[1]==written.size() && generation==expected_generation && std::ranges::equal(bytes,written),"live tap guest-write content mismatch");
    };
    // Optional extra dump frames (same syntax as the tap selection, directory ignored): CORE_LIVE_REPLAY_DUMP=x,620-740
    std::set<uint64_t> extra_dumps;
    if(const char* extra=std::getenv("CORE_LIVE_REPLAY_DUMP");extra && *extra)extra_dumps=FrameSelection(extra,"CORE_LIVE_REPLAY_DUMP").frames;
    if(play && play->prefetch)reader.start_ahead(size_t(512)<<20);
    Device device(options);device.prepare();size_t selected=0;uint64_t last_frame=0;
    const auto write_dumps=[&] {
        for(bool native:{false,true})for(auto& [frame,image]:device.take_dumps(native))
            write_png(output/(dump_stem(frame)+(native?"-native.png":".png")),image);
    };
    // Real-time playback state.
    LogicClock clock;double logic_start=0;uint64_t paced=0;bool playing=false;
    std::vector<Timing> timings;std::vector<PresentRecord> presents;
    if(play && play->from>1)device.interp_enable(false);
    const auto collect=[&] {
        if(!play)return;
        for(auto& t:device.poll())timings.push_back(t);
        for(auto& r:device.take_presents())presents.push_back(r);
    };
    const auto finish_play=[&] {
        if(!play)return;
        device.drain();collect();std::filesystem::create_directories(output);
        std::ofstream pc(output/"presents.csv");pc<<"frame,kind,time_ms,interval_ms,render_ms,reason,ready_ms,slot_ms,arrival_ms\n";
        std::vector<double> intervals,real_intervals;std::map<uint32_t,uint64_t> kinds;std::map<uint8_t,uint64_t> reasons;
        double previous=-1,previous_real=-1;
        for(auto& r:presents) {
            const bool counted=r.frame>=std::max<uint64_t>(play->from,1)+2;
            const double interval=previous<0?0:r.time_ms-previous;
            pc<<r.frame<<','<<r.kind<<','<<std::fixed<<r.time_ms<<','<<interval<<','<<r.render_ms<<','<<unsigned(r.reason)<<','<<r.ready_ms<<','<<r.slot_ms<<','<<r.arrival_ms<<'\n';
            if(counted){intervals.push_back(interval);++kinds[r.kind];if(r.kind==0){++reasons[r.reason];if(previous_real>=0)real_intervals.push_back(r.time_ms-previous_real);}}
            previous=r.time_ms;if(r.kind==0)previous_real=r.time_ms;
        }
        std::ofstream fc(output/"frames.csv");fc<<"frame,render_ms,gpu_ms,present_ms,draws_submitted,interp_frames,interp_ms,interp_fallbacks\n";
        std::vector<double> interp_ms;uint64_t blends=0,fallbacks=0;
        for(auto& t:timings) {
            fc<<t.frame<<','<<t.render_ms<<','<<t.gpu_ms<<','<<t.present_ms<<','<<t.draws_submitted<<','<<t.interp_frames<<','<<t.interp_ms<<','<<t.interp_fallbacks<<'\n';
            if(t.frame>=play->from){blends+=t.interp_frames;fallbacks+=t.interp_fallbacks;if(t.interp_frames)interp_ms.push_back(t.interp_ms/double(t.interp_frames));}
        }
        double mean=0,sq=0;for(auto v:intervals){mean+=v;sq+=v*v;}
        if(!intervals.empty()){mean/=double(intervals.size());sq=std::sqrt(std::max(0.0,sq/double(intervals.size())-mean*mean));}
        char line[1024];
        std::snprintf(line,sizeof(line),"interp=%u presents=%zu interval_ms mean=%.3f sd=%.3f p50=%.3f p5=%.3f p95=%.3f p99=%.3f max=%.3f | real_interval p50=%.3f p99=%.3f max=%.3f | blends=%llu fallback_slots=%llu interp_ms_per_image p50=%.3f p95=%.3f max=%.3f\n",
            device.interp_mode(),intervals.size(),mean,sq,percentile(intervals,0.5),percentile(intervals,0.05),percentile(intervals,0.95),percentile(intervals,0.99),
            intervals.empty()?0:*std::max_element(intervals.begin(),intervals.end()),percentile(real_intervals,0.5),percentile(real_intervals,0.99),
            real_intervals.empty()?0:*std::max_element(real_intervals.begin(),real_intervals.end()),blends,fallbacks,percentile(interp_ms,0.5),percentile(interp_ms,0.95),
            interp_ms.empty()?0:*std::max_element(interp_ms.begin(),interp_ms.end()));
        std::ofstream sf(output/"summary.txt");sf<<line;std::fputs(line,stdout);
        std::string kinds_line="kinds:";for(auto [k,n]:kinds)kinds_line+=" "+std::to_string(k)+"="+std::to_string(n);
        kinds_line+=" | real-frame reasons:";
        static constexpr const char* names[]={"blend","no_previous","resized","pairing","camera_cut","camera_accel","fov_accel","not_racing"};
        for(auto [r,n]:reasons)kinds_line+=" "+std::string(r<std::size(names)?names[r]:"?")+"="+std::to_string(n);
        sf<<kinds_line<<'\n';std::puts(kinds_line.c_str());
    };
    for(;;) {
        auto [op,owned]=reader.next();std::span<const std::byte> bytes=owned;
        switch(op) {
        case TapOp::memory_lock:{const auto range=take<std::array<uint32_t,2>>(bytes);require(bytes.empty(),"live tap memory Lock extent");device.readback_memory(range[0],range[1]);break;}
        case TapOp::recorder:{auto size=take<std::array<uint32_t,2>>(bytes);require(uint64_t(size[0])*sizeof(capture::Command)+size[1]==bytes.size(),"live tap command extent");
            std::vector<capture::Command> commands(size[0]);if(size[0])std::memcpy(commands.data(),bytes.data(),commands.size()*sizeof(capture::Command));
            device.record({commands,bytes.subspan(commands.size()*sizeof(capture::Command))});break;}
        case TapOp::clear:{auto c=take<TapClear>(bytes);require(uint64_t(c.count)*sizeof(Rect)==bytes.size(),"live tap clear extent");
            std::vector<Rect> rectangles(c.count);if(c.count)std::memcpy(rectangles.data(),bytes.data(),bytes.size());
            device.clear({c.flags,c.color,c.stencil,c.native_targets,c.foreign_targets,c.depth,c.clip,rectangles});break;}
        case TapOp::resize:{auto size=take<std::array<uint32_t,2>>(bytes);require(bytes.empty(),"live tap resize extent");device.resize(size[0],size[1]);break;}
        case TapOp::end_frame:{const auto e=take<TapEnd>(bytes);require(bytes.empty() && e.frame>last_frame && e.selected<=1 && !e.reserved,"live tap frame ordering");last_frame=e.frame;
            if(!play) {
                const bool dump=e.selected!=0 || extra_dumps.contains(e.frame);
                device.output_size(e.width,e.height);device.end_frame(e.frame,e.shown_width,e.shown_height,dump);
                if(dump){std::filesystem::create_directories(output);device.drain();write_dumps();++selected;}device.poll();break;
            }
            const bool dump=play->dump.empty()?e.selected!=0:play->dump.contains(e.frame);
            if(!playing && e.frame+1>=play->from){device.interp_enable(true);playing=true;}
            {const uint64_t first=play->racing_first?play->racing_first:std::max<uint64_t>(play->from,1),last=play->racing_last?play->racing_last:UINT64_MAX;
                device.frame_racing(e.frame>=first && e.frame<=last);}
            device.end_frame(e.frame,e.shown_width,e.shown_height,dump);
            if(dump){std::filesystem::create_directories(output);device.drain();write_dumps();++selected;}
            collect();
            if(device.closed() || (play->until && e.frame>=play->until)){finish_play();write_dumps();return std::max<size_t>(selected,1);}
            if(playing) {
                // Logic frame e.frame+1 starts 16.667 ms after the previous one; resynchronise after a long stall.
                const double now=steady_ms();
                if(!paced || now-(logic_start+double(paced)*1000.0/60)>100){logic_start=now;paced=0;}
                ++paced;clock.until(logic_start+double(paced)*1000.0/60,device);
            }
            if(e.frame%600==0)std::printf("tap playback frame %llu\n",e.frame);
            break;}
        case TapOp::done:
            reader.stop();
            require(bytes.empty() && reader.file.peek()==std::char_traits<char>::eof(),"invalid live tap footer");
            if(!play)require(selected!=0,"invalid live tap footer");
            device.drain();write_dumps();finish_play();return std::max<size_t>(selected,play?1:0);
        default:throw std::runtime_error("unconsumed live tap guest read");
        }
    }
}
}
