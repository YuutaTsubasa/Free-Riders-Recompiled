// SPDX-License-Identifier: GPL-3.0-or-later
// B10 SMOOTH-LOAD. No arguments: hold rules, lane rules and the production PsoJobs / TextureDecodeJobs on real threads.
// --hold, --hold-off, --hold-interp, --hold-deterministic: the hold on WARP with a delayed PSO compile.
// --time: images, ratios and pacing with the display rate overridden, windowless.
#include "live/smooth_load.h"
#include "live/pso_jobs.h"
#include "live/texture_jobs.h"
#include "live/boot2.h"
#include "live/preparation_screen.h"
#include "live/pso_library.h"
#include "input_script.h"
#include "live_shader_fixture.h"
#include <TlHelp32.h>
#include <iostream>
#include <latch>

using namespace core::live;
using namespace sfr::shaders;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F f) {bool threw=false;try{f();}catch(const std::exception&){threw=true;}CHECK(threw);}
static void setting(const char* name,const std::string& value) {CHECK(!_putenv_s(name,value.c_str()));}
using namespace std::chrono_literals;
static bool eventually(auto condition) {for(int i=0;i<500 && !condition();++i)Sleep(10);return condition();}

static void hold_rules() {
    CHECK(hold_partial_enabled("on") && !hold_partial_enabled("off"));
    for(auto bad:{"","1","ON"})rejects([&]{hold_partial_enabled(bad);});
    setting("CORE_LIVE_HOLD_PARTIAL","");CHECK(hold_partial_config());
    setting("CORE_LIVE_HOLD_PARTIAL","off");CHECK(!hold_partial_config());
    setting("CORE_LIVE_HOLD_PARTIAL","maybe");rejects([]{hold_partial_config();});setting("CORE_LIVE_HOLD_PARTIAL","");
    setting("CORE_LIVE_HOLD_MAX_MS","");CHECK(hold_limit_config()==10000);
    setting("CORE_LIVE_HOLD_MAX_MS","off");CHECK(hold_limit_config()==0);
    setting("CORE_LIVE_HOLD_MAX_MS","x");rejects([]{hold_limit_config();});setting("CORE_LIVE_HOLD_MAX_MS","");
    const double limit=1000;
    {   PresentHold h; // Frames before anything was drawn: boot image, whether empty or partial, never the frame.
        auto d=h.decide(true,0,0,0,limit);CHECK(d.show==HoldShow::boot_image && !d.keep && !d.expired);
        d=h.decide(true,3,0,10,limit);CHECK(d.show==HoldShow::boot_image && !d.keep);
        d=h.decide(true,3,5,20,limit);CHECK(d.show==HoldShow::boot_image && !d.keep && !h.have_image());
        d=h.decide(true,0,5,30,limit);CHECK(d.show==HoldShow::frame && d.keep && h.have_image()); // First complete frame.
        d=h.decide(true,1,5,40,limit);CHECK(d.show==HoldShow::last_complete && !d.keep);          // Partial: repeat.
        d=h.decide(true,0,5,50,limit);CHECK(d.show==HoldShow::frame && d.keep);                   // Complete again.
        d=h.decide(true,0,0,60,limit);CHECK(d.show==HoldShow::frame && d.keep);                   // The game's own empty frame.
        d=h.decide(false,9,9,70,limit);CHECK(d.show==HoldShow::frame && !d.keep);                 // Race: as before, no copy.
        d=h.decide(false,0,9,80,limit);CHECK(d.show==HoldShow::frame && !d.keep);
        d=h.decide(true,1,9,90,limit);CHECK(d.show==HoldShow::last_complete);                     // Back outside: still has an image.
    }
    {   PresentHold h; // The limit fails open once per run of partial frames; a complete frame rearms it.
        h.decide(true,0,1,0,limit);
        CHECK(h.decide(true,1,1,100,limit).show==HoldShow::last_complete);
        CHECK(h.decide(true,1,1,1099,limit).show==HoldShow::last_complete);
        auto d=h.decide(true,1,1,1100,limit);CHECK(d.show==HoldShow::frame && d.expired && !d.keep);
        d=h.decide(true,1,1,1200,limit);CHECK(d.show==HoldShow::frame && d.expired);
        d=h.decide(true,0,1,1300,limit);CHECK(d.show==HoldShow::frame && d.keep && !d.expired);
        CHECK(h.decide(true,1,1,1400,limit).show==HoldShow::last_complete);
        CHECK(h.decide(true,1,1,99999,0).show==HoldShow::last_complete); // Limit 0: no limit.
    }
    CHECK(present_held_value(HoldShow::frame)==0 && present_held_value(HoldShow::last_complete)==1 && present_held_value(HoldShow::boot_image)==2);
    HoldTotals totals;for(uint64_t v:{0,2,2,1,0,1,0,0,1,1,1,1,0})totals.add(v);
    CHECK(totals.held==7-1 && totals.boot==2 && totals.runs==3 && totals.longest==4);
}
static void lane_rules() {
    CHECK(anim_lane_cap(6)==4 && anim_lane_cap(4)==2 && anim_lane_cap(3)==1 && anim_lane_cap(2)==1 && anim_lane_cap(1)==1 && anim_lane_cap(16)==14);
    const auto machine=[](uint32_t cores,uint32_t threads){std::vector<LogicalCpu> out;
        for(uint32_t c=0;c<cores;++c)for(uint32_t t=0;t<threads;++t)out.push_back({256+c*threads+t,c,c*threads+t});return out;};
    using Ids=std::vector<ULONG>;
    {   const auto cpus=machine(6,2); // i7-6850K: cores 0 and 1 stay free, one logical CPU per lane, decode on the siblings.
        CHECK(physical_cores(cpus)==6);
        const auto plan=anim_cpu_plan(cpus,4);
        CHECK((plan.lanes==Ids{260,262,264,266}) && (plan.decode==Ids{261,263,265,267}));
        const auto two=anim_cpu_plan(cpus,2);CHECK((two.lanes==Ids{264,266}) && (two.decode==Ids{265,267}));
    }
    {   const auto plan=anim_cpu_plan(machine(6,1),4);CHECK((plan.lanes==Ids{258,259,260,261}) && plan.decode==plan.lanes); }
    {   auto cpus=machine(4,2);std::reverse(cpus.begin(),cpus.end());const auto plan=anim_cpu_plan(cpus,2);CHECK((plan.lanes==Ids{260,262}) && (plan.decode==Ids{261,263})); }
    CHECK(anim_cpu_plan(machine(6,2),5).lanes.empty() && anim_cpu_plan(machine(2,2),1).lanes.empty()); // Would touch the reserved cores.
    CHECK(anim_cpu_plan(machine(6,2),0).lanes.empty() && anim_cpu_plan({},1).lanes.empty());
    setting("CORE_LIVE_PSO_ANIM_LANES","");setting("CORE_LIVE_PSO_ANIM_CPUSETS","");
    const auto cpus=system_cpus();const auto base=anim_policy();
    CHECK(!cpus.empty() && base.physical==physical_cores(cpus) && base.lanes==anim_lane_cap(base.physical));
    std::cout<<"machine: logical="<<cpus.size()<<" physical="<<base.physical<<" default lanes="<<base.lanes<<" placed="<<base.cpus.lanes.size()<<std::endl;
    setting("CORE_LIVE_PSO_ANIM_LANES","3");CHECK(anim_policy().lanes==3);
    setting("CORE_LIVE_PSO_ANIM_LANES","0");{const auto p=anim_policy();CHECK(!p.lanes && p.cpus.lanes.empty());}
    setting("CORE_LIVE_PSO_ANIM_LANES","off");CHECK(!anim_policy().lanes);
    for(auto bad:{"x","65","-1"}){setting("CORE_LIVE_PSO_ANIM_LANES",bad);rejects([]{anim_policy();});}
    setting("CORE_LIVE_PSO_ANIM_LANES","1");setting("CORE_LIVE_PSO_ANIM_CPUSETS","off");{const auto p=anim_policy();CHECK(p.lanes==1 && p.cpus.lanes.empty());}
    setting("CORE_LIVE_PSO_ANIM_CPUSETS","maybe");rejects([]{anim_policy();});setting("CORE_LIVE_PSO_ANIM_CPUSETS","");
}
// A boot image has no cancel hint and no empty counter, and stays inside the output.
static void boot_image_rules() {
    const auto count=[](size_t done,size_t total,bool interactive){size_t rectangles=0;
        draw_preparation(1280,720,done,total,false,[&](const std::array<float,4>&,std::span<const D3D12_RECT> rects) {
            for(auto r:rects)CHECK(r.left>=0 && r.top>=0 && r.right<=1280 && r.bottom<=720);rectangles+=rects.size();},interactive);return rectangles;};
    CHECK(count(0,0,false)<count(0,0,true) && count(7,7,false)<count(7,7,true) && count(0,0,false)<count(7,7,false));
}
// What the production queue does under each policy. Jobs report the most lanes seen running and their priority.
struct Probe {
    std::atomic<int> running{0},peak{0},entered{0};
    std::atomic<int> priority{THREAD_PRIORITY_ERROR_RETURN};
    std::promise<void> release;std::shared_future<void> gate=release.get_future().share();
    std::mutex mutex;std::vector<ULONG> selected;
    auto job() {return [this] {
        const int now=++running;int seen=peak.load();while(now>seen && !peak.compare_exchange_weak(seen,now)){}
        priority=GetThreadPriority(GetCurrentThread());
        {ULONG ids[64];ULONG count=0;GetThreadSelectedCpuSets(GetCurrentThread(),ids,64,&count);std::lock_guard lock(mutex);selected.assign(ids,ids+count);}
        ++entered;gate.wait();--running;
    };}
};
static void lanes_under(const char* lanes,auto body) {setting("CORE_LIVE_PSO_ANIM_LANES",lanes);setting("CORE_LIVE_PSO1","all");setting("CORE_LIVE_LOADHOOK","on");body();}
static void jobs_policy() {
    const auto configured=[]{L4BConfig c;c.workers=6;c.play_workers=3;return c;};
    const auto submit=[](PsoJobs& jobs,Probe& probe,int count,const char* prefix,bool low=false,bool warm=false) {
        std::vector<std::shared_future<void>> futures;
        for(int i=0;i<count;++i)futures.push_back(jobs.submit(std::string(prefix)+std::to_string(i),true,probe.job(),low,warm));return futures;};
    const auto finish=[](Probe& probe,std::vector<std::shared_future<void>>& futures){probe.release.set_value();for(auto& f:futures)f.get();};
    lanes_under("2",[&] { // Boot: nothing animates, every lane at higher priority, no placement.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);Probe probe;auto f=submit(jobs,probe,6,"pso-b");
        CHECK(eventually([&]{return probe.entered.load()==6;}));
        CHECK(probe.priority.load()==THREAD_PRIORITY_ABOVE_NORMAL && probe.selected.empty());
        finish(probe,f);jobs.boot_phase(false);
    });
    lanes_under("2",[&] { // Loading scene: never above BELOW_NORMAL, capped, placed. Warm work stays out as before.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);jobs.loading_phase(true);Probe probe;
        auto warm=jobs.submit("pso-warm",true,[]{},false,true);
        auto f=submit(jobs,probe,6,"pso-l");
        CHECK(eventually([&]{return probe.entered.load()==2;}));Sleep(300);
        CHECK(probe.entered.load()==2 && probe.peak.load()==2 && probe.priority.load()==THREAD_PRIORITY_BELOW_NORMAL);
        CHECK(warm.wait_for(0s)!=std::future_status::ready);
        {std::lock_guard lock(probe.mutex);const auto expected=anim_policy().cpus.lanes;CHECK(probe.selected==expected);}
        finish(probe,f);CHECK(probe.peak.load()==2);jobs.loading_phase(false);CHECK(warm.wait_for(5s)==std::future_status::ready);
    });
    lanes_under("2",[&] { // Menus with a warm backlog use the cap, not the boot lane count.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);jobs.warm_menus(true);Probe probe;
        auto f=submit(jobs,probe,6,"pso-m",false,true);
        CHECK(eventually([&]{return probe.entered.load()==2;}));Sleep(300);CHECK(probe.entered.load()==2 && probe.priority.load()==THREAD_PRIORITY_BELOW_NORMAL);
        finish(probe,f);CHECK(probe.peak.load()==2);
    });
    lanes_under("1",[&] { // Queue order is unchanged: urgent (promoted work included) before background before warm.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);jobs.warm_menus(true);
        std::promise<void> release,entered;auto gate=release.get_future().share();
        auto blocker=jobs.submit("pso-block",true,[&]{entered.set_value();gate.wait();});
        CHECK(entered.get_future().wait_for(5s)==std::future_status::ready);
        std::mutex mutex;std::vector<std::string> order;
        const auto record=[&](std::string name){return [&,name]{std::lock_guard lock(mutex);order.push_back(name);};};
        auto w=jobs.submit("pso-w",true,record("w"),false,true);auto p=jobs.submit("pso-p",true,record("p"),false,true);
        auto b=jobs.submit("pso-g",true,record("g"),true);auto u=jobs.submit("pso-u",true,record("u"));
        jobs.promote("pso-p");release.set_value();for(auto* f:{&blocker,&w,&p,&b,&u})f->get();
        CHECK((order==std::vector<std::string>{"u","p","g","w"}));
    });
    lanes_under("1",[&] { // A PSO lane waiting on lane-0 work must not deadlock on the cap.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);
        std::promise<void> shader_done;auto ready=shader_done.get_future().share();std::promise<void> running;
        auto pso=jobs.submit("pso-waits",true,[&]{running.set_value();ready.get();});
        CHECK(running.get_future().wait_for(5s)==std::future_status::ready);
        auto shader=jobs.submit("shader",false,[&]{shader_done.set_value();});
        CHECK(shader.wait_for(5s)==std::future_status::ready && pso.wait_for(5s)==std::future_status::ready);
    });
    lanes_under("2",[&] { // Helper threads of a job follow the cap outside boot only.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);CHECK(jobs.helper_limit(11)==11);jobs.boot_phase(false);
        CHECK(jobs.helper_limit(11)==2 && jobs.helper_limit(1)==1);
    });
    lanes_under("0",[&] { // CORE_LIVE_PSO_ANIM_LANES=0: the old behaviour.
        PsoJobs jobs(configured());jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);jobs.loading_phase(true);Probe probe;
        auto f=submit(jobs,probe,6,"pso-o");
        CHECK(eventually([&]{return probe.entered.load()==6;}));
        CHECK(probe.priority.load()==THREAD_PRIORITY_ABOVE_NORMAL && probe.selected.empty());
        CHECK(jobs.helper_limit(11)==11);finish(probe,f);jobs.loading_phase(false);
    });
    // Texture decode workers.
    const auto decode=[](std::ptrdiff_t together,int priority,bool placed) {
        TextureDecodeJobs jobs(tex1_parallel);std::atomic<int> seen{THREAD_PRIORITY_ERROR_RETURN},running{0},peak{0};std::vector<ULONG> selected;std::mutex mutex;
        std::latch meet(together);
        for(unsigned i=0;i<32;++i)jobs.enqueue([&,i] {
            const int now=++running;int high=peak.load();while(now>high && !peak.compare_exchange_weak(high,now)){}
            seen=GetThreadPriority(GetCurrentThread());
            {ULONG ids[64];ULONG count=0;GetThreadSelectedCpuSets(GetCurrentThread(),ids,64,&count);std::lock_guard lock(mutex);selected.assign(ids,ids+count);}
            if(i<unsigned(together))meet.arrive_and_wait();else Sleep(2);
            --running;
        });
        jobs.finish();CHECK(seen.load()==priority && peak.load()<=together);
        if(placed)CHECK(selected==anim_policy().cpus.decode);else CHECK(selected.empty());
    };
    setting("CORE_LIVE_PSO_ANIM_LANES","2");decode(2,THREAD_PRIORITY_BELOW_NORMAL,true);
    setting("CORE_LIVE_PSO_ANIM_LANES","4");decode(3,THREAD_PRIORITY_BELOW_NORMAL,true);
    setting("CORE_LIVE_PSO_ANIM_LANES","0");decode(3,THREAD_PRIORITY_NORMAL,false);
    setting("CORE_LIVE_PSO_ANIM_LANES","");
}

