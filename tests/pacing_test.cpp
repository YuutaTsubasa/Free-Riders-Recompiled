// SPDX-License-Identifier: GPL-3.0-or-later
// From knuckleslee's windows-core/tests/live_pacing_test.cpp (PR #467); only the namespace and include paths changed.
#include "pacing/pacing_metrics.h"
#include "pacing/pacing_driver.h"
#include "pacing/pacing_sim.h"
#include <cstdio>
#include <limits>
#include <type_traits>

using namespace sfr::pacing;
namespace sim=sfr::pacing::pacing_sim;
static int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);++failures;}}while(0)
static bool near(double a,double b,double eps=1e-7) {return std::abs(a-b)<eps;}
static void hand_metrics() {
    PacingMetrics m;
    auto v=m.present(0,0,1);CHECK(v.present_interval_ms==0 && v.present_jitter_ms==0 && v.motion_error_ms==0);
    v=m.present(0.01,1,1);CHECK(near(v.present_interval_ms,10) && near(v.present_jitter_ms,0) && near(v.motion_error_ms,0));
    v=m.present(0.03,2,1);CHECK(near(v.present_interval_ms,20) && near(v.present_jitter_ms,5));
    CHECK(near(v.motion_error_ms,-25.0/21)); // LS slope 15/14, intercept 1/420 seconds
    v=m.present(0.04,3,1);CHECK(near(v.present_jitter_ms,10.0/3) && near(v.motion_error_ms,5.0/3));
    PacingMetrics::Values peak;peak.include({10,2,-3});peak.include({20,1,2});
    CHECK(peak.present_interval_ms==20 && peak.present_jitter_ms==2 && peak.motion_error_ms==3);
    PacingMetrics same;CHECK(same.present(5,1,1).motion_error_ms==0);CHECK(same.present(5,2,1).motion_error_ms==0);
}
static void interval_window() {
    PacingMetrics m;m.present(0,0,1);double now=0.02;m.present(now,1,1);
    PacingMetrics::Values v;
    for(uint64_t i=2;i<=240;++i){now+=0.01;v=m.present(now,i,1);}
    CHECK(near(v.present_jitter_ms,10.0/240));
    now+=0.01;v=m.present(now,241,1);CHECK(near(v.present_jitter_ms,0));
}
static void dropped_images() {
    PacingMetrics m;PacingMetrics::Judder j;
    CHECK(j.empty_percent()==0 && j.longest_gap_ms==0);
    for(uint64_t i=1;i<=300;++i) {
        CHECK(near(m.present(double(i)/30,2*i,1).motion_error_ms,0));
        j.gap(1.0/30,1.0/60,true);
    }
    CHECK(j.intervals==600 && j.empty_intervals==300 && near(j.empty_percent(),50) && near(j.longest_gap_ms,1000.0/30));
    j.gap(0.05,1.0/60,false);CHECK(j.intervals==603 && j.empty_intervals==303 && near(j.longest_gap_ms,50));
    PacingMetrics::Judder vrr;vrr.gap(1.0/165,1.0/48,true);vrr.gap(1.0/48+1.0/165,1.0/48,true);
    CHECK(vrr.intervals==3 && vrr.empty_intervals==1);
}
static double logic_delta(const PacingMetrics::Image& a,const PacingMetrics::Image& b) {
    return ((a.step>=b.step?double(a.step-b.step):-double(b.step-a.step))+a.t-b.t)/60;
}
static void rolling_fit() {
    PacingMetrics m;std::vector<PacingMetrics::Image> history;double now=10000000;
    for(uint64_t i=0;i<3000;++i) {
        now+=double(5+(i*17)%19)/1000;
        const PacingMetrics::Image image{now,(1ull<<60)+i/2,double(i%2+1)/2};history.push_back(image);
        const auto got=m.present(image.seconds,image.step,image.t);
        const size_t first=history.size()>PacingMetrics::window?history.size()-PacingMetrics::window:0;
        double mx=0,my=0,xx=0,xy=0;const double n=double(history.size()-first);
        for(size_t j=first;j<history.size();++j){mx+=history[j].seconds-now;my+=logic_delta(history[j],image);}
        mx/=n;my/=n;
        for(size_t j=first;j<history.size();++j) {
            const double x=history[j].seconds-now-mx,y=logic_delta(history[j],image)-my;xx+=x*x;xy+=x*y;
        }
        const double expected=xx>0?(xy/xx*mx-my)*1000:0;
        CHECK(near(got.motion_error_ms,expected,1e-6));
    }
    // Evict a nonuniform history: only the latest 240 images belong to the fitted clock.
    for(uint64_t i=3000;i<3500;++i){now+=1.0/120;const auto v=m.present(now,(1ull<<60)+i/2,double(i%2+1)/2);if(i>=3240)CHECK(near(v.motion_error_ms,0,1e-5));}
}
static void even_sequence() {
    PacingMetrics m;double worst=0,jitter=0;
    for(uint64_t i=0;i<1000000;++i) {
        const auto v=m.present(10000000+double(i)/120,(1ull<<60)+i/2,double(i%2+1)/2);
        worst=std::max(worst,std::abs(v.motion_error_ms));jitter=std::max(jitter,v.present_jitter_ms);
    }
    CHECK(worst<0.0001 && jitter<0.0001);
    // A uniform slow clock is still a straight line: speed is reported separately by the simulator.
    PacingMetrics slow;
    for(uint64_t i=0;i<1000;++i)CHECK(near(slow.present(double(i)/30,i,1).motion_error_ms,0,1e-5));
}
static void models_and_policy() {
    sim::Display fixed(120);CHECK(near(fixed.present(1),1000.0/120));CHECK(near(fixed.present(2),1000.0/60));
    CHECK(near(fixed.present(30),1000.0/30));
    sim::Display vrr(165,48);CHECK(near(vrr.present(1),1000.0/165));CHECK(near(vrr.present(20),20));
    CHECK(near(vrr.present(45),20+1000.0/48+1000.0/165));
    sim::Load random{sim::LoadKind::varying,1,10,1};
    CHECK(near(random.cost(1),1+10*1015568748.0/4294967295.0));CHECK(near(random.cost(2),1+10*1586005467.0/4294967295.0));
    sim::Load spikes{sim::LoadKind::spikes,1,14,1,30};CHECK(spikes.cost(29)==1 && spikes.cost(30)==15 && spikes.cost(31)==1);
    for(uint32_t n:{2u,3u}) {
        sim::CurrentPolicy p(n);interp::Adapt reference;reference.images=n;
        for(uint64_t step=1;step<=5000;++step) {
            const auto images=p.plan(step,0);const uint32_t count=reference.real_only?1:n;
            CHECK(images.count==count);for(uint32_t k=0;k<count;++k)CHECK(images.t[k]==double(k+1)/count);
            const interp::AdaptSample s{step<10?30.0:step%113==0?200.0:1000.0/60,3,step%127==0?2u:1u,step%17!=0};
            reference.update(s);p.observe(s);
        }
    }
    sim::CurrentPolicy p;for(int i=0;i<3;++i)p.observe({30,11.7,1,true});CHECK(p.plan(4,100).count==1);
    for(int i=0;i<1000;++i)p.observe({1000.0/60,11.7,1,true});CHECK(p.plan(1004,100).count==1);
    for(int i=0;i<300;++i)p.observe({1000.0/60,3,1,true});CHECK(p.plan(1304,0).count==2);
    bool threw=false;try{sim::Display bad(0);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    threw=false;try{sim::CurrentPolicy bad(4);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    threw=false;try{sim::run(sim::Display(),{sim::LoadKind::spikes,1,1,1,0},sim::CurrentPolicy());}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    threw=false;try{sim::run(sim::Display(),{sim::LoadKind::constant,std::numeric_limits<double>::quiet_NaN()},sim::CurrentPolicy());}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
}
static void baseline() {
    const double rates[]={59.94,60,120,144,165,180,240,360,165};
    const sim::Load loads[]={{sim::LoadKind::constant,1},{sim::LoadKind::varying,1,10,0x12345678},{sim::LoadKind::spikes,1,14,1,30}};
    const char* names[]={"constant","varying","spikes"};
    std::puts("Current k/n; 3600 steps, 60 Hz logic, all samples, p99 of absolute error (nearest rank).");
    std::puts("Load: constant 1 ms; varying 1..11 ms seed 0x12345678; spikes 15 ms every 30 steps, otherwise 1 ms.");
    std::puts("Display       n load       speed_%   images/s   empty_%    gap_ms    max_ms    p99_ms");
    for(size_t d=0;d<std::size(rates);++d)for(uint32_t n:{2u,3u})for(size_t l=0;l<std::size(loads);++l) {
        const auto result=sim::run(sim::Display(rates[d],d==8?48:0),loads[l],sim::CurrentPolicy(n));
        char display[24];if(d==8)std::snprintf(display,sizeof(display),"VRR 48-165");else std::snprintf(display,sizeof(display),"%g Hz",rates[d]);
        std::printf("%-13s %u %-9s %9.3f %10.3f %9.4f %9.4f %9.4f %9.4f\n",display,n,names[l],result.game_speed_percent,result.images_per_second,result.judder.empty_percent(),result.judder.longest_gap_ms,result.max_motion_error_ms,result.p99_motion_error_ms);
        CHECK(std::isfinite(result.game_speed_percent) && result.game_speed_percent>0 && result.game_speed_percent<=100.000001);
        CHECK(result.images_per_second>0 && result.images_per_second<=rates[d]+1e-6);
        CHECK(std::isfinite(result.max_motion_error_ms) && result.max_motion_error_ms>=result.p99_motion_error_ms && result.p99_motion_error_ms>=0);
        if(l==0 && ((rates[d]==120 && n==2) || (rates[d]==180 && n==3) || (rates[d]==240 && n==2) || rates[d]==360)) {
            CHECK(result.max_motion_error_ms<0.001);CHECK(near(result.game_speed_percent,100,0.001));
            CHECK(near(result.images_per_second,60*n,0.001));
        }
        if(l==0 && rates[d]==144 && n==2)CHECK(result.p99_motion_error_ms>0.5);
    }
    const auto a=sim::run(sim::Display(144),loads[1],sim::CurrentPolicy());
    const auto b=sim::run(sim::Display(144),loads[1],sim::CurrentPolicy());
    CHECK(a.game_speed_percent==b.game_speed_percent && a.images_per_second==b.images_per_second);
    CHECK(a.max_motion_error_ms==b.max_motion_error_ms && a.p99_motion_error_ms==b.p99_motion_error_ms);
    auto changed=loads[1];++changed.seed;const auto c=sim::run(sim::Display(144),changed,sim::CurrentPolicy());
    CHECK(a.max_motion_error_ms!=c.max_motion_error_ms);
}
static void refresh_estimator() {
    const double rates[]={59.94,60,120,144,165,180,240,360};
    const sim::Load loads[]={{sim::LoadKind::constant,1},{sim::LoadKind::varying,1,10,0x12345678},{sim::LoadKind::spikes,1,14,1,30}};
    double worst=0;
    for(double hz:rates)for(double seed:{0.0,90.0,hz})for(auto load:loads) {
        RefreshEstimator e(seed);CHECK(!e.confident() && !e.variable());sim::Display display(hz);double now=0;
        for(uint64_t i=1;i<=1000;++i) {
            const double shown=display.present(now+load.cost(i));e.observe((shown-now)/1000);now=shown;
            if(i>=RefreshEstimator::window) {
                const double error=std::abs(e.period()*hz-1);worst=std::max(worst,error);
                CHECK(error<=0.001);CHECK(e.confident() && !e.variable());
            }
        }
    }
    for(double from:rates)for(double to:rates)for(auto load:loads) {
        RefreshEstimator e(90);
        for(int i=0;i<200;++i)e.observe(1/from);
        sim::Display display(to);double now=0;
        for(size_t i=0;i<RefreshEstimator::window+24;++i) {
            const double shown=display.present(now+load.cost(i+1)+(i%19==0?1000/to:0));
            e.observe((shown-now)/1000);now=shown;
        }
        CHECK(std::abs(e.period()*to-1)<=0.001 && e.confident() && !e.variable());
    }
    RefreshEstimator noisy(60);
    for(int i=0;i<1000;++i)noisy.observe((i%17==0?2.0:1.0)/144*(1+double(i%5-2)*0.0001));
    CHECK(std::abs(noisy.period()*144-1)<=0.001 && noisy.confident() && !noisy.variable());
    const double before=noisy.period();for(double bad:{0.0,-1.0,2.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})noisy.observe(bad);
    CHECK(noisy.period()==before);
    sim::Load random{sim::LoadKind::varying,6.1,14,0x12345678};RefreshEstimator variable(165);
    for(uint64_t i=0;i<500;++i)variable.observe(random.cost(i)/1000);
    CHECK(variable.variable() && !variable.confident());
    for(int i=0;i<200;++i)variable.observe(1.0/165);
    CHECK(!variable.variable() && variable.confident() && near(variable.period(),1.0/165));
    bool threw=false;try{RefreshEstimator bad(-1);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    std::printf("Refresh estimator: worst fixed/load error %.9f%%; all rate changes recovered within %zu intervals.\n",worst*100,RefreshEstimator::window+24);
}
static void time_policy() {
    CHECK(near(TimePolicy::ratio(0.0187,0,0.0187),0));
    CHECK(near(TimePolicy::ratio(0.0187+1.0/120,0,0.0187),0.5));
    CHECK(TimePolicy::ratio(0,0,0.0187)==0 && TimePolicy::ratio(1,0,0.0187)==1);
    TimePolicy slots(144);slots.image_cost(0.007);slots.logic_frame();
    CHECK(!slots.real_only() && near(slots.period(),1.0/144));
    CHECK(near(slots.expected(0,0),2.0/144));
    slots.image_cost(0.011);slots.logic_frame();CHECK(!slots.real_only());
    // Real images are not held back: the newest one, at the next refresh after now.
    const auto real=slots.real_image(1,0.99,0,60);CHECK(real.step==60 && real.expected>=1 && real.expected<1+1.0/144+1e-9);
    TimePolicy vrr(165,48,165);vrr.image_cost(0.006);vrr.logic_frame();
    CHECK(!vrr.real_only() && near(1/vrr.period(),165));
    vrr.image_cost(0.010);vrr.logic_frame();CHECK(!vrr.real_only());
    TimePolicy recovery(144);recovery.image_cost(0.011);recovery.logic_frame();CHECK(!recovery.real_only());
    for(size_t i=0;i<TimePolicy::cost_window;++i){recovery.image_cost(0.001);recovery.logic_frame();}
    CHECK(near(recovery.cost(),0.001)); // No relapse wait after the cost window clears.
    const auto overloaded=sim::run(sim::Display(144),{sim::LoadKind::constant,20},TimePolicy(144));
    CHECK(overloaded.over_budget_steps>0 && overloaded.real_completed<overloaded.logic_updates);
    CHECK(overloaded.real_only_steps==0);
    CHECK(overloaded.logic_updates==3600 && near(overloaded.game_speed_percent,100));
    CHECK(overloaded.images_per_second>40 && overloaded.images_per_second<=50);
    std::printf("Real-only overload (20 ms): %llu/%llu real images completed, %llu over-budget steps; logic %.3f%%, %.3f images/s.\n",
        (unsigned long long)overloaded.real_completed,(unsigned long long)overloaded.logic_updates,(unsigned long long)overloaded.over_budget_steps,overloaded.game_speed_percent,overloaded.images_per_second);
    bool threw=false;try{TimePolicy bad(60,165,48);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    threw=false;try{vrr.image_cost(-1);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    threw=false;try{sim::run(sim::Display(),{sim::LoadKind::constant,1},TimePolicy(),0);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    const auto free=sim::run(sim::Display(144),{sim::LoadKind::constant,0},TimePolicy(144));
    CHECK(free.real_completed==3600 && near(free.images_per_second,144));
}
// The real image of every logic step is always paid: blends only ever come on top, and at a refresh close to the logic
// step they cannot show anything a real image would not.
static void real_only_displays() {
    for(double hz:{24.0,30.0,50.0,59.94,60.0,60.5,61.0}) {
        for(double cost:{0.0,0.001,0.011,0.040}) {
            TimePolicy p(hz);CHECK(p.real_only());p.image_cost(cost);p.logic_frame();CHECK(p.real_only());
        }
        const sim::Load load{sim::LoadKind::varying,1,10,0x12345678};
        const auto result=sim::run(sim::Display(hz),load,TimePolicy(hz));
        CHECK(result.real_only_steps==3600 && result.real_completed==3600 && near(result.game_speed_percent,100));
        CHECK(result.images_per_second<=std::min(hz,60.0)+1.0/60 && result.images_per_second>=0.99*std::min(hz,60.0));
    }
    TimePolicy above(61.5);CHECK(!above.real_only());above.image_cost(0.001);above.logic_frame();CHECK(!above.real_only());
    // No added latency: at 60 Hz a real image is on screen within the refresh after its GPU work, not one logic step later.
    const auto real=sim::run(sim::Display(60),{sim::LoadKind::constant,11},TimePolicy(60));
    CHECK(real.real_only_steps==3600 && real.images_per_second>=59.9 && real.p99_motion_error_ms<0.001 && real.judder.empty_percent()<0.1);
    for(double hz:{100.0,120.0,122.0,144.0,180.0})for(double cost:{0.005,0.00774,0.011,0.040}) {
        TimePolicy p(hz);p.image_cost(cost);p.logic_frame();CHECK(!p.real_only() && near(p.period(),1/hz));
    }
    TimePolicy low_vrr(144,48,144);low_vrr.image_cost(1/118.0);low_vrr.logic_frame();CHECK(!low_vrr.real_only());
    TimePolicy ok_vrr(144,48,144);ok_vrr.image_cost(0.0078);ok_vrr.logic_frame();CHECK(!ok_vrr.real_only() && near(1/ok_vrr.period(),144,1e-6));
    TimePolicy slow_vrr(61,48,61);CHECK(slow_vrr.real_only());
}
static void affordable_displays() {
    std::vector<double> rates{59.94,60.001,1000.0/15,1000.0/11};
    for(unsigned hz=24;hz<=1000;++hz)rates.push_back(hz);
    const sim::Load loads[]={{sim::LoadKind::constant,1},{sim::LoadKind::varying,1,10,0x12345678},{sim::LoadKind::spikes,1,14,1,30}};
    size_t cases=0;
    for(double hz:rates)for(const auto& load:loads) {
        // Serial GPU: the worst image must fit the display slot on top of the real image's share of the logic step.
        const double worst=(load.base_ms+load.extra_ms)/1000;
        if(worst>1/(hz+60)-1e-12 || hz*TimePolicy::logic_seconds<1/TimePolicy::real_only_ratio)continue;
        ++cases;
        const auto result=sim::run(sim::Display(hz),load,TimePolicy(hz));
        if(result.images_per_second<0.75*hz)std::fprintf(stderr,"Affordable target missed: %.6f Hz load=%u: %.6f images/s, empty %.6f%%, gap %.6f ms.\n",hz,unsigned(load.kind),result.images_per_second,result.judder.empty_percent(),result.judder.longest_gap_ms);
        CHECK(result.images_per_second>=0.75*hz);
        // Real image and first blend inside the margin and inside one refresh: every refresh gets its image, nothing worse than either k/n.
        if(2*worst<=TimePolicy::min_margin_seconds && 2*worst<=1/hz) {
            CHECK(result.images_per_second>=0.99*hz);
            for(uint32_t n:{2u,3u}) {
                const auto old=sim::run(sim::Display(hz),load,sim::CurrentPolicy(n));
                if(result.judder.empty_percent()>old.judder.empty_percent()+1e-7 || result.judder.longest_gap_ms>old.judder.longest_gap_ms+1e-7)std::fprintf(stderr,"Judder target missed: %.3f Hz load=%u vs n=%u: empty %.6f > %.6f%% or gap %.6f > %.6f ms; %.3f images/s.\n",hz,unsigned(load.kind),n,result.judder.empty_percent(),old.judder.empty_percent(),result.judder.longest_gap_ms,old.judder.longest_gap_ms,result.images_per_second);
                CHECK(result.judder.empty_percent()<=old.judder.empty_percent()+1e-7+100.0/result.judder.intervals); // One slot may go to the margin's first ramp.
                CHECK(result.judder.longest_gap_ms<=old.judder.longest_gap_ms+1000/hz+1e-7);
            }
        }
    }
    std::printf("Affordable fixed displays: %zu load/rate cases, integer 24..1000 Hz plus fractional boundaries.\n",cases);
}
static void comparison_table() {
    struct Row {const char* name;double hz,floor;};
    const Row rows[]={{"59.94 Hz",59.94,0},{"60 Hz",60,0},{"75 Hz",75,0},{"100 Hz",100,0},{"120 Hz",120,0},{"144 Hz",144,0},{"165 Hz",165,0},{"180 Hz",180,0},{"240 Hz",240,0},{"VRR 48-144",144,48}};
    const sim::Load loads[]={{sim::LoadKind::constant,2},{sim::LoadKind::varying,2,6,0x12345678},{sim::LoadKind::constant,10}};
    const char* names[]={"low(2ms)","mid(2-8ms)","high(10ms)"};
    std::puts("Comparison; 3600 steps, 60 Hz logic. T=time policy (VRR capped at 97% of max), 2/3=current k/n. judder_% is the share of empty display intervals.");
    std::puts("margin_ms: mean margin over blends (0: no blends); added latency is margin_ms-2, age_ms: mean age of the shown state at scanout.");
    std::puts("Display     load       policy   speed_%   images/s  judder_%    gap_ms    p99_ms margin_ms    age_ms");
    for(const auto& row:rows)for(size_t l=0;l<std::size(loads);++l) {
        const auto print=[&](const char* policy,const sim::Result& r) {
            std::printf("%-11s %-10s %-6s %9.3f %10.3f %9.3f %9.3f %9.3f %9.3f %9.3f\n",row.name,names[l],policy,r.game_speed_percent,r.images_per_second,r.judder.empty_percent(),r.judder.longest_gap_ms,r.p99_motion_error_ms,r.mean_margin_ms,r.mean_age_ms);
        };
        const double cap=row.hz*PacingDriver::vrr_cap;
        const auto time=sim::run(sim::Display(row.hz,row.floor),loads[l],row.floor?TimePolicy(cap,row.floor,cap):TimePolicy(row.hz));
        print("T",time);
        print("2",sim::run(sim::Display(row.hz,row.floor),loads[l],sim::CurrentPolicy(2)));
        print("3",sim::run(sim::Display(row.hz,row.floor),loads[l],sim::CurrentPolicy(3)));
        CHECK(time.logic_updates==3600 && time.real_completed==3600 && time.game_speed_percent>=99.9);
    }
}
static void time_based_results() {
    const double rates[]={59.94,60,120,144,165,180,240,360,165};
    const sim::Load loads[]={{sim::LoadKind::constant,1},{sim::LoadKind::varying,1,10,0x12345678},{sim::LoadKind::spikes,1,14,1,30}};
    const char* names[]={"constant","varying","spikes"};
    std::puts("Time based; 3600 steps, 60 Hz logic, all samples, p99 of absolute error (nearest rank).");
    std::puts("Judder: empty display intervals, including startup/tail; longest gap includes both edges. VRR counts repeats at its floor.");
    std::puts("Display       n load       speed_%   images/s   empty_%    gap_ms    max_ms    p99_ms over_budget");
    for(size_t d=0;d<std::size(rates);++d)for(size_t l=0;l<std::size(loads);++l) {
        const double floor=d==8?48:0;const bool real_display=!floor && rates[d]*TimePolicy::logic_seconds<=1/TimePolicy::real_only_ratio;
        const auto result=sim::run(sim::Display(rates[d],floor),loads[l],TimePolicy(rates[d],floor,floor?rates[d]:0));
        char display[24];if(d==8)std::snprintf(display,sizeof(display),"VRR 48-165");else std::snprintf(display,sizeof(display),"%g Hz",rates[d]);
        std::printf("%-13s T %-9s %9.3f %10.3f %9.4f %9.4f %9.4f %9.4f %11llu\n",display,names[l],result.game_speed_percent,result.images_per_second,result.judder.empty_percent(),result.judder.longest_gap_ms,result.max_motion_error_ms,result.p99_motion_error_ms,(unsigned long long)result.over_budget_steps);
        CHECK(result.logic_updates==3600 && result.real_completed==3600 && result.over_budget_steps==0);
        CHECK(result.game_speed_percent>=99.9 && result.game_speed_percent<=100.000001);
        CHECK(result.images_per_second>0 && result.images_per_second<=rates[d]+1e-6);
        for(uint32_t n:{2u,3u}) {
            const auto old=sim::run(sim::Display(rates[d],floor),loads[l],sim::CurrentPolicy(n));
            CHECK(result.game_speed_percent+1e-7>=old.game_speed_percent);
            if(result.p99_motion_error_ms>old.p99_motion_error_ms+1e-7)
                std::fprintf(stderr,"P99 target missed: %s %s vs n=%u: %.6f > %.6f ms (speed %.6f vs %.6f%%).\n",
                    display,names[l],n,result.p99_motion_error_ms,old.p99_motion_error_ms,result.game_speed_percent,old.game_speed_percent);
            // k/n only gets below this by slowing the game down: the error is measured against its own slowed clock.
            // The margin's ramp at the start of the run stays in the metric's window for a while: 0.25 ms.
            if(old.game_speed_percent>=99.99)CHECK(result.p99_motion_error_ms<=old.p99_motion_error_ms+0.25);
        }
        if(l==0 && !real_display){CHECK(result.p99_motion_error_ms<500/rates[d]);CHECK(near(result.images_per_second,rates[d],1.0/60+1e-7));}
        if(l==0 && real_display)CHECK(near(result.images_per_second,std::min(rates[d],60.0),0.1));
    }
}
// ---------------------------------------------------------------- PacingDriver on a fake clock
static_assert(std::is_trivially_copyable_v<PacingDriver::Plan> && std::is_trivially_copyable_v<PacingDriver::Slot>); // no allocation in a plan
struct DriveOptions {double cost=0.001,first=1000,jitter=0,busy=0;uint64_t frames=1200;};
struct Driven {
    uint64_t images=0,blends=0,reals=0,dropped_steps=0;
    double t_low=1e9,t_high=-1e9,gpu_over=-1e9,slot_early=1e9,seconds=0;
    double spread() const {return t_high-t_low;}
};
// One logic frame: everything the render thread does between two arrivals. GPU work is serial, as in the device.
struct DriveState {double gpu=0,last_target=-1,shortest=1e9,longest=0;};
static void drive_frame(PacingDriver& d,DriveState& s,Driven& out,const DriveOptions& o,double ideal,double now,uint64_t frame,bool record) {
    d.image_cost(o.cost);d.consume_cost(o.busy);d.logic_frame(now,frame);
    s.gpu=std::max(s.gpu,now)+o.cost;
    const auto plan=d.plan(now);
    CHECK(plan.count<=PacingDriver::capacity);
    if(!plan.count)++out.dropped_steps;
    const double at=now; // Images are rendered in one go, into the ring.
    for(uint32_t i=0;i<plan.count;++i) {
        auto slot=plan.slots[i];
        CHECK(slot.t>=0 && slot.t<=1);CHECK(slot.target>s.last_target+1e-9);CHECK(slot.target>=now-1e-9);
        out.slot_early=std::min(out.slot_early,slot.target-now);
        if(!d.admit(slot,at,out.blends!=0 && i!=0))continue;
        if(slot.real) {
            CHECK(slot.t==1);
            d.real_queued(slot);++out.reals;
        } else {
            const double x=(slot.target-d.latency()-(ideal-PacingDriver::logic))*60;
            if(record){out.t_low=std::min(out.t_low,x-slot.t);out.t_high=std::max(out.t_high,x-slot.t);}
            d.started(slot,at);++out.blends;
            s.gpu=std::max(s.gpu,at)+o.cost;
            out.gpu_over=std::max(out.gpu_over,s.gpu-(ideal+PacingDriver::logic+PacingDriver::overrun_seconds)); // ideal may trail the clock by the jitter
            CHECK(slot.t<1-PacingDriver::real_snap+1e-9);
        }
        d.presented(slot.target,slot.target);if(s.last_target>0){s.shortest=std::min(s.shortest,slot.target-s.last_target);s.longest=std::max(s.longest,slot.target-s.last_target);}s.last_target=slot.target;++out.images;
    }
}
static Driven drive(PacingDriver& d,const DriveOptions& o) {
    Driven out;DriveState s;uint32_t seed=0x12345678;
    for(uint64_t k=0;k<o.frames;++k) {
        seed=seed*1664525u+1013904223u;
        const double ideal=o.first+double(k)*PacingDriver::logic;
        drive_frame(d,s,out,o,ideal,ideal+o.jitter*double(seed)/4294967295.0,k+1,k>=240);
    }
    out.seconds=double(o.frames)*PacingDriver::logic;
    return out;
}
static PacingDriver fixed_driver(double hz,double phase=0,double first=1000) {
    PacingDriver d;d.present_model(true);CHECK(d.display(hz,PacingDriver::Source::reported));d.vblank(1/hz,first+phase);return d;
}
static void driver_fixed_rates() {
    for(double hz:{120.0,144.0,165.0,180.0,240.0})for(double phase:{0.0,0.0007,0.0031}) {
        auto d=fixed_driver(hz,phase);const auto r=drive(d,{});
        CHECK(!d.real_only());CHECK(r.images>=uint64_t(0.995*hz*r.seconds) && r.images<=uint64_t(hz*r.seconds)+1);
        CHECK(d.counters().skip_passed==0 && d.counters().skip_budget==0 && d.counters().late==0 && d.counters().reanchors==0);
        CHECK(r.spread()<1e-6 && std::abs(r.t_low)<1e-6);
        CHECK(r.gpu_over<=1e-9);
    }
    // Displays up to the rule's edge never blend; 59.94 Hz gives way one image per about 1000 logic frames, with no build-up.
    for(double hz:{59.94,60.0}) {
        auto d=fixed_driver(hz,0.0041);DriveOptions o;o.frames=3600;Driven r;DriveState s;
        for(uint64_t k=0;k<o.frames;++k) {
            const double now=o.first+double(k)*PacingDriver::logic;
            drive_frame(d,s,r,o,now,now,k+1,false);
            CHECK(s.last_target<now+o.cost+1/hz+1e-9); // never a queue of real images
        }
        CHECK(d.real_only() && r.blends==0 && r.reals+d.counters().real_dropped==o.frames);
        if(hz==60.0)CHECK(d.counters().real_dropped==0);
        else CHECK(d.counters().real_dropped>=3 && d.counters().real_dropped<=4);
    }
    auto thirty=fixed_driver(30,0.0041);const auto half=drive(thirty,{});
    CHECK(half.blends==0 && half.reals>=595 && half.reals<=605 && thirty.counters().real_dropped>=595);
    // More refreshes than capacity: scan every slot, but keep the bounded plan and ring.
    for(double hz:{360.0,480.0,1000.0}) {
        auto d=fixed_driver(hz);const auto r=drive(d,{0.0002});const double shown=std::min(hz,360.0);
        CHECK(!d.real_only() && r.images>=uint64_t(0.99*shown*r.seconds) && r.images<=uint64_t(shown*r.seconds)+1);
    }
}
static void driver_plan_shape() {
    const double step=PacingDriver::logic,margin=TimePolicy::min_margin_seconds;
    const auto slots_at=[&](double hz,double x) { // the frame arrives at 1000: t=0 is 1000+margin
        PacingDriver d;d.present_model(true);d.display(hz,PacingDriver::Source::reported);d.vblank(1/hz,1000+margin+x*step);
        d.image_cost(0.0001);d.logic_frame(1000,1);return std::pair(d.plan(1000),d);
    };
    // A slot within 0.02 of t=1 is the real image; just past it (t=1.01) still is, and belongs to this pair.
    auto [near_one,a]=slots_at(120,0.99);
    CHECK(near_one.count==2 && !near_one.slots[0].real && near(near_one.slots[0].t,0.49,1e-6) && near_one.slots[1].real && near_one.slots[1].t==1);
    auto [past_one,b]=slots_at(120,0.51);
    CHECK(past_one.count==2 && near(past_one.slots[0].t,0.51,1e-6) && past_one.slots[1].real && past_one.slots[1].t==1 && near(past_one.slots[1].target,1000+margin+1.01*step,1e-6));
    auto [low,c]=slots_at(120,0.03);
    CHECK(low.count==2 && !low.slots[1].real && near(low.slots[0].t,0.03,1e-6) && near(low.slots[1].t,0.53,1e-6));
    auto [under,e]=slots_at(120,0.01); // t=0.01 of this pair was t=1.01 of the one before: only t=0.51 and the real image
    CHECK(under.count==2 && near(under.slots[0].t,0.51,1e-6) && under.slots[1].real);
    // Every refresh belongs to exactly one pair, for any phase of the display against the logic.
    for(double hz:{120.0,144.0,165.0,240.0})for(int phase=0;phase<40;++phase) {
        auto d=fixed_driver(hz,double(phase)/(40*hz));const auto r=drive(d,{0.0001});
        CHECK(r.images>=uint64_t(hz*r.seconds)-1 && r.images<=uint64_t(hz*r.seconds)+1);CHECK(d.counters().skip_passed==0);
    }
    // first_blend predicts plan() and changes nothing.
    auto d=fixed_driver(144);d.image_cost(0.001);d.logic_frame(1000,1);const auto counters=d.counters();
    const double predicted=d.first_blend(1000);const auto plan=d.plan(1000);
    CHECK(predicted==plan.slots[0].t && counters.blends==d.counters().blends && counters.skip_passed==d.counters().skip_passed);
    auto real=fixed_driver(60);real.logic_frame(1000,1);CHECK(real.first_blend(1000)<0);
    // blend=false: only the newest real image, at the next refresh, whatever the policy would afford.
    auto menu=fixed_driver(240);menu.image_cost(0.001);menu.logic_frame(1000,1);const auto one=menu.plan(1000,false);
    CHECK(one.count==1 && one.slots[0].real && one.slots[0].t==1 && one.slots[0].target>=1000 && one.slots[0].target<1000+0.001+1.0/240+1e-9);
}
static void driver_clock() {
    // Arrival jitter (the render thread saw the frame late) must not become motion error.
    auto d=fixed_driver(144);DriveOptions o;o.jitter=0.002;const auto r=drive(d,o);
    CHECK(r.spread()<0.035 && o.jitter*60>0.11);std::printf("Driver clock: %.1f ms arrival jitter is %.4f of t spread (without the clock: %.4f).\n",o.jitter*1000,r.spread(),o.jitter*60);
    CHECK(d.counters().reanchors==0);
    // A load: gap above 100 ms re-anchors once, and the images that follow are right at once.
    auto stall=fixed_driver(120);DriveState s;Driven out;const DriveOptions plain;
    double now=1000;uint64_t frame=1;
    for(int i=0;i<300;++i,++frame,now+=PacingDriver::logic)drive_frame(stall,s,out,plain,now,now,frame,false);
    now+=0.25;const auto before=stall.counters().reanchors;
    Driven after;for(int i=0;i<300;++i,++frame,now+=PacingDriver::logic)drive_frame(stall,s,after,plain,now,now,frame,true);
    CHECK(stall.counters().reanchors==before+1);CHECK(after.spread()<1e-6 && std::abs(after.t_low)<1e-6);
    CHECK(stall.counters().skip_passed==0);
    // A gap below the threshold is not a load.
    auto gap=fixed_driver(120);gap.image_cost(0.001);gap.logic_frame(1000,1);gap.logic_frame(1000+5*PacingDriver::logic,6);CHECK(gap.counters().reanchors==0);
    // race_skip: a frame with steps>1 advances the clock by its steps, also right at the arrival it was expected.
    auto skip=fixed_driver(120);skip.image_cost(0.001);now=1000;frame=1;
    skip.logic_frame(now,frame);
    for(int i=0;i<40;++i){const uint64_t steps=i%5==0?3:1;now+=double(steps)*PacingDriver::logic;frame+=steps;skip.logic_frame(now,frame);CHECK(near(skip.clock(),now,1e-9));}
    CHECK(skip.counters().reanchors==0);
    // A skipped frame seen late: within one step it is slow correction, the clock does not jump.
    skip.logic_frame(now+3*PacingDriver::logic+0.003,frame+3);CHECK(skip.clock()<now+3*PacingDriver::logic+0.001 && skip.counters().reanchors==0);
    // One update a whole step late moves nothing: the next starts on schedule, and the clock must not jump there and back.
    auto once=fixed_driver(120);once.image_cost(0.001);now=1000;frame=1;
    for(int i=0;i<100;++i,++frame,now+=PacingDriver::logic)once.logic_frame(now,frame);
    const double expected=now;once.logic_frame(now+0.02,frame++);CHECK(near(once.clock(),expected,1e-9));
    now+=PacingDriver::logic;once.logic_frame(now,frame++);CHECK(near(once.clock(),now,1e-9) && once.counters().reanchors==0);
    // Logic persistently slower than 60 Hz: the clock stays with the arrivals instead of falling behind for seconds.
    auto slow=fixed_driver(120);slow.image_cost(0.001);now=1000;frame=1;
    for(int i=0;i<300;++i,++frame,now+=0.04){slow.logic_frame(now,frame);CHECK(std::abs(slow.clock()-now)<=double(PacingDriver::reanchor_after)*0.04);}
    CHECK(slow.counters().reanchors>=90);
}
static void driver_grid() {
    // The true refresh differs a little from what Windows reported: the once-a-second clock keeps the slots on it.
    const double truth=1/143.97;
    PacingDriver d;d.present_model(true);d.display(144,PacingDriver::Source::reported);d.vblank(truth,1000);
    DriveState s;Driven out;const DriveOptions o;double worst=0;
    for(uint64_t k=0;k<1200;++k) {
        const double now=1000+double(k)*PacingDriver::logic;
        if(k%60==0)d.vblank(truth,1000+std::floor((now-1000)/truth)*truth);
        drive_frame(d,s,out,o,now,now,k+1,false);
        const double phase=(s.last_target-1000)/truth;worst=std::max(worst,std::abs(phase-std::round(phase))*truth);
    }
    CHECK(worst<1e-6);CHECK(near(d.refresh_hz(),143.97,1e-6));
    // A composition clock of another rate belongs to another monitor: neither rate nor phase follow it.
    const auto hz=d.refresh_hz();const auto before=s.last_target;
    d.vblank(1.0/60,1000.0037);CHECK(d.refresh_hz()==hz);
    d.logic_frame(1000+1200*PacingDriver::logic,1201);const auto plan=d.plan(1000+1200*PacingDriver::logic);
    CHECK(plan.count && plan.slots[0].target>before);const double phase=(plan.slots[0].target-1000)/truth;CHECK(std::abs(phase-std::round(phase))*truth<1e-6);
    // An idle desktop gives a clock that moves once a second and off its lattice: the slots stay even, a sample only steers.
    {
        auto noisy=fixed_driver(144);DriveState ns;Driven no;uint32_t seed=7;
        for(uint64_t k=0;k<1200;++k) {
            const double now=1000+double(k)*PacingDriver::logic;
            if(k%60==0){seed=seed*1664525u+1013904223u;noisy.vblank(1/144.0,now+double(seed)/4294967295.0/144);}
            drive_frame(noisy,ns,no,o,now,now,k+1,false);
        }
        CHECK(ns.longest<(1+1.0/16+1e-6)/144 && ns.shortest>(1-1.0/16-1e-6)/144);
    }
    // No composition clock: the first present anchors, and flips the swapchain wait saw pull the phase over.
    PacingDriver blind;blind.present_model(true);blind.display(120,PacingDriver::Source::reported);DriveState bs;Driven bo;
    const double flips=1000.0031;double off=0;
    for(uint64_t k=0;k<600;++k) {
        const double now=1000+double(k)*PacingDriver::logic;
        drive_frame(blind,bs,bo,o,now,now,k+1,false);
        blind.observed_flip(flips+std::floor((now-1000)*120)/120);
        const double phase=(bs.last_target-flips)*120;off=std::abs(phase-std::round(phase))/120;
    }
    CHECK(off<0.00002);
    // The Present call goes out after the refresh before the slot (the swapchain cannot show it early), VRR at the slot.
    auto queued=fixed_driver(120);CHECK(near(queued.issue(1001),1001-1.0/120+0.0005,1e-9));
    queued.present_model(false);CHECK(queued.issue(1001)==1001);
    // Where a late image lands.
    auto late=fixed_driver(100);CHECK(late.shown(1000.05,1000.04)==1000.05);CHECK(near(late.shown(1000.05,1000.0512),1000.06,1e-9));
}
// The margin follows the worst recent cost, slowly: a change never shows as a jump in t.
struct PhaseRun {double images=0,passed=0,budget=0,margin=0;};
static PhaseRun phase_run(double hz,double cost);
static void margin_ramp() {
    TimePolicy p(144);CHECK(near(p.margin(),TimePolicy::min_margin_seconds));
    p.image_cost(0.003);
    for(int i=0;i<50;++i){const double before=p.margin();p.logic_frame();CHECK(p.margin()-before<=TimePolicy::margin_up+1e-12 && p.margin()>before);}
    CHECK(near(p.margin(),0.007,1e-9));p.logic_frame();CHECK(near(p.margin(),0.007,1e-9)); // 2 x 3 + 1
    // The usual lateness of the logic frames comes on top: an update's length varies.
    p.arrival_late(0.001);for(int i=0;i<10;++i)p.logic_frame();CHECK(near(p.margin(),0.008,1e-9));p.arrival_late(0);
    for(size_t i=0;i<TimePolicy::cost_window;++i)p.image_cost(0.0005);
    for(int i=0;i<300;++i){const double before=p.margin();p.logic_frame();CHECK(before-p.margin()<=TimePolicy::margin_down+1e-12 && before-p.margin()>=-1e-12);}
    CHECK(near(p.margin(),TimePolicy::min_margin_seconds,1e-9)); // Never under the old fixed margin.
    // Needing more than one logic step is real images only, and the margin itself never passes it.
    TimePolicy over(1000);over.image_cost(0.0077);over.logic_frame();CHECK(over.margin_needed()<=TimePolicy::logic_seconds && !over.real_only());
    over.image_cost(0.0085);over.logic_frame();CHECK(over.margin_needed()>TimePolicy::logic_seconds && !over.real_only());
    for(int i=0;i<400;++i)over.logic_frame();CHECK(near(over.margin(),TimePolicy::logic_seconds,1e-9));
    // The ratio follows it without a step: display time to logic time moves by at most one ramp step per logic frame.
    auto d=fixed_driver(240,0.0011);DriveOptions o;o.cost=0.001;double now=1000;uint64_t frame=1,last_frame=0;double last=0;double worst=0;
    for(int i=0;i<900;++i,++frame,now+=PacingDriver::logic) {
        o.cost=i>=300 && i<400?0.003:0.001;
        d.image_cost(o.cost);d.logic_frame(now,frame);const auto plan=d.plan(now);
        for(uint32_t k=0;k<plan.count;++k)if(!plan.slots[k].real) {
            const double state=plan.slots[k].target-(double(frame)-2+plan.slots[k].t)/60; // display time minus shown logic time
            if(last_frame && frame==last_frame+1)worst=std::max(worst,std::abs(state-last));
            last=state;last_frame=frame;
            d.started(plan.slots[k],now);d.presented(plan.slots[k].target,plan.slots[k].target);
        }
    }
    if(worst>TimePolicy::margin_up+1e-9)std::fprintf(stderr,"margin step %.9f\n",worst);CHECK(worst<=TimePolicy::margin_up+1e-9);
    // Slots with the margin: the examples that lost a slot in every step now show about every refresh.
    for(const auto& e:{std::pair{144.0,0.003},std::pair{240.0,0.003},std::pair{120.0,0.004}}) {
        const auto run=phase_run(e.first,e.second);
        std::printf("Margin example: %g Hz %.1f ms: %.1f images/s; margin %.2f ms.\n",e.first,e.second*1000,run.images,run.margin*1000);
        CHECK(run.images>=0.97*e.first);
    }
    // Under VRR nothing holds a Present, so slots after the next arrival cannot be rendered in time. Reported, not asserted.
    for(double cost:{0.001,0.003,0.005}) {
        PacingDriver v;v.present_model(true);CHECK(v.vrr(48,144,PacingDriver::Source::reported));DriveOptions c;c.cost=cost;c.frames=600;const auto r=drive(v,c);
        std::printf("VRR 48-144, %.0f ms: %.1f images/s, margin %.2f ms, passed %llu budget %llu.\n",cost*1000,double(r.images)/r.seconds,v.margin()*1000,(unsigned long long)v.counters().skip_passed,(unsigned long long)v.counters().skip_budget);
    }
}
static void driver_load() {
    // A single cost spike cannot veto blends throughout the sample window.
    auto d=fixed_driver(120);DriveState s;Driven out;DriveOptions o;double now=1000;uint64_t frame=1;
    for(int i=0;i<200;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only());
    o.cost=0.020;drive_frame(d,s,out,o,now,now,frame++,false);now+=PacingDriver::logic;CHECK(!d.real_only());
    o.cost=0.001;const auto blends=out.blends;
    for(size_t i=0;i<TimePolicy::cost_window-1;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only() && out.blends>blends && near(d.real_p90(),0.001));
    for(int i=0;i<4;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only() && out.blends>blends);
    // A load's one huge sample sits in the worst-case window for a while. It must not build into a debt that outlives it.
    {
        auto spiked=fixed_driver(144);DriveState ss;Driven so;DriveOptions c;double at=1000;uint64_t id=1;
        for(int i=0;i<30;++i,++id,at+=PacingDriver::logic)drive_frame(spiked,ss,so,c,at,at,id,false);
        c.cost=0.2;drive_frame(spiked,ss,so,c,at,at,id++,false);at+=PacingDriver::logic;c.cost=0.001;
        for(size_t i=0;i<TimePolicy::cost_window;++i,++id,at+=PacingDriver::logic){ss.last_target=-1;drive_frame(spiked,ss,so,c,at,at,id,false);} // the window empties; targets under a worst case are not real times
        CHECK(!spiked.real_only() && spiked.counters().real_dropped==0);
        Driven later;ss.last_target=-1;for(int i=0;i<60;++i,++id,at+=PacingDriver::logic)drive_frame(spiked,ss,later,c,at,at,id,false);
        CHECK(later.images>=60 && later.blends>0 && later.dropped_steps==0 && spiked.counters().real_dropped==0);
    }
    // Worst cases above the logic step for good: every real image still goes out, none starved by the estimate.
    {
        auto over=fixed_driver(144);DriveOptions c;c.cost=0.030;c.frames=300;const auto got=drive(over,c);
        CHECK(!over.real_only() && got.reals==c.frames && got.blends==0 && over.counters().real_dropped==0);
    }
    // Work that ran long: a slot that has passed by the time it could start is skipped, not shown late.
    auto late=fixed_driver(240);late.image_cost(0.001);late.logic_frame(1000,1);const auto plan=late.plan(1000);
    auto first=plan.slots[0];CHECK(plan.count>=3 && !late.admit(first,first.target) && late.counters().skip_passed==1);
    // No blend may run into the next arrival. High load at 120 Hz: real 6 ms, blend 6 ms, then the budget is gone.
    for(double hz:{120.0,144.0,240.0})for(double cost:{0.001,0.002,0.003,0.0045,0.006,0.0075}) {
        auto loaded=fixed_driver(hz);DriveOptions high;high.cost=cost;const auto r=drive(loaded,high);
        CHECK(r.gpu_over<=1e-9);
    }
    // The next frame's own consumption comes first: a busy render thread leaves no room for the late blends.
    auto busy=fixed_driver(240);DriveOptions b;b.busy=0.023;const auto r=drive(busy,b);
    CHECK(busy.counters().skip_budget>0 && r.images<uint64_t(240*r.seconds));
    auto idle=fixed_driver(240);const auto ri=drive(idle,{});CHECK(idle.counters().skip_budget==0 && ri.images>r.images);
    // Slots lost for lack of time, per display and cost; a phase-locked refresh loses the same slot every step.
    margin_ramp();
    std::puts("Driver slots; settled, 40 display phases. images/s and lost slots/s (too late + over budget).");
    std::puts("Display   cost_ms   images/s  passed/s  budget/s margin_ms");
    for(double hz:{120.0,144.0,165.0,180.0,240.0})for(double cost:{0.001,0.002,0.003,0.004,0.005,0.0065}) {
        const auto run=phase_run(hz,cost);
        std::printf("%-9g %7.1f %10.1f %9.1f %9.1f %9.2f\n",hz,cost*1000,run.images,run.passed,run.budget,run.margin*1000);
    }
}
static PhaseRun phase_run(double hz,double cost) {
    PhaseRun out;double seconds=0;
    for(int phase=0;phase<40;++phase) {
        auto p=fixed_driver(hz,double(phase)/(40*hz));DriveOptions run;run.cost=cost;run.frames=200;drive(p,run); // past the margin's ramp
        const auto before=p.counters();DriveState s;Driven got;
        for(uint64_t k=0;k<400;++k) {
            const double now=run.first+double(k+200)*PacingDriver::logic;
            drive_frame(p,s,got,run,now,now,k+201,false);
        }
        out.images+=double(got.images);out.passed+=double(p.counters().skip_passed-before.skip_passed);out.budget+=double(p.counters().skip_budget-before.skip_budget);
        out.margin=p.margin();seconds+=400*PacingDriver::logic;
    }
    out.images/=seconds;out.passed/=seconds;out.budget/=seconds;return out;
}
static void driver_rate_change() {
    auto d=fixed_driver(144);DriveState s;Driven out;DriveOptions o;o.cost=0.003;double now=1000;uint64_t frame=1;
    for(int i=0;i<100;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only());
    // To a slow monitor: real images at once. Back to a fast one: the measured cost is still known, no blind first frame.
    CHECK(d.display(60,PacingDriver::Source::reported));CHECK(d.real_only());s.last_target=-1;
    CHECK(!d.display(60.01,PacingDriver::Source::reported)); // within 0.1%: the same rate
    const auto blends=out.blends;
    for(int i=0;i<100;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(out.blends==blends);
    CHECK(d.display(240,PacingDriver::Source::reported));CHECK(!d.real_only());
    CHECK(d.display(180,PacingDriver::Source::reported));
    o.cost=0.0048;for(int i=0;i<100;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only());
    const auto before=out.images;for(int i=0;i<600;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(out.images-before>uint64_t(90*10) && out.images-before<=uint64_t(180*10)+1);
    // No source yet: real images with what comes back from the Presents. Sensible with an empty query_display.
    PacingDriver none;CHECK(!none.display(0,PacingDriver::Source::reported));CHECK(none.refresh_hz()==0 && none.real_only());
    none.present_model(true);none.image_cost(0.001);none.logic_frame(1000,1);const auto plan=none.plan(1000);
    CHECK(plan.count==1 && plan.slots[0].real && near(plan.slots[0].target,1000.001,1e-9));
    for(int i=0;i<RefreshEstimator::window;++i)none.present_interval(1.0/144);
    CHECK(none.source()==PacingDriver::Source::estimate && near(none.refresh_hz(),144,1e-6));
    now=1000;for(uint32_t i=2;i<40;++i){now+=PacingDriver::logic;none.image_cost(0.001);none.logic_frame(now,i);}
    CHECK(!none.real_only() && none.first_blend(now)>=0);
    // What Windows reported wins over the estimate, and an override wins over both.
    CHECK(none.display(100,PacingDriver::Source::reported));for(int i=0;i<200;++i)none.present_interval(1.0/144);CHECK(near(none.refresh_hz(),100));
    PacingDriver forced;forced.display(75,PacingDriver::Source::forced);forced.vblank(1/144.0,1000);CHECK(near(forced.refresh_hz(),75));
}
static void cost_percentiles() {
    RecentCosts costs;CHECK(costs.empty() && costs.p50()==0 && costs.p90()==0);
    costs.add(0.005);CHECK(!costs.empty() && near(costs.p50(),0.005) && near(costs.p90(),0.005));
    for(size_t i=1;i<RecentCosts::window;++i)costs.add(0.005);
    for(int i=0;i<3;++i)costs.add(0.010);
    CHECK(near(costs.p50(),0.005) && near(costs.p90(),0.005));
    costs.add(0.010);CHECK(near(costs.p90(),0.010)); // Four of 32 samples are above p90.
    for(size_t i=0;i<RecentCosts::window;++i)costs.add(0.002);
    CHECK(near(costs.p50(),0.002) && near(costs.p90(),0.002));
    for(double invalid:{-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        bool threw=false;try{costs.add(invalid);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    }
    CHECK(near(costs.p90(),0.002));
    TimePolicy separate(144);separate.image_cost(0.008);separate.blend_cost(0.005);
    CHECK(near(separate.margin_needed(),0.014));
    bool threw=false;try{sim::cost_run(0,{});}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
    sim::GuestLoad invalid;invalid.patch=-1;
    threw=false;try{sim::cost_run(144,invalid);}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
}
static void driver_per_slot() {
    // An overrun holds back the next slot, while the usual price stays at 5 ms.
    {
        auto d=fixed_driver(180);d.image_cost(0.001);
        for(size_t i=0;i<TimePolicy::cost_window;++i)d.blend_cost(0.005);
        d.logic_frame(1000,1);d.gpu_idle(1000);
        const auto plan=d.plan(1000);CHECK(plan.count>=2);
        d.started(plan.slots[0],1000);d.blend_cost(0.010);
        auto next=plan.slots[1];CHECK(!d.admit(next,1000) && near(d.cost(),0.005));
        d.gpu_idle(1000.010);d.logic_frame(1000+PacingDriver::logic,2);
        CHECK(d.first_blend(d.clock())>=0 && near(d.cost(),0.005));
    }
    // Skipping a refresh must not shift the next image's alpha or lock later pairs into a lower cadence.
    for(double hz:{120.0,144.0,180.0})for(double phase:{0.0,0.001,0.003}) {
        auto d=fixed_driver(hz,phase);DriveOptions o;o.cost=0.00774;o.frames=300;
        drive(d,o);DriveState s;Driven out;
        const auto before=d.counters();
        for(uint64_t i=0;i<300;++i) {
            const double now=o.first+double(i+300)*PacingDriver::logic;
            drive_frame(d,s,out,o,now,now,i+301,true);
        }
        const auto& c=d.counters();
        CHECK(!d.real_only() && out.blends>0 && out.spread()<1e-6 && std::abs(out.t_low)<1e-6);
        CHECK(c.slots-before.slots>=out.images && c.skip_passed+c.skip_budget>0);
        CHECK(out.gpu_over<=1e-9 && s.shortest>=1/hz-1e-7);
        std::printf("Per-slot %g Hz, phase %.1f ms, blend 7.74 ms: %.1f images/s, %llu slots, %llu issued.\n",
            hz,phase*1000,double(out.images)/5,(unsigned long long)(c.slots-before.slots),(unsigned long long)out.images);
    }
    // The measured replay can be slower than the real list; that cost and the queued real work both count.
    auto d=fixed_driver(180);d.image_cost(0.001);d.blend_cost(0.00774);d.logic_frame(1000,1);
    CHECK(near(d.cost(),0.00774));
    const auto plan=d.plan(1000);
    double gpu=1000.001;
    for(uint32_t i=0;i<plan.count;++i)if(!plan.slots[i].real) {
        gpu+=0.00774;CHECK(gpu<=plan.slots[i].target+1e-9);
        CHECK(near(plan.slots[i].t,(plan.slots[i].target-d.latency()-(d.clock()-PacingDriver::logic))*60,1e-6));
    }
    d.blend_cost(0.1);
    for(uint64_t frame=2;frame<=TimePolicy::cost_window+1;++frame)d.logic_frame(1000+double(frame-1)*PacingDriver::logic,frame);
    CHECK(near(d.cost(),0.001) && d.first_blend(d.clock())>=0);
    // One overdue replay never vetoes another slot that is still reachable in the same pair.
    auto late=fixed_driver(180);late.image_cost(0.001);late.logic_frame(1000,1);const auto slots=late.plan(1000);
    CHECK(slots.count>=2);auto missed=slots.slots[0],next=slots.slots[1];
    CHECK(!late.admit(missed,missed.target) && late.admit(next,missed.target));
    auto queue=fixed_driver(180);queue.image_cost(0.001);queue.logic_frame(1000,1);const auto queued=queue.plan(1000);
    auto candidate=queued.slots[0];queue.real_submitted(candidate.target);
    CHECK(!queue.admit(candidate,1000));
    queue.gpu_idle(1000);CHECK(queue.admit(candidate,1000));
}
static void driver_vrr() {
    PacingDriver d;d.present_model(true);CHECK(d.vrr(48,144,PacingDriver::Source::reported));CHECK(d.is_vrr());
    CHECK(near(d.refresh_hz(),144*PacingDriver::vrr_cap,1e-9));
    CHECK(d.issue(1001)==1001); // Present(0, tearing): the call is the image
    DriveState s;Driven out;DriveOptions o;double now=1000;uint64_t frame=1;
    for(int i=0;i<600;++i,++frame,now+=PacingDriver::logic) {
        drive_frame(d,s,out,o,now,now,frame,i>60);
    }
    CHECK(!d.real_only());CHECK(s.shortest*144*PacingDriver::vrr_cap>=1-1e-6);CHECK(s.longest<1.0/48);
    CHECK(out.spread()<1e-6);CHECK(out.images>=uint64_t(0.95*144*PacingDriver::vrr_cap*10));
    // VRR keeps its panel cap; GPU readiness moves individual slots without changing a mode.
    o.cost=0.0075;for(int i=0;i<60;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);CHECK(!d.real_only() && near(d.refresh_hz(),144*PacingDriver::vrr_cap,1e-6));
    o.cost=0.010;const auto blends=out.blends;for(int i=0;i<60;++i,++frame,now+=PacingDriver::logic)drive_frame(d,s,out,o,now,now,frame,false);
    CHECK(!d.real_only() && out.blends>=blends && out.reals>=55);
    // Ranges that cannot carry it: the caller stays on the fixed path.
    PacingDriver bad;CHECK(!bad.vrr(0,144,PacingDriver::Source::reported) && !bad.vrr(144,144,PacingDriver::Source::reported) && !bad.is_vrr());
    CHECK(bad.vrr(48,60,PacingDriver::Source::reported) && bad.real_only());
    // A move to a fixed display leaves VRR.
    CHECK(d.display(144,PacingDriver::Source::reported) && !d.is_vrr());
}
// A display that does not do what its mode says, and everything else the real thing does and WARP cannot show.
static void driver_real_present() {
    CHECK(image_turn(0.9,1,1.005,-1)==ImageTurn::wait);
    CHECK(image_turn(1.0,1,1.005,1.007)==ImageTurn::show);
    CHECK(image_turn(1.0046,1,1.005,1.007)==ImageTurn::drop); // Too close to its refresh.
    CHECK(image_turn(1.0046,1,1.005,-1)==ImageTurn::show);    // Late is better than nothing when nothing follows.
    CHECK(image_turn(1.008,1,1.005,1.007)==ImageTurn::drop);  // The next one is due.
    CHECK(image_turn(1.0,1,1,1.01)==ImageTurn::show);         // No grid: the call is the image.
    constexpr double hz=143.999;
    const auto driver=[&]{PacingDriver d;d.display(hz,PacingDriver::Source::reported);d.vblank(1/hz,1000);return d;};
    // Flipping directly, on the measured load. The images land where the plan says, at about every refresh.
    {
        auto d=driver();sim::Swapchain swap(hz,true);sim::RealRun run(d,swap,{});
        run.run(600);run.reset();run.run(3600);const auto r=run.result();
        std::printf("Direct flips, 144 Hz: %.1f images/s, %.2f%% on target, motion p50 %.2f p99 %.2f ms, lag %.1f ms, GPU stall %.1f ms, longest gap %.1f ms, margin %.1f ms.\n",r.images_per_second,r.on_target_share*100,r.p50_motion_ms,r.p99_motion_ms,r.worst_lag*1000,r.worst_gpu_stall*1000,r.longest_gap*1000,d.margin()*1000);
        CHECK(d.source()==PacingDriver::Source::reported && !d.real_only());
        CHECK(r.images_per_second>=0.9*hz);CHECK(r.on_target_share>=0.98);CHECK(r.p99_motion_ms<=3);
        CHECK(r.worst_lag<=0.008);CHECK(r.worst_gpu_stall<=0.008);
    }
    // The kernel misses a flip now and then: one late image, not a whole run of them a refresh behind.
    {
        auto d=driver();sim::Swapchain swap(hz,true);swap.miss_every(251);sim::RealRun run(d,swap,{});
        run.run(600);run.reset();run.run(3600);const auto r=run.result();
        std::printf("Direct flips with a missed flip per 251: %.1f images/s, %.2f%% on target, %llu dropped, motion p99 %.2f ms.\n",r.images_per_second,r.on_target_share*100,(unsigned long long)r.dropped,r.p99_motion_ms);
        CHECK(r.on_target_share>=0.98);CHECK(r.dropped>=20 && r.dropped<=120);CHECK(r.p99_motion_ms<=8);
    }
    // Composed on the mode's own clock: every flip a refresh late. Waiting for each one before the next would halve the images.
    {
        auto d=driver();sim::Swapchain swap(hz,true);swap.composed_with_stats();sim::RealRun run(d,swap,{});
        run.run(120);CHECK(d.flip_lag()==1);
        run.reset();run.run(1800);const auto r=run.result();
        std::printf("Composed on the mode's clock: %.1f images/s, lag %u, motion p99 %.2f ms, GPU stall %.1f ms.\n",r.images_per_second,d.flip_lag(),r.p99_motion_ms,r.worst_gpu_stall*1000);
        CHECK(r.images_per_second>=0.9*hz);CHECK(r.p99_motion_ms<=3);CHECK(r.worst_gpu_stall<=0.008 && r.worst_lag<=0.008);
    }
    {
        PacingDriver d;for(int i=0;i<200;++i){d.flip_late(i%7==0?1:0);CHECK(d.flip_lag()==0);} // A missed flip now and then is not a lag.
        for(uint32_t i=0;i<PacingDriver::flip_run_needed;++i)d.flip_late(1.02);
        CHECK(d.flip_lag()==1);
        for(int i=0;i<200;++i){d.flip_late(i%7==0?0:1);CHECK(d.flip_lag()==1);}
        for(uint32_t i=0;i<PacingDriver::flip_run_needed;++i)d.flip_late(-0.04);
        CHECK(d.flip_lag()==0);
        for(uint32_t i=0;i<PacingDriver::flip_run_needed;++i)d.flip_late(9);
        CHECK(d.flip_lag()==PacingDriver::max_flip_lag);
    }
    // A composed window on a 60 Hz clock under the 144 Hz mode: this is what int38-b1..b3 ran into. The Presents must not fill
    // the chain and stall the queue behind them, and the driver must find the true rate from the clock.
    {
        auto d=driver();sim::Swapchain swap(60.02,false);sim::RealRun run(d,swap,{});
        run.run(90);
        CHECK(d.source()==PacingDriver::Source::composition);CHECK(std::abs(d.refresh_hz()-60.02)<1);CHECK(d.real_only());
        run.reset();run.run(3600);const auto r=run.result();
        std::printf("Composed on 60 Hz: %.1f images/s, lag %.1f ms, GPU stall %.1f ms.\n",r.images_per_second,r.worst_lag*1000,r.worst_gpu_stall*1000);
        CHECK(r.images_per_second>=50 && r.images_per_second<=60.5);
        CHECK(r.worst_lag<=0.008);CHECK(r.worst_gpu_stall<=0.008);
        // Even before the driver knows: the first second of a race after the window loses the foreground.
        auto blind=driver();sim::Swapchain unknown(60.02,false);sim::RealRun early(blind,unknown,{});
        early.run(30);const auto first=early.result();CHECK(first.worst_gpu_stall<=0.008 && first.worst_lag<=0.008);
        // Back in the foreground: refreshes of the mode again, blends follow within a second.
        swap.clock(hz);swap.direct(true);run.run(90);
        CHECK(d.source()==PacingDriver::Source::reported);CHECK(near(d.refresh_hz(),hz,0.01));CHECK(!d.real_only());
        run.reset();run.run(1200);const auto again=run.result();CHECK(again.images_per_second>=0.9*hz);
    }
    // A clock on a multiple of the mode tells nothing about the rate; it still may not hurt the logic.
    {
        PacingDriver d;d.display(120,PacingDriver::Source::reported);d.vblank(1.0/120,1000);sim::Swapchain swap(60,false);sim::RealRun run(d,swap,{});
        run.run(600);const auto r=run.result();CHECK(d.source()==PacingDriver::Source::reported);
        CHECK(r.images_per_second<=60.5 && r.images_per_second>=50);CHECK(r.worst_gpu_stall<=0.008 && r.worst_lag<=0.008);
    }
    // A clock that really is on the mode's refreshes is never taken for another, however rarely it is looked at.
    {
        auto d=driver();double last=1000;
        for(int i=0;i<4000;++i){last+=double(2+i%3)/hz;d.composition(last);}
        CHECK(d.source()==PacingDriver::Source::reported);
    }
    // An override and VRR are not second-guessed.
    {
        PacingDriver forced;forced.display(144,PacingDriver::Source::forced);PacingDriver v;CHECK(v.vrr(48,144,PacingDriver::Source::reported));double last=1000;
        for(int i=0;i<200;++i){last+=1.0/60;forced.composition(last);v.composition(last);}
        CHECK(near(forced.refresh_hz(),144) && forced.source()==PacingDriver::Source::forced && v.is_vrr());
        // Frame statistics moving: direct flips, whatever the clock seems to say.
        auto d=driver();last=1000;
        for(int i=0;i<200;++i){last+=1.0/60;d.composition(last,true);}
        CHECK(d.source()==PacingDriver::Source::reported);
    }
    // A frame that may not blend in a race keeps to the time line; only outside a race does a real image go out at once.
    {
        auto d=driver();d.image_cost(0.001);d.logic_frame(1000,1);
        const auto line=d.plan(1000,false,true);CHECK(line.count==1 && line.slots[0].real && line.slots[0].t==1);
        CHECK(std::abs(line.slots[0].target-(1000+d.margin()+PacingDriver::logic))<=0.5/hz+1e-9);
        auto menu=driver();menu.image_cost(0.001);menu.logic_frame(1000,1);
        const auto at_once=menu.plan(1000,false,false);CHECK(at_once.count==1 && at_once.slots[0].target<1000+0.001+1/hz+1e-9);
        // No blend affordable in a race: still one image per step.
        auto late=driver();late.image_cost(0.001);late.logic_frame(1000,1);
        const auto over=late.plan(1000+PacingDriver::logic+0.02,true,true);CHECK(over.count==1 && over.slots[0].real);
    }
}
static void driver_race_costs() {
    for(bool z13:{false,true}) {
        const double hz=z13?180:144;
        sim::GuestLoad load;load.cost=0.006;load.real_spread=0.002;load.blend=z13?0.00774:0.005;
        load.blend_spike=z13?0:0.005;load.blend_spike_every=z13?0:47;
        // Isolate the supplied GPU workload with 1 ms recording/tracking and a 0.25 ms patch.
        load.busy=0.001;load.track=0.001;load.patch=0.00025;
        const auto r=sim::cost_run(hz,load);const auto c=r.counters;
        CHECK(c.real_dropped==0 && r.real_completed==3600);
        CHECK(r.worst_real_delay<=PacingDriver::logic+PacingDriver::overrun_seconds);
        CHECK(r.worst_lateness<=1/hz+1e-9 && r.late*100<=2*(c.blends+c.reals));
        if(!z13){CHECK(r.images_per_second>=110);CHECK(r.margin<0.0155);}
        else CHECK(r.images_per_second>=60 && r.images_per_second<=hz);
        std::printf("Race costs %s: %.3f issued/s, passed %llu budget %llu real_dropped %llu, margin %.3f ms, late %llu, worst late %.3f ms.\n",
            z13?"Z13 180 Hz":"i7 144 Hz",r.images_per_second,(unsigned long long)c.skip_passed,
            (unsigned long long)c.skip_budget,(unsigned long long)c.real_dropped,r.margin*1000,
            (unsigned long long)r.late,r.worst_lateness*1000);
    }
}
static void driver_settings() {
    CHECK(!parse_vrr_switch("") && !parse_vrr_switch("off") && parse_vrr_switch("on"));
    CHECK(vrr_range_in_mode({48,165},143.999).max_hz==143.999 && vrr_range_in_mode({48,165},143.999).min_hz==48 && vrr_range_in_mode({48,144},165).max_hz==144 && vrr_range_in_mode({48,165},0).max_hz==165);
    CHECK(near(parse_refresh_hz("143.97"),143.97) && near(parse_refresh_hz("60"),60));
    const auto range=parse_vrr_range("48-144");CHECK(range.min_hz==48 && range.max_hz==144);
    const auto rejects=[](auto f){bool threw=false;try{f();}catch(const std::invalid_argument&){threw=true;}CHECK(threw);};
    rejects([]{parse_vrr_switch("1");});rejects([]{parse_refresh_hz("0");});rejects([]{parse_refresh_hz("x");});rejects([]{parse_refresh_hz("");});
    rejects([]{parse_vrr_range("144");});rejects([]{parse_vrr_range("144-48");});rejects([]{parse_vrr_range("48-");});
}
int main() {
    hand_metrics();interval_window();dropped_images();rolling_fit();even_sequence();models_and_policy();baseline();
    refresh_estimator();time_policy();cost_percentiles();real_only_displays();affordable_displays();time_based_results();comparison_table();
    driver_settings();driver_fixed_rates();driver_plan_shape();driver_clock();driver_grid();driver_load();driver_rate_change();driver_per_slot();driver_vrr();driver_real_present();driver_race_costs();
    if(failures){std::fprintf(stderr,"live_pacing_test: %d failure(s)\n",failures);return 1;}
    std::puts("live_pacing_test: ok");return 0;
}
