// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/pso_manifest.h"
#include "live/pso_jobs.h"
#include "live/boot2.h"
#include "live/preparation_screen.h"
#include "live_shader_fixture.h"
#include <xxhash.h>
#include <iostream>
#include <map>

using namespace core::live;
using namespace sfr::shaders;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F f) {bool threw=false;try{f();}catch(const std::exception&){threw=true;}CHECK(threw);}
void setting(const char* name,const std::string& value) {CHECK(!_putenv_s(name,value.c_str()));}
PipelineKey triangle() {
    PipelineKey k;k.vs=make_key(live_fixture::fixture(true),{9}).hash;k.ps=make_key(live_fixture::fixture(false),{9}).hash;
    k.vs_options=k.ps_options=9;k.topology=3;k.formats[0]=87;k.write_mask[0]=15;k.sanitize();return k;
}
void cpu() {
    CHECK(pso1_flags("all")==15 && !pso1_flags("none") && !pso1_flags("off"));
    CHECK(pso1_flags("phases,gate,phases")==9);
    for(auto bad:{"","gate,",",gate","all,gate","unknown"})rejects([&]{pso1_flags(bad);});
    for(uint32_t id=0;id<26;++id)CHECK(pso_parse_phases(pso_phase_name(id))==pso_phase_mask(id));
    for(auto bad:{"course:0d","course:9n","course:1","boot,","misc,mystery"})rejects([&]{pso_parse_phases(bad);});
    PsoPhaseState state;
    CHECK(!state.open("game:\\a00") && state.id==0);
    CHECK(state.open("GAME:\\s04nBg1")==9 && !state.open("game:\\s04n1"));
    CHECK(!state.open("sound/SRN_course4_se.csb") && state.id==9);
    CHECK(state.open("game:\\s04d1")==8);
    CHECK(state.open("game:\\s02n1")==5); // Consecutive courses without an intervening menu.
    CHECK(state.open("game:\\advE")==0);
    CHECK(state.open("sound/SRN_course3_se.csb")==20);
    CHECK(state.open("game:\\s03d1")==6 && !state.racing(true));
    CHECK(state.racing(false)==0 && !state.racing(false));
    CHECK(state.open("s08t1")==1 && state.open("movie/titleMovie_j.wmv")==0);
    CHECK(!state.open("sound/SRN_course12_se.csb"));
    CHECK(state.open("s01")==18 && state.open("s01n1")==3);
    // F4b: the scene manager's race request maps to the same phase as the archive the game then opens (s%02d%cBg%d).
    for(uint8_t course=1;course<=8;++course)for(uint8_t variant=0;variant<3;++variant) {
        char name[32];std::snprintf(name,sizeof(name),"game:\\s%02d%cBg1_ST",course,"tnd"[variant]);
        PsoPhaseState archive;const auto opened=archive.open(name);
        CHECK(opened && pso_calib_phase(2,course,variant)==(variant?opened:std::nullopt));
    }
    CHECK(pso_calib_phase(2,1,2)==2 && pso_calib_phase(2,1,1)==3 && pso_calib_phase(2,8,2)==16 && pso_calib_phase(2,8,1)==17);
    for(auto [request,course,variant]:{std::tuple{2u,0,2},{2u,9,2},{2u,255,2},{2u,1,3},{2u,1,255},{0u,1,2},{1u,1,2},{3u,1,2},{4u,1,2}})
        CHECK(!pso_calib_phase(request,uint8_t(course),uint8_t(variant)));
    CHECK(pso_calib_enabled("on") && !pso_calib_enabled("off"));
    for(auto bad:{"","1","ON","true"})rejects([&]{pso_calib_enabled(bad);});
    {   PsoCalibWatch watch;
        CHECK(!watch.observe({}) && watch.observe(2)==2 && !watch.observe(2)); // One report per pending request.
        CHECK(watch.observe(9)==9 && !watch.observe({}) && watch.observe(9)==9); // Consumed: the same course rearms.
        CHECK(!watch.observe(9) && watch.observe(4)==4 && !watch.observe({}) && !watch.observe({}));
    }
    // B7 GP-NEXT: pure logic with a fake guest memory.
    {   std::map<uint64_t,uint32_t> mem;
        const auto read=[&](uint64_t address,unsigned) -> std::optional<uint32_t> {
            const auto it=mem.find(address);if(it==mem.end())return std::nullopt;return it->second;};
        const auto race=[&](uint32_t table,uint32_t mode,uint32_t course,uint32_t variant) {
            mem[pso_gp_race_pointer]=0x40000000;mem[0x40000000+80]=0x40001000;mem[0x40001000]=table;mem[0x40001000+12]=mode;
            mem[0x40000000+128]=course;mem[0x40000000+160]=variant;};
        CHECK(pso_gp_race(read).kind==PsoRaceKind::unknown); // Pointer not committed.
        mem[pso_gp_race_pointer]=0;CHECK(pso_gp_race(read).kind==PsoRaceKind::none);
        mem[pso_gp_race_pointer]=0x40000002;CHECK(pso_gp_race(read).kind==PsoRaceKind::unknown);
        mem[pso_gp_race_pointer]=0x40000000;CHECK(pso_gp_race(read).kind==PsoRaceKind::unknown); // No controller yet.
        race(pso_gp_vtable,1,3,2);{const auto r=pso_gp_race(read);CHECK(r.kind==PsoRaceKind::gp && r.course==3 && r.variant==2);}
        race(0x8219EB78,4,3,2);CHECK(pso_gp_race(read).kind==PsoRaceKind::other); // Time Attack.
        race(pso_gp_vtable,2,3,2);CHECK(pso_gp_race(read).kind==PsoRaceKind::other);
        for(auto [course,variant]:{std::pair{0u,2u},{9u,2u},{3u,0u},{3u,3u}}){race(pso_gp_vtable,1,course,variant);CHECK(pso_gp_race(read).kind==PsoRaceKind::unknown);}
        // Next course: same variant, none after course 8 or for invalid input; equals the archive the game then opens.
        for(uint32_t course=1;course<8;++course)for(uint32_t variant:{1u,2u}) {
            char name[32];std::snprintf(name,sizeof(name),"game:\\s%02u%cBg1_ST",course+1,"tnd"[variant]);
            PsoPhaseState archive;CHECK(pso_gpnext_phase(course,variant)==archive.open(name));
        }
        CHECK(pso_gpnext_phase(1,2)==4 && pso_gpnext_phase(1,1)==5 && pso_gpnext_phase(7,2)==16 && pso_gpnext_phase(7,1)==17);
        CHECK(!pso_gpnext_phase(8,2) && !pso_gpnext_phase(0,2) && !pso_gpnext_phase(3,0) && !pso_gpnext_phase(3,3));
        CHECK(pso_gpnext_enabled("on") && !pso_gpnext_enabled("off"));
        for(auto bad:{"","1","ON","true"})rejects([&]{pso_gpnext_enabled(bad);});
        const auto gp=[](uint32_t course,uint32_t variant){return PsoGpRace{PsoRaceKind::gp,course,variant};};
        const PsoGpRace none,unknown{PsoRaceKind::unknown,0,0},other{PsoRaceKind::other,0,0};
        PsoGpNextWatch watch;
        CHECK(!watch.observe(none) && !watch.observe(unknown)); // Menus: nothing armed.
        CHECK(!watch.observe(unknown) && !watch.observe(gp(2,2)) && !watch.observe(unknown) && !watch.observe(gp(2,2)));
        CHECK(watch.observe(none)==6 && !watch.observe(none)); // Race ended: course 3d once.
        CHECK(!watch.observe(gp(8,2)) && !watch.observe(none)); // Last course: nothing follows.
        CHECK(!watch.observe(gp(4,1)) && !watch.observe(other) && !watch.observe(none)); // Non-GP race disarms.
        CHECK(!watch.observe(gp(4,1)) && watch.observe(none)==11 && !watch.observe(none)); // 5n.
        CHECK(!watch.observe(other) && !watch.observe(none));
    }
    auto k=triangle();auto other=k;++other.vs;
    PsoManifest m;m.generation=17;m.add(k,pso_boot|pso_phase_mask(3));m.add(other,pso_phase_mask(8));m.add(CopyKey{87,0},pso_misc);
    const auto bytes=encode_manifest(m);CHECK(!std::memcmp(bytes.data(),"SFRL3PSO",8));
    PsoManifest decoded;std::string reason;CHECK(decode_manifest(bytes,decoded,reason));
    CHECK(decoded.keys==m.keys && decoded.key_phases==m.key_phases && decoded.copy_phases==m.copy_phases && decoded.generation==17);
    CHECK(encode_manifest(decoded)==bytes);
    CHECK(decoded.subset(pso_boot).keys.size()==1 && decoded.subset(pso_boot).copies.empty());
    CHECK(decoded.subset(pso_phase_mask(8)).keys.contains(other));
    for(size_t n=0;n<bytes.size();++n)CHECK(!decode_manifest(std::span(bytes).first(n),decoded,reason));
    for(uint32_t invalid:{0u,1u<<31}) {
        auto broken=bytes;std::memcpy(broken.data()+160,&invalid,4);
        const auto hash=XXH3_64bits(broken.data()+40,broken.size()-40);std::memcpy(broken.data()+32,&hash,8);
        CHECK(!decode_manifest(broken,decoded,reason) && reason=="manifest phase mask");
    }
    for(uint32_t version:{1u,2u}) {
        PsoBytes legacy{'S','F','R','L',uint8_t('0'+version),'P','S','O'};
        for(auto word:{version,translator_version,120u,1u})pso_wire::word(legacy,word);
        if(version==2){pso_wire::word(legacy,0);pso_wire::word(legacy,11);}
        pso_wire::wide(legacy,XXH3_64bits(&k,sizeof(k)));const auto* raw=reinterpret_cast<const uint8_t*>(&k);legacy.insert(legacy.end(),raw,raw+sizeof(k));
        CHECK(decode_manifest(legacy,decoded,reason) && decoded.phases(k)==pso_boot && decoded.subset(pso_boot).keys.contains(k));
    }
    PsoManifest extra;extra.add(k,pso_phase_mask(4));m.merge(extra);CHECK(m.phases(k)==(pso_boot|pso_phase_mask(3)|pso_phase_mask(4)));
    const auto log="frame=1 key="+pso_hex(k)+" id=test phase=course:1n source=draw\n";
    auto parsed=parse_pso_log(log+"frame=2 key="+pso_hex(k)+" id=test phase=boot source=draw\n");
    CHECK(parsed.phases(k)==(pso_boot|pso_phase_mask(3)));
    const auto path=std::filesystem::temp_directory_path()/("pso1-record-"+std::to_string(GetCurrentProcessId())+".txt");
    CHECK(!std::filesystem::exists(path));
    {PsoRecorder record(path,true,4,1,2);record.record(1,k,"test","draw",pso_phase_mask(3));record.record(2,k,"test","draw",pso_phase_mask(3));}
    const auto first_size=std::filesystem::file_size(path);
    const auto first_record=read_pso_file(path,4096);CHECK(std::count(first_record.begin(),first_record.end(),'\n')==2);
    {PsoRecorder record(path,true,4,1,2);record.record(3,k,"test","draw",pso_boot);record.record(4,k,"test","draw",pso_phase_mask(3));}
    CHECK(std::filesystem::file_size(path)>first_size);
    const auto all_records=read_pso_file(path,8192);CHECK(std::count(all_records.begin(),all_records.end(),'\n')==4);
    CHECK(read_manifest(path).phases(k)==(pso_boot|pso_phase_mask(3)));CHECK(std::filesystem::remove(path));
    // A fake clock drives the production future classifier and deadline decision.
    std::promise<bool> promise;auto future=promise.get_future().share();double now=0;
    const auto poll=[&] {const auto s=pso_readiness(future);return pso_gate_result({1,size_t(s==PsoReadiness::pending),size_t(s==PsoReadiness::failed)},now);};
    CHECK(poll()==PsoGateResult::waiting);now=119999;CHECK(poll()==PsoGateResult::waiting);
    now=120000;CHECK(poll()==PsoGateResult::timeout);promise.set_value(true);CHECK(poll()==PsoGateResult::ready);
    std::promise<bool> failure;auto failed=failure.get_future().share();failure.set_exception(std::make_exception_ptr(std::runtime_error("compile")));
    CHECK(pso_readiness(failed)==PsoReadiness::failed && pso_gate_result({2,1,1},0)==PsoGateResult::failed);
    std::promise<bool> missing;auto null_result=missing.get_future().share();missing.set_value(false);CHECK(pso_readiness(null_result)==PsoReadiness::failed);
    // Surplus workers must still exist after boot and wake together for another course.
    setting("CORE_LIVE_PSO1","all");L4BConfig config;config.workers=3;config.play_workers=1;PsoJobs jobs(config);jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);
    std::promise<void> release;auto blocked=release.get_future().share();std::array<std::promise<void>,3> entered;
    std::array<std::shared_future<void>,3> done;
    for(unsigned i=0;i<3;++i)done[i]=jobs.submit("pso-"+std::to_string(i),true,[&,i]{entered[i].set_value();blocked.wait();});
    jobs.loading_phase(true);bool awake=true;
    for(auto& signal:entered)awake&=signal.get_future().wait_for(std::chrono::seconds(5))==std::future_status::ready;
    release.set_value();for(auto& f:done)f.get();jobs.loading_phase(false);CHECK(awake);
    for(auto [w,h]:{std::pair{1,1},std::pair{1280,720}})draw_loading_progress(w,h,3,2,[&](const std::array<float,4>&,std::span<const D3D12_RECT> rects) {
        CHECK(!rects.empty() && rects.size()<=16);for(auto r:rects)CHECK(r.left>=0 && r.top>=0 && r.right<=w && r.bottom<=h);
    });
}
// PSO2: warm-up queue order, promotion, lane gating, loading exclusion and stop/cancel, on the production PsoJobs.
void warm_jobs() {
    using namespace std::chrono_literals;
    CHECK(pso_warm_enabled("on") && !pso_warm_enabled("off"));
    for(auto bad:{"","1","ON"})rejects([&]{pso_warm_enabled(bad);});
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","80");CHECK(pso_fake_compile_ms()==80);
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","off");CHECK(pso_fake_compile_ms()==0);
    for(auto bad:{"x","60001","-1"}){setting("CORE_LIVE_PSO_FAKE_COMPILE_MS",bad);rejects([]{pso_fake_compile_ms();});}
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","0");CHECK(pso_fake_compile_ms()==0);
    setting("CORE_LIVE_PSO1","all");setting("CORE_LIVE_LOADHOOK","on");
    const auto boot=[](PsoJobs& jobs){jobs.start();jobs.boot_phase(true);jobs.boot_phase(false);};
    const auto eventually=[](auto condition){for(int i=0;i<500 && !condition();++i)Sleep(10);return condition();};
    {   // One lane: urgent (incl. promoted warm) before background before warm, all at BELOW_NORMAL.
        L4BConfig config;config.workers=1;config.play_workers=1;PsoJobs jobs(config);boot(jobs);
        std::promise<void> release,entered;auto gate=release.get_future().share();
        auto blocker=jobs.submit("pso-block",true,[&]{entered.set_value();gate.wait();});
        CHECK(entered.get_future().wait_for(5s)==std::future_status::ready);
        std::mutex mutex;std::vector<std::string> order;
        const auto record=[&](std::string name){return [&,name]{
            std::lock_guard lock(mutex);order.push_back(name);CHECK(GetThreadPriority(GetCurrentThread())==THREAD_PRIORITY_BELOW_NORMAL);};};
        auto w1=jobs.submit("pso-w1",true,record("w1"),false,true);
        auto w2=jobs.submit("pso-w2",true,record("w2"),false,true);
        auto b=jobs.submit("pso-b",true,record("b"),true);
        auto u=jobs.submit("pso-u",true,record("u"));
        CHECK(jobs.warm_queued()==2 && jobs.pending_pipelines()==5);
        CHECK(jobs.status("pso-w1",true)=="queued position=0");
        jobs.promote("pso-w2");CHECK(jobs.warm_queued()==1);
        jobs.promote_many({"pso-late","pso-w2","pso-b"});
        auto late=jobs.submit("pso-late",true,record("late"),false,true);CHECK(jobs.warm_queued()==1); // Demanded first: urgent.
        release.set_value();for(auto* f:{&blocker,&w1,&w2,&b,&u,&late})f->get();
        CHECK((order==std::vector<std::string>{"u","w2","b","late","w1"}));
        CHECK(eventually([&]{return jobs.idle();}));
    }
    {   // B7 GP-NEXT: warm_front reorders warm work only (stable, not demanded, not urgent); urgent still runs first.
        L4BConfig config;config.workers=1;config.play_workers=1;PsoJobs jobs(config);boot(jobs);
        std::promise<void> release,entered;auto gate=release.get_future().share();
        auto blocker=jobs.submit("pso-block",true,[&]{entered.set_value();gate.wait();});
        CHECK(entered.get_future().wait_for(5s)==std::future_status::ready);
        std::mutex mutex;std::vector<std::string> order;
        const auto record=[&](std::string name){return [&,name]{std::lock_guard lock(mutex);order.push_back(name);};};
        auto w1=jobs.submit("pso-w1",true,record("w1"),false,true);
        auto w2=jobs.submit("pso-w2",true,record("w2"),false,true);
        auto w3=jobs.submit("pso-w3",true,record("w3"),false,true);
        auto w4=jobs.submit("pso-w4",true,record("w4"),false,true);
        auto u=jobs.submit("pso-u",true,record("u"));
        CHECK(jobs.warm_front({"pso-w3","pso-w4","pso-missing"})==2 && jobs.warm_queued()==4); // Nothing leaves the warm queue.
        CHECK(jobs.status("pso-w3",true)=="queued position=0" && jobs.status("pso-w4",true)=="queued position=1" &&
            jobs.status("pso-w1",true)=="queued position=2");
        CHECK(jobs.warm_front({})==0 && jobs.warm_front({"pso-u"})==0); // Urgent jobs are not touched.
        // Not demanded: a later submit of the same key still goes to the warm queue.
        auto again=jobs.submit("pso-w3",true,record("w3b"),false,true);CHECK(jobs.warm_queued()==5);
        release.set_value();for(auto* f:{&blocker,&w1,&w2,&w3,&w4,&u,&again})f->get();
        CHECK((order==std::vector<std::string>{"u","w3","w4","w1","w2","w3b"}));
        CHECK(eventually([&]{return jobs.idle();}));
    }
    {   // Races keep play_count lanes for warm-up; menus use the boot lane count.
        L4BConfig config;config.workers=3;config.play_workers=1;PsoJobs jobs(config);boot(jobs);
        std::promise<void> release;auto gate=release.get_future().share();std::atomic<int> running{0};
        std::vector<std::shared_future<void>> futures;
        for(int i=0;i<3;++i)futures.push_back(jobs.submit("pso-g"+std::to_string(i),true,[&]{++running;gate.wait();},false,true));
        CHECK(eventually([&]{return running.load()==1;}));Sleep(300);CHECK(running.load()==1);
        jobs.warm_menus(true);CHECK(eventually([&]{return running.load()==3;}));
        release.set_value();for(auto& f:futures)f.get();
        // Without warm work left, menus fall back to play_count for urgent work exactly as before.
        std::promise<void> release2;auto gate2=release2.get_future().share();running=0;futures.clear();
        for(int i=0;i<3;++i)futures.push_back(jobs.submit("pso-h"+std::to_string(i),true,[&]{++running;gate2.wait();}));
        CHECK(eventually([&]{return running.load()==1;}));Sleep(300);CHECK(running.load()==1);
        release2.set_value();for(auto& f:futures)f.get();
    }
    {   // Warm-up never runs during loading (elevated lanes stay with the course) and resumes afterwards.
        L4BConfig config;config.workers=2;config.play_workers=2;PsoJobs jobs(config);boot(jobs);
        jobs.loading_phase(true);std::atomic<bool> ran{false};
        auto w=jobs.submit("pso-x",true,[&]{ran=true;},false,true);
        Sleep(300);CHECK(!ran.load() && jobs.warm_yield());
        jobs.loading_phase(false);CHECK(w.wait_for(5s)==std::future_status::ready && ran.load());
        // Stop drains background work as before but drops the warm backlog.
        jobs.loading_phase(true);
        auto dropped=jobs.submit("pso-drop",true,[]{},false,true);auto kept=jobs.submit("pso-keep",true,[]{},true);
        jobs.stop();kept.get();rejects([&]{dropped.get();});
    }
    {   // Cancel (Esc) drops warm work and refuses new submissions.
        L4BConfig config;config.workers=1;config.play_workers=1;PsoJobs jobs(config);boot(jobs);
        jobs.loading_phase(true);auto w=jobs.submit("pso-c",true,[]{},false,true);
        jobs.cancel_pending();rejects([&]{w.get();});
        auto after=jobs.submit("pso-d",true,[]{},false,true);rejects([&]{after.get();});CHECK(jobs.warm_queued()==0);
    }
    setting("CORE_LIVE_LOADHOOK","off");
    {   // Lane 0: demanded shader work runs before warm translations; promotion moves a warm shader job up.
        L4BConfig config;config.workers=1;config.play_workers=1;PsoJobs jobs(config);boot(jobs);
        std::promise<void> release,entered;auto gate=release.get_future().share();
        auto blocker=jobs.submit("s-block",false,[&]{entered.set_value();gate.wait();});
        CHECK(entered.get_future().wait_for(5s)==std::future_status::ready);
        std::mutex mutex;std::vector<std::string> order;
        const auto record=[&](std::string name){return [&,name]{std::lock_guard lock(mutex);order.push_back(name);};};
        auto w1=jobs.submit("s-w1",false,record("w1"),false,true);
        auto w2=jobs.submit("s-w2",false,record("w2"),false,true);
        CHECK(!jobs.warm_yield());
        auto u=jobs.submit("s-u",false,record("u"));CHECK(jobs.warm_yield());
        jobs.promote("s-w2");CHECK(jobs.warm_queued()==1);
        release.set_value();for(auto* f:{&blocker,&w1,&w2,&u})f->get();
        CHECK((order==std::vector<std::string>{"u","w2","w1"}));CHECK(!jobs.warm_yield());
    }
    setting("CORE_LIVE_LOADHOOK","on");
}
void warp(bool rollback,bool warm=false) {
    const auto root=std::filesystem::temp_directory_path()/("live-pso1-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    setting("CORE_LIVE_PSO1",rollback?"none":"all");setting("CORE_LIVE_L4B","all");setting("CORE_LIVE_PSO_TEST_DELAY_MS","250");
    // The original modes pin warm-up off (byte-identical behaviour); --warm repeats the flow with warm-up and the
    // fake cold-cache compile delay in place of the library-miss delay.
    setting("CORE_LIVE_PSO_WARM",warm?"on":"off");
    if(warm){setting("CORE_LIVE_PSO_TEST_DELAY_MS","0");setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","400");}
    setting("CORE_LIVE_PSO_WAIT_MS","0");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");setting("CORE_PSO_GAP_FILE",(root/"gaps.txt").string());
    setting("CORE_LIVE_PSO_RECORD",(root/"record.txt").string());setting("CORE_PSO_MANIFEST",(root/"phases.manifest").string());setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());
    PsoManifest manifest;const auto k=triangle();manifest.add(k,pso_phase_mask(3));manifest.add(CopyKey{87,0},pso_boot);manifest.add(CopyKey{87,1},pso_phase_mask(3));
    write_pso_file(root/"phases.manifest",encode_manifest(manifest));
    {ShaderLibrary shaders(root/"shaders.cache",1,ShaderFormats::dxil);
        for(bool vertex:{true,false}){const auto raw=live_fixture::fixture(vertex);shaders.get(make_key(raw,{9}),raw);}}
    Options options;options.warp=true;options.window=options.vsync=false;options.pso_wait=false;options.debug=0;options.scale_x=options.scale_y=1;options.width=128;options.height=72;
    Device device(options);size_t boot_total=0;device.prepare([&](size_t,size_t total,double){boot_total=total;});CHECK(boot_total==(rollback?3:1));
    device.end_frame(1);device.drain();auto timings=device.poll();CHECK(timings.size()==1 && timings[0].pso_count==(rollback?3:1));
    if(warm)CHECK(timings[0].pso_warm_pending==2); // The phase-3 key and copy were queued as warm-up work.
    else CHECK(timings[0].compilation.pso_library_misses==(rollback?3:1) && !timings[0].pso_warm_pending);
    PsoPhaseState phase;const auto id=phase.open("game:\\s01n1");CHECK(id==3);if(!rollback)device.pso_phase(*id);
    size_t held=0;device.pso_gate([&](PsoGateStatus status,double){CHECK(status.pending>0);++held;});CHECK(rollback || warm || held>0);
    live_fixture::Stream stream;stream.shader(0x1000,true);stream.shader(0x2000,false);
    std::array<std::byte,0x5E8C> shadow{};const auto put=[&](uint32_t at,uint32_t value){value=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&value,4);};
    put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);
    put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
    put(1152+95*8,0x10003);put(1156+95*8,36|2);for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(.5f));
    namespace c=core::capture;stream.push(c::Op::device,0,0x71600000,shadow);
    const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};auto bytes=std::as_bytes(std::span(vertices));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);
    stream.push(c::Op::bytes,0x10000,5,be);stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
    device.end_frame(2);device.drain();timings=device.poll();CHECK(timings.size()==1);const auto& t=timings[0];
    CHECK(t.draws_submitted==1 && !t.draws_skipped_not_ready && !t.compilation.pso_budget_skips && !t.targets.readiness_waits && !t.pso_misses && t.pso_count==3);
    CHECK(rollback || (t.pso_phase_id==3 && t.pso_gate_ms>0));
    const auto observed=read_manifest(root/"record.txt");CHECK(observed.keys.contains(k) && observed.phases(k)==(rollback?pso_boot:pso_phase_mask(3)));
    const auto image=device.readback(false);CHECK(image.bgra[(size_t(image.height/2)*image.width+image.width/2)*4]>240);
    if(warm) {
        // Every warm entry is harvested and the drain is reported through the frame log column.
        uint64_t frame=3,pending=1;
        for(int i=0;i<100 && pending;++i){device.end_frame(frame++);device.drain();for(const auto& t:device.poll())pending=t.pso_warm_pending;Sleep(50);}
        CHECK(!pending);
        return;
    }
    if(!rollback) {
        device.pso_phase(5,false);device.pso_gate(); // Archive enqueue may precede an older batched draw.
        stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
        device.end_frame(3);device.drain();timings=device.poll();CHECK(timings.size()==1);
        CHECK(timings[0].pso_phase_id==3 && !read_manifest(root/"gaps.txt").keys.contains(k));
        device.pso_record_phase(5);
        stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
        device.end_frame(4);device.drain();timings=device.poll();CHECK(timings.size()==1 && timings[0].pso_phase_id==5);
        CHECK(timings[0].draws_submitted==1 && !timings[0].compilation.pso_unlisted && !timings[0].draws_skipped_not_ready);
        const auto gaps=read_manifest(root/"gaps.txt");CHECK(gaps.keys.contains(k) && gaps.phases(k)==pso_phase_mask(5));
    }
}
// F4b: a promoted course is complete before its archive opens, without PSO1 attribution, and a wrong guess is harmless.
void warp_calib() {
    const auto root=std::filesystem::temp_directory_path()/("live-pso1-calib-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    setting("CORE_LIVE_PSO1","all");setting("CORE_LIVE_L4B","all");setting("CORE_LIVE_PSO_TEST_DELAY_MS","0");setting("CORE_LIVE_PSO_WARM","off");
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","400");setting("CORE_LIVE_PSO_WAIT_MS","0");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");
    setting("CORE_PSO_GAP_FILE",(root/"gaps.txt").string());setting("CORE_LIVE_PSO_RECORD",(root/"record.txt").string());
    setting("CORE_PSO_MANIFEST",(root/"phases.manifest").string());setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());
    PsoManifest manifest;const auto k=triangle();manifest.add(k,pso_phase_mask(3));manifest.add(CopyKey{87,0},pso_boot);manifest.add(CopyKey{87,1},pso_phase_mask(3));
    write_pso_file(root/"phases.manifest",encode_manifest(manifest));
    {ShaderLibrary shaders(root/"shaders.cache",1,ShaderFormats::dxil);
        for(bool vertex:{true,false}){const auto raw=live_fixture::fixture(vertex);shaders.get(make_key(raw,{9}),raw);}}
    Options options;options.warp=true;options.window=options.vsync=false;options.pso_wait=false;options.debug=0;options.scale_x=options.scale_y=1;options.width=128;options.height=72;
    options.pso_statistics=std::make_shared<Pso1Statistics>();
    const auto prepared=[&](uint32_t id){std::lock_guard lock(options.pso_statistics->mutex);return options.pso_statistics->phases[id].prepared;};
    Device device(options);device.prepare();uint64_t frame=1;
    device.end_frame(frame++);device.drain();auto timings=device.poll();CHECK(timings.size()==1 && timings[0].pso_count==1);
    device.pso_calib(5); // No manifest keys for course:2n: nothing to promote.
    device.pso_calib(3); // Supersedes it: the course:1n key and copy compile urgently (400 ms fake compile each).
    uint64_t count=0;
    for(int i=0;i<200 && count!=3;++i){device.end_frame(frame++);device.drain();for(const auto& t:device.poll()){count=t.pso_count;CHECK(t.pso_phase_id==0);}Sleep(20);}
    CHECK(count==3 && prepared(3)==0); // Compiled in menus; PSO1 still attributes nothing to course:1n.
    device.pso_phase(3);size_t held=0;device.pso_gate([&](PsoGateStatus,double){++held;});CHECK(!held && prepared(3)==2);
    live_fixture::Stream stream;stream.shader(0x1000,true);stream.shader(0x2000,false);
    std::array<std::byte,0x5E8C> shadow{};const auto put=[&](uint32_t at,uint32_t value){value=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&value,4);};
    put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);
    put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
    put(1152+95*8,0x10003);put(1156+95*8,36|2);for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(.5f));
    namespace c=core::capture;stream.push(c::Op::device,0,0x71600000,shadow);
    const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};auto bytes=std::as_bytes(std::span(vertices));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);
    stream.push(c::Op::bytes,0x10000,5,be);stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
    device.end_frame(frame++);device.drain();timings=device.poll();CHECK(timings.size()==1);
    CHECK(timings[0].draws_submitted==1 && !timings[0].draws_skipped_not_ready && !timings[0].pso_misses && timings[0].pso_count==3 && timings[0].pso_phase_id==3);
    // Wrong guess: course:1n promoted (already complete), then another course opens; its own path proceeds unchanged.
    device.pso_phase(0);device.pso_calib(3);device.pso_phase(5);held=0;device.pso_gate([&](PsoGateStatus,double){++held;});CHECK(!held);
    device.end_frame(frame++);device.drain();timings=device.poll();CHECK(timings.size()==1 && timings[0].pso_phase_id==5);
}
// BOOT2: with CORE_BOOT2_HEAD boot waits for the head only; the tail and the other boot keys finish in the background,
// the course gate sees no failed (unqueued) key, and the published progress reaches the end. Warm-up off keeps the old
// boot wait. With CORE_BOOT2_HEAD=off (whole) boot waits for the whole necessary set and leaves no tail and no movie hold.
void warp_boot2(bool warm,bool whole=false) {
    const auto root=std::filesystem::temp_directory_path()/("live-pso1-boot2-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    setting("CORE_LIVE_PSO1","all");setting("CORE_LIVE_L4B","all");setting("CORE_LIVE_PSO_TEST_DELAY_MS","0");setting("CORE_LIVE_PSO_WARM",warm?"on":"off");
    setting("CORE_LIVE_PSO_FAKE_COMPILE_MS","300");setting("CORE_LIVE_PSO_WAIT_MS","0");setting("CORE_PSO_LIBRARY","off");setting("CORE_PSO_MANIFEST_SHIPPED","off");
    setting("CORE_PSO_GAP_FILE",(root/"gaps.txt").string());setting("CORE_LIVE_PSO_RECORD",(root/"record.txt").string());
    setting("CORE_PSO_MANIFEST",(root/"phases.manifest").string());setting("CORE_SHADER_CACHE",(root/"shaders.cache").string());
    const auto variant=[](uint32_t mask){auto k=triangle();k.write_mask[0]=mask;k.sanitize();return k;};
    const auto head=variant(15),tail=variant(7),rest=variant(3);
    PsoManifest manifest;manifest.add(head,pso_boot);manifest.add(tail,pso_boot);manifest.add(rest,pso_boot);manifest.add(CopyKey{87,0},pso_boot);manifest.add(CopyKey{87,1},pso_phase_mask(3));
    write_pso_file(root/"phases.manifest",encode_manifest(manifest));
    const auto line=[](uint64_t frame,const PipelineKey& k){return "frame="+std::to_string(frame)+" key="+pso_hex(k)+" id=x phase=boot source=draw\n";};
    {std::ofstream order(root/"order.log",std::ios::binary);order<<"# sfr boot2 order v1 first_race_frame=100 movie_frame=2 head=1 entries=2\n"<<line(1,head)<<line(50,tail);}
    setting("CORE_BOOT2_ORDER",(root/"order.log").string());setting("CORE_BOOT2_HEAD",whole?"off":"1");
    {ShaderLibrary shaders(root/"shaders.cache",1,ShaderFormats::dxil);
        for(bool vertex:{true,false}){const auto raw=live_fixture::fixture(vertex);shaders.get(make_key(raw,{9}),raw);}}
    Options options;options.warp=true;options.window=options.vsync=false;options.pso_wait=false;options.debug=0;options.scale_x=options.scale_y=1;options.width=128;options.height=72;
    auto& state=core::boot2::progress();
    Device device(options);size_t boot_total=0;device.prepare([&](size_t,size_t total,double){boot_total=total;});
    if(!warm) {
        CHECK(boot_total==4 && !state.armed.load() && state.necessary_ready.load()); // Whole boot subset, no hold.
        return;
    }
    const uint32_t background=whole?3:4;
    if(whole) {
        CHECK(boot_total==2);
        CHECK(!state.armed.load() && state.necessary_ready.load() && !state.necessary_total.load());
    } else {
        CHECK(boot_total==1);
        CHECK(state.armed.load() && !state.necessary_ready.load() && state.necessary_total.load()==1);
    }
    // The boot wait counts toward the panel's total: boot wait + [tail +] rest + boot copy + course copy.
    const uint32_t panel_total=uint32_t(boot_total)+background;
    CHECK(state.total.load()>=panel_total && state.done.load()>=boot_total && state.done.load()<state.total.load());
    device.pso_phase(3);
    device.pso_gate([&](PsoGateStatus status,double){CHECK(!status.failed);}); // Boot keys left to warm are queued, not failed.
    uint64_t frame=1;
    for(int i=0;i<200 && state.done.load()<state.total.load();++i){device.end_frame(frame++);device.drain();device.poll();Sleep(20);}
    CHECK(state.done.load()==state.total.load() && state.total.load()>=panel_total && state.necessary_ready.load() && state.necessary_done.load()==(whole?0:1));
    device.end_frame(frame++);device.drain();const auto timings=device.poll();
    CHECK(!timings.empty() && timings.back().pso_count==5);
}
int main(int argc,char** argv) try {
    if(argc==1){setting("CORE_LIVE_PSO_ANIM_LANES","0");cpu();warm_jobs();} // Old lane policy; live_smooth covers the animation policy.
    else {CHECK(argc==2);const std::string_view mode(argv[1]);if(mode=="--calib")warp_calib();else if(mode=="--boot2")warp_boot2(true);else if(mode=="--boot2-whole")warp_boot2(true,true);else if(mode=="--boot2-nowarm")warp_boot2(false);else warp(mode=="--none",mode=="--warm");}return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