// ---------------------------------------------------------------- the hold on WARP, with delayed PSO compiles
struct Scene {
    Device& device;
    live_fixture::Stream stream;
    std::array<std::byte,0x5E8C> shadow{};
    uint64_t frame=1;
    explicit Scene(Device& d):device(d) {
        stream.shader(0x1000,true);stream.shader(0x2000,false);
        put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);
        put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
        put(1152+95*8,0x10003);put(1156+95*8,36|2);for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(.5f));
    }
    void put(uint32_t at,uint32_t value) {value=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&value,4);}
    void clear(uint32_t argb) {device.clear({1,argb,0,0,0,1,{0,0,1280,720},{}});}
    // Each write mask is a different pipeline key, so each is compiled (and delayed) once.
    void draw(uint32_t write_mask) {
        namespace c=core::capture;
        put(12036,write_mask);stream.push(c::Op::device,0,0x71600000,shadow);
        const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};auto bytes=std::as_bytes(std::span(vertices));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);
        stream.push(c::Op::bytes,0x10000,5,be);stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
    }
    struct Result {Timing timing;Image output;};
    Result end() {
        const auto id=frame++;device.end_frame(id,0,0,true);
        Result out; // With interpolation the real image goes out on a later fence than the frame's own batch.
        for(int i=0;i<2000 && (out.timing.frame!=id || out.output.bgra.empty());++i) {
            device.drain();for(auto& t:device.poll())if(t.frame==id)out.timing=t;
            for(auto& [dumped,image]:device.take_dumps())if(dumped==id)out.output=std::move(image);
            if(out.output.bgra.empty())Sleep(1);
        }
        device.take_dumps(true);
        CHECK(out.timing.frame==id && !out.output.bgra.empty());return out;
    }
};
struct Rgb {int b,g,r;};
static Rgb pixel(const Image& image,uint32_t x,uint32_t y) {const auto* p=image.bgra.data()+(size_t(y)*image.width+x)*4;return {p[0],p[1],p[2]};}
static Rgb corner(const Image& image) {return pixel(image,1,1);}
static Rgb center(const Image& image) {return pixel(image,image.width/2,image.height/2);}
static bool near_rgb(Rgb a,int r,int g,int b) {return std::abs(a.r-r)<=2 && std::abs(a.g-g)<=2 && std::abs(a.b-b)<=2;}
// The boot wait shows black, not what the guest cleared to (the text screen is CORE_LIVE_BOOT_SCREEN=text).
static bool is_boot_image(const Image& image) {return near_rgb(corner(image),0,0,0) && near_rgb(center(image),0,0,0);}
static constexpr uint32_t red=0xFFFF0000,green=0xFF00FF00,blue=0xFF0000FF,gray=0xFF808080;
// The device's own compile lanes, found by thread name: their priority and CPU placement right now.
struct Lanes {size_t count=0;std::set<int> priorities;std::set<std::vector<ULONG>> placements;};
static Lanes compile_lanes() {
    Lanes out;
    const HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);CHECK(snapshot!=INVALID_HANDLE_VALUE);
    THREADENTRY32 entry{};entry.dwSize=sizeof(entry);
    for(BOOL more=Thread32First(snapshot,&entry);more;more=Thread32Next(snapshot,&entry)) {
        if(entry.th32OwnerProcessID!=GetCurrentProcessId())continue;
        const HANDLE thread=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ThreadID);if(!thread)continue;
        PWSTR name=nullptr;
        if(SUCCEEDED(GetThreadDescription(thread,&name)) && name) {
            if(std::wstring_view(name).starts_with(L"Core PSO compilation") || std::wstring_view(name).starts_with(L"Core shader compilation")) {
                ++out.count;out.priorities.insert(GetThreadPriority(thread));
                ULONG ids[64];ULONG count=0;GetThreadSelectedCpuSets(thread,ids,64,&count);out.placements.insert(std::vector<ULONG>(ids,ids+count));
            }
            LocalFree(name);
        }
        CloseHandle(thread);
    }
    CloseHandle(snapshot);return out;
}
static void lanes_are(int priority,const std::vector<ULONG>& placement) {
    CHECK(eventually([]{return compile_lanes().count>1;})); // A lane is named after it has its priority.
    const auto lanes=compile_lanes();
    CHECK(lanes.count>1 && lanes.priorities==std::set<int>{priority} && lanes.placements==std::set<std::vector<ULONG>>{placement});
}
static void warp_hold(std::string_view mode) {
    const auto root=std::filesystem::temp_directory_path()/("live-smooth-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    const bool off=mode=="--hold-off",deterministic=mode=="--hold-deterministic",interp=mode=="--hold-interp";
    setting("CORE_LIVE_PSO1","all");setting("CORE_LIVE_L4B","all");setting("CORE_LIVE_PSO_TEST_DELAY_MS","0");setting("CORE_LIVE_PSO_WARM","off");
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","150");setting("CORE_LIVE_PSO_WAIT_MS","0");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");
    setting("CORE_PSO_GAP_FILE",(root/"gaps.txt").string());setting("CORE_LIVE_PSO_RECORD",(root/"record.txt").string());
    setting("CORE_PSO_MANIFEST",(root/"phases.manifest").string());setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());
    setting("CORE_LIVE_HOLD_PARTIAL",off?"off":"on");setting("CORE_LIVE_PSO_ANIM_LANES",off?"0":"");
    {ShaderLibrary shaders(root/"shaders.cache",1,ShaderFormats::dxil);
        for(bool vertex:{true,false}){const auto raw=live_fixture::fixture(vertex);shaders.get(make_key(raw,{9}),raw);}}
    Options options;options.warp=true;options.window=options.vsync=false;options.pso_wait=false;options.debug=0;options.scale_x=options.scale_y=1;options.width=128;options.height=72;
    options.deterministic=deterministic;if(interp)options.interp=2;else options.interp=0;
    // Lanes: only the boot wait raises them. Afterwards BELOW_NORMAL on the planned CPUs, also while a course loads.
    const std::vector<ULONG> planned=off?std::vector<ULONG>{}:anim_policy().cpus.lanes;
    Device device(options);bool boot_seen=false;
    device.prepare([&](size_t,size_t,double){lanes_are(THREAD_PRIORITY_ABOVE_NORMAL,{});boot_seen=true;});
    CHECK(boot_seen);lanes_are(THREAD_PRIORITY_BELOW_NORMAL,planned);
    Scene scene(device);
    const bool holds=!off && !deterministic;
    device.frame_racing(false);
    // An empty first frame: nothing to repeat, so the boot image (black) instead of the guest's clear.
    scene.clear(red);auto r=scene.end();
    if(holds)CHECK(r.timing.present_held==2 && is_boot_image(r.output));
    else CHECK(!r.timing.present_held && near_rgb(corner(r.output),255,0,0));
    // The first draw's PSO is compiling: partial frames, still nothing to repeat. Then the first complete frame.
    int partial=0;
    for(int i=0;i<400;++i) {
        scene.clear(red);scene.draw(15);r=scene.end();
        if(!r.timing.draws_skipped_not_ready)break;
        ++partial;
        if(holds)CHECK(r.timing.present_held==2 && is_boot_image(r.output));
        else CHECK(!r.timing.present_held && near_rgb(corner(r.output),255,0,0) && near_rgb(center(r.output),255,0,0));
        Sleep(10);
    }
    CHECK(partial>0 && !r.timing.draws_skipped_not_ready && r.timing.draws_submitted==1 && !r.timing.present_held);
    CHECK(near_rgb(corner(r.output),255,0,0) && center(r.output).b>240); // The triangle is on top of the clear.
    const auto first_complete=r.output;
    // A later partial frame (new key, new clear colour) is never presented: the last complete image is, byte for byte.
    partial=0;
    for(int i=0;i<400;++i) {
        scene.clear(green);scene.draw(7);r=scene.end();
        if(!r.timing.draws_skipped_not_ready)break;
        ++partial;
        if(holds){CHECK(r.timing.present_held==1 && r.output.bgra==first_complete.bgra);
            if(!interp && partial==1) { // A repeat of the display rate shows the held image too (not the partial frame).
                device.end_frame(0);device.drain();device.poll();CHECK(device.readback(true).bgra==first_complete.bgra);
            }
        }
        else CHECK(!r.timing.present_held && near_rgb(corner(r.output),0,255,0) && near_rgb(center(r.output),0,255,0));
        Sleep(10);
    }
    CHECK(partial>0 && !r.timing.present_held && near_rgb(corner(r.output),0,255,0) && center(r.output).b>240);
    // Races stay as they are: a partial frame is shown and pops in later.
    device.frame_racing(true);
    partial=0;
    for(int i=0;i<400;++i) {
        scene.clear(blue);scene.draw(3);r=scene.end();
        if(!r.timing.draws_skipped_not_ready)break;
        ++partial;CHECK(!r.timing.present_held && near_rgb(corner(r.output),0,0,255));
        Sleep(10);
    }
    CHECK(partial>0 && !r.timing.present_held);
    if(off) { // CORE_LIVE_PSO_ANIM_LANES=0: a loading phase raises every lane, as before.
        device.pso_phase(3);lanes_are(THREAD_PRIORITY_ABOVE_NORMAL,{});
        device.pso_loadgate_end(0);device.pso_phase(0);scene.clear(blue);r=scene.end();
    }
    if(!holds)return;
    // The race object exists but the course is still loading (the cone scene): held like any other non-race frame.
    const auto last_menu=[&]{device.frame_racing(false);scene.clear(gray);scene.draw(3);auto m=scene.end();CHECK(!m.timing.present_held && !m.timing.draws_skipped_not_ready);return m.output;}();
    device.frame_racing(true);device.pso_phase(3);lanes_are(THREAD_PRIORITY_BELOW_NORMAL,planned);
    partial=0;
    for(int i=0;i<400;++i) {
        scene.clear(blue);scene.draw(1);r=scene.end();
        if(!r.timing.draws_skipped_not_ready)break;
        ++partial;CHECK(r.timing.present_held==1 && r.output.bgra==last_menu.bgra);
        Sleep(10);
    }
    CHECK(partial>0 && !r.timing.present_held);
    device.pso_loadgate_end(0);
    scene.clear(blue);scene.draw(1);r=scene.end();CHECK(!r.timing.present_held);
}
// ---------------------------------------------------------------- display-time pacing on WARP (windowless: no swapchain)
// The fixture's pixel shader writes c0+c0. Under this name c0 is a constant the blend rules interpolate, so a blended
// image's colour says which ratio really reached its constants.
static void blended_shader(Scene& scene,uint32_t object) {
    auto raw=live_fixture::fixture(false);static constexpr char name[]="u_TexBaseAlpha";std::memcpy(raw.data()+212,name,sizeof(name));
    namespace c=core::capture;c::payload::Event e{};e.site.pc=0x824ED588;e.result=object;e.shader_size=uint32_t(raw.size());
    std::vector<std::byte> b(sizeof(e)+raw.size());std::memcpy(b.data(),&e,sizeof(e));std::memcpy(b.data()+sizeof(e),raw.data(),raw.size());
    scene.stream.push(c::Op::observer,0,0,b);scene.put(12868,object);
}
static void constant_c0(Scene& scene,float value) {for(unsigned i=0;i<4;++i)scene.put(6016+i*4,std::bit_cast<uint32_t>(value));}
struct TimeRun {
    std::vector<PresentRecord> presents;std::map<uint64_t,Image> native;std::map<uint64_t,float> values;std::vector<double> end_frame_ms,motion_ms;double wall_ms=0;
    std::map<uint32_t,unsigned> kinds() const {std::map<uint32_t,unsigned> out;for(const auto& p:presents)++out[p.kind];return out;}
    size_t blends() const {size_t out=0;for(const auto& p:presents)out+=p.kind!=0;return out;}
};
struct TimePass {
    unsigned frames=60,dump_every=0,gap_every=0;bool racing=true,running=true,clear=true;
    std::function<void(Scene&,uint64_t)> draw;
};
// Logic at 60 Hz on its own clock, whatever the render side is doing: this loop is the guest.
static TimeRun run_time(Device& device,Scene& scene,const TimePass& pass) {
    using Clock=std::chrono::steady_clock;TimeRun out;
    const auto ms=[](Clock::duration d){return std::chrono::duration<double,std::milli>(d).count();};
    const auto logic=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0/60));
    const auto start=Clock::now();auto due=start;
    for(unsigned i=0;i<pass.frames;++i) {
        if(pass.gap_every && i && i%pass.gap_every==0)++scene.frame;
        const uint64_t id=scene.frame++;
        device.frame_racing(pass.racing,pass.running);
        if(pass.clear)scene.clear(blue);
        pass.draw(scene,id);
        const auto begin=Clock::now();
        const bool dump=pass.dump_every && i%pass.dump_every==0;
        device.end_frame(id,0,0,dump);
        if(!dump)out.end_frame_ms.push_back(ms(Clock::now()-begin)); // A dump reads back.
        device.poll();
        for(auto& [dumped,image]:device.take_dumps(true))out.native[dumped]=std::move(image);
        device.take_dumps(false);
        due+=logic;if(Clock::now()>due+logic)due=Clock::now(); // Behind: a guest would skip, not race to catch up.
        while(Clock::now()<due){device.service();SwitchToThread();}
    }
    out.wall_ms=ms(Clock::now()-start);
    for(int i=0;i<40;++i){device.service();Sleep(1);}
    device.drain();device.poll();
    for(auto& [dumped,image]:device.take_dumps(true))out.native[dumped]=std::move(image);
    device.take_dumps(false);out.presents=device.take_presents();
    for(const auto& f:device.take_pacing())out.motion_ms.push_back(f.values.motion_error_ms);
    return out;
}
static double percentile(std::vector<double> values,double share) {
    CHECK(!values.empty());const size_t at=std::min(values.size()-1,size_t(double(values.size())*share));
    std::nth_element(values.begin(),values.begin()+at,values.end());return values[at];
}
static void warp_time() {
    const auto root=std::filesystem::temp_directory_path()/("live-time-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    setting("CORE_LIVE_PSO1","none");setting("CORE_LIVE_L4B","none");setting("CORE_LIVE_HOLD_PARTIAL","off");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");
    setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());setting("CORE_LIVE_VRR","");setting("CORE_LIVE_VRR_RANGE","");
    Options options;options.warp=true;options.window=options.vsync=false;options.pso_wait=true;options.debug=0;options.scale_x=options.scale_y=1;options.width=128;options.height=72;
    options.interp=2;options.present_log=true;
    const auto check_times=[](const TimeRun& run,double hz) {
        double previous=0;std::vector<double> offset,lateness;
        for(size_t i=0;i<run.presents.size();++i) {
            const auto& p=run.presents[i];
            CHECK(p.kind<=PacingDriver::capacity);CHECK(p.t>=0 && p.t<=1);CHECK(p.slot_ms>previous);previous=p.slot_ms;
            if(p.kind){CHECK(p.t<1-PacingDriver::real_snap+1e-9);}else CHECK(p.t==1);
            // Slots are refreshes of the display, wherever they fell.
            const double ticks=(p.slot_ms-run.presents[0].slot_ms)*hz/1000;CHECK(std::abs(ticks-std::round(ticks))<1e-3);
            // Within one logic frame the ratio moves exactly with the time the image is for: no k/n left anywhere.
            if(i && p.frame==run.presents[i-1].frame && p.kind && run.presents[i-1].kind)
                CHECK(std::abs((p.slot_ms-run.presents[i-1].slot_ms)/1000-(p.t-run.presents[i-1].t)/60)<1e-6);
            if(p.kind)offset.push_back((double(p.frame-1)+p.t)/60*1000-p.slot_ms);
            lateness.push_back(p.time_ms-p.slot_ms);
        }
        // Across frames too: logic time against display time is one straight line, up to what the clock still lets through.
        const double middle=percentile(offset,0.5);std::vector<double> off;for(double v:offset)off.push_back(std::abs(v-middle));
        CHECK(percentile(off,0.9)<2.0);
        CHECK(percentile(lateness,0.9)<2.0); // Windowless: the record's time is the image's time.
    };
    // The first frames always cost a lot: the policy starts in real images and takes its fit wait (up_frames) to leave them.
    const auto warm=[](Device& device,Scene& scene,TimePass pass) {
        pass.frames=30;pass.dump_every=0;
        for(int i=0;i<90;++i) {
            const auto blends=device.pacing_counters().blends;run_time(device,scene,pass);
            if(device.pacing_counters().blends<=blends+20)continue;
            pass.frames=90;run_time(device,scene,pass);return; // Past the margin's ramp, which t follows.
        }
        CHECK(false);
    };
    // Blended colours prove the ratio: t from the record, value from the two frames, read back from the native image.
    for(const char* hz:{"120","144"}) {
        setting("CORE_LIVE_REFRESH_HZ",hz);
        Device device(options);device.prepare();Scene scene(device);blended_shader(scene,0x3000);
        const auto level=[](uint64_t frame){return frame%2?0.1f:0.4f;};
        TimePass pass;pass.frames=240;pass.dump_every=5;pass.draw=[&](Scene& s,uint64_t id){constant_c0(s,level(id));s.draw(15);};
        warm(device,scene,pass);const auto run=run_time(device,scene,pass);const double rate=std::atof(hz);
        check_times(run,rate);
        CHECK(run.blends()>=size_t(pass.frames)*3/4);CHECK(run.presents.size()>=size_t(double(pass.frames)*1.3));
        // Logic did not wait: the 60 Hz loop kept its clock and end_frame left it time.
        CHECK(run.wall_ms<=double(pass.frames)*1000/60*1.08);
        std::cout<<"end_frame p50 "<<percentile(run.end_frame_ms,0.5)<<" p90 "<<percentile(run.end_frame_ms,0.9)<<" wall "<<run.wall_ms<<std::endl;CHECK(percentile(run.end_frame_ms,0.9)<1000.0/60);
        // The metric's window still holds the gap before this run for its first 240 images.
        const std::vector<double> settled(run.motion_ms.end()-std::min<ptrdiff_t>(100,ptrdiff_t(run.motion_ms.size())),run.motion_ms.end());
        std::cout<<"motion p90 "<<percentile(settled,0.9)<<std::endl;CHECK(percentile(settled,0.9)<3.0);
        std::map<uint64_t,const PresentRecord*> found;
        for(const auto& p:run.presents)if(p.kind)found[p.frame<<8|p.kind]=&p;
        size_t compared=0;
        for(const auto& [dumped,image]:run.native) {
            if(!(dumped&interp_dump_bit)){CHECK(near_rgb(center(image),int(level(dumped)*2*255+.5),int(level(dumped)*2*255+.5),int(level(dumped)*2*255+.5)));continue;}
            const uint64_t frame=(dumped&~interp_dump_bit)>>2;const uint32_t k=uint32_t(dumped&3);
            const auto record=found.find(frame<<8|k);if(record==found.end())continue;
            const double t=record->second->t,value=(double(level(frame-1))+t*(double(level(frame))-double(level(frame-1))))*2*255;
            CHECK(near_rgb(center(image),int(value+.5),int(value+.5),int(value+.5)));++compared;
        }
        std::cout<<"time "<<hz<<" Hz: frames="<<pass.frames<<" images="<<run.presents.size()<<" blends="<<run.blends()<<" compared="<<compared
            <<" skip_passed="<<device.pacing_counters().skip_passed<<" skip_budget="<<device.pacing_counters().skip_budget<<" reals="<<device.pacing_counters().reals<<std::endl;
        CHECK(compared>=10);
    }
    // Blends write into the frame's targets; the next real frame must not see them, also when no real image was shown.
    // Each frame writes one channel, nothing clears after the start: a real image's three channels never change.
    {
        setting("CORE_LIVE_REFRESH_HZ","144");
        Device device(options);device.prepare();Scene scene(device);blended_shader(scene,0x3000);
        scene.clear(0xFF000000);
        TimePass pass;pass.frames=120;pass.dump_every=2;pass.clear=false;
        pass.draw=[&](Scene& s,uint64_t id){constant_c0(s,id%3==0?0.1f:id%3==1?0.25f:0.4f);s.draw(1u<<(id%3));};
        warm(device,scene,pass);const auto run=run_time(device,scene,pass);CHECK(run.blends()>=size_t(pass.frames)*3/4);
        std::set<std::array<int,3>> seen;
        for(const auto& [dumped,image]:run.native)if(!(dumped&interp_dump_bit) && dumped>6) {const auto c=center(image);seen.insert({c.r,c.g,c.b});}
        CHECK(seen.size()>=1);
        for(const auto& a:seen)for(const auto& b:seen)for(int i=0;i<3;++i)CHECK(std::abs(a[size_t(i)]-b[size_t(i)])<=1);
    }
    // Display rates: no blends at all up to the rule's edge, and no repeats.
    for(const char* hz:{"60","59.94"}) {
        setting("CORE_LIVE_REFRESH_HZ",hz);
        Device device(options);device.prepare();Scene scene(device);
        TimePass pass;pass.frames=120;pass.draw=[](Scene& s,uint64_t){s.draw(15);};
        const auto run=run_time(device,scene,pass);
        CHECK(run.blends()==0 && device.pacing_counters().blends==0);
        CHECK(run.presents.size()+device.pacing_counters().real_dropped+device.pacing_counters().skip_passed==pass.frames);
        CHECK(run.presents.size()+2>=size_t(pass.frames));
    }
    // Fallback paths: a real image only, at its next slot, without the repeat presents (kind 100+k) of the legacy path.
    {
        setting("CORE_LIVE_REFRESH_HZ","120");
        Device device(options);device.prepare();Scene scene(device);
        TimePass race;race.frames=60;race.draw=[](Scene& s,uint64_t){s.draw(15);};
        warm(device,scene,race);
        TimePass menu=race;menu.frames=40;menu.racing=false;menu.running=false;
        auto run=run_time(device,scene,menu);auto kinds=run.kinds();
        CHECK(kinds.size()==1 && kinds[0]+2>=menu.frames);
        // Back in a race, blends return; across frame gaps (race_skip) that pair shows only the real image.
        run=run_time(device,scene,race);CHECK(run.blends()>=race.frames*3/4);
        TimePass gaps=race;gaps.gap_every=3;
        run=run_time(device,scene,gaps);kinds=run.kinds();for(const auto& [kind,count]:kinds)CHECK(kind<=PacingDriver::capacity);
        CHECK(kinds[0]>=gaps.frames/4);
        // A load: one gap above 100 ms, the clock re-anchors once and blends carry on.
        const auto before=device.pacing_counters().reanchors;
        run=run_time(device,scene,race);CHECK(run.blends()>=race.frames*3/4);
        Sleep(200);
        run=run_time(device,scene,race);CHECK(run.blends()>=race.frames*3/4);
        CHECK(device.pacing_counters().reanchors>before);
    }
    // VRR needs tearing support, which a windowless device has not: it logs and stays on the fixed path.
    {
        setting("CORE_LIVE_REFRESH_HZ","120");setting("CORE_LIVE_VRR","on");setting("CORE_LIVE_VRR_RANGE","48-144");
        Device device(options);device.prepare();Scene scene(device);
        TimePass pass;pass.frames=60;pass.draw=[](Scene& s,uint64_t){s.draw(15);};
        warm(device,scene,pass);const auto run=run_time(device,scene,pass);check_times(run,120);CHECK(run.blends()>=pass.frames*3/4);
        setting("CORE_LIVE_VRR","");setting("CORE_LIVE_VRR_RANGE","");
    }
    // Time mode without interpolation is the interpolation-off path; no scheduler anywhere.
    {
        Options off=options;off.interp=0;Device device(off);device.prepare();Scene scene(device);
        TimePass pass;pass.frames=20;pass.draw=[](Scene& s,uint64_t){s.draw(15);};
        const auto run=run_time(device,scene,pass);const auto kinds=run.kinds();
        CHECK(kinds.size()==1 && kinds.at(0)==pass.frames && device.pacing_counters().reals==0);
    }
    // No display information at all (the stub, or Windows saying nothing): real images, correct images, nothing assumed.
    {
        setting("CORE_LIVE_REFRESH_HZ","");
        Device device(options);device.prepare();Scene scene(device);
        TimePass pass;pass.frames=60;pass.draw=[](Scene& s,uint64_t){s.draw(15);};
        const auto run=run_time(device,scene,pass);CHECK(run.blends()==0 && run.presents.size()==pass.frames);
    }
    setting("CORE_LIVE_REFRESH_HZ","x");rejects([&]{Device bad(options);});setting("CORE_LIVE_REFRESH_HZ","");
}
// --time-window (not in CTest: it opens a window): the swapchain path of time pacing on WARP, fixed and VRR. Run it on a
// desktop nobody is looking at. There Present(1) is held to about 60 per second and returns OCCLUDED whatever the refresh
// and the adapter (measured), so this shows the calls go through, not when they land. pacing_sim::Swapchain has what they do.
static void warp_time_window() {
    const auto root=std::filesystem::temp_directory_path()/("live-time-window-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    setting("CORE_LIVE_PSO1","none");setting("CORE_LIVE_L4B","none");setting("CORE_LIVE_HOLD_PARTIAL","off");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");
    setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());
    Options options;options.warp=true;options.window=true;options.vsync=false;options.pso_wait=true;options.debug=0;options.scale_x=options.scale_y=1;options.width=320;options.height=180;
    options.interp=2;options.present_log=true;
    struct Case {const char* name;const char* hz;const char* vrr;const char* range;bool blends;};
    const auto say=[](const char* where,void* window) {
        const auto info=query_display(window);
        std::cout<<where<<": query_display "<<info.refresh_numerator<<"/"<<info.refresh_denominator<<" = "<<info.refresh_hz()<<" Hz vrr=";
        if(info.vrr)std::cout<<info.vrr->min_hz<<"-"<<info.vrr->max_hz;else std::cout<<"none";
        if(const auto v=query_vblank())std::cout<<" query_vblank period_ms="<<v->period_seconds*1000;else std::cout<<" query_vblank none";
        std::cout<<std::endl;
    };
    say("no window",nullptr);
    for(const auto& c:{Case{"fixed 120","120","","",true},Case{"fixed 144","144","","",true},Case{"fixed 60","60","","",false},Case{"vrr 48-144","","on","48-144",true},Case{"reported","","","",true},Case{"vrr reported","","on","",true}}) {
        setting("CORE_LIVE_REFRESH_HZ",c.hz);setting("CORE_LIVE_VRR",c.vrr);setting("CORE_LIVE_VRR_RANGE",c.range);
        Device device(options);device.prepare();Scene scene(device);
        TimePass pass;pass.frames=120;pass.draw=[](Scene& s,uint64_t){s.draw(15);};
        for(int i=0;i<4;++i)run_time(device,scene,pass); // past the policy's fit wait
        say(c.name,core::input_window.load());
        const auto run=run_time(device,scene,pass);const auto& counters=device.pacing_counters();
        std::cout<<c.name<<": frames="<<pass.frames<<" images="<<run.presents.size()<<" blends="<<run.blends()<<" total_blends="<<counters.blends<<" reals="<<counters.reals
            <<" skip_passed="<<counters.skip_passed<<" skip_budget="<<counters.skip_budget<<" real_dropped="<<counters.real_dropped<<" late="<<counters.late<<std::endl;
        CHECK(run.presents.size()>=pass.frames/2);
        if(!c.blends)CHECK(run.blends()==0); // A forced rate the desktop does not have, or a busy machine, can leave blends out: this mode only watches the Presents.
    }
    setting("CORE_LIVE_REFRESH_HZ","");setting("CORE_LIVE_VRR","");setting("CORE_LIVE_VRR_RANGE","");
}
int main(int argc,char** argv) try {
    if(argc==1){hold_rules();lane_rules();boot_image_rules();jobs_policy();}
    else {CHECK(argc==2);const std::string_view mode(argv[1]);
        if(mode=="--time"){warp_time();return 0;}
        if(mode=="--time-window"){warp_time_window();return 0;}
        CHECK(mode=="--hold" || mode=="--hold-off" || mode=="--hold-interp" || mode=="--hold-deterministic");warp_hold(mode);}
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
