// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/texture_jobs.h"
#include "live/state.h"
#include <Windows.h>
#include <atomic>
#include <iostream>
#include <latch>
#include <optional>

using namespace core::live;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}

void hammer(uint32_t flags) {
    std::array<unsigned,96> values{};std::optional<std::latch> concurrent;
    TextureDecodeJobs jobs(flags);const auto caller=GetCurrentThreadId();
    for(unsigned frame=0;frame<100;++frame) {
        values.fill(0);concurrent.emplace(3);
        for(unsigned i=0;i<values.size();++i)jobs.enqueue([&,i] {
            if((flags&tex1_parallel) && i<3)concurrent->arrive_and_wait();
            if(flags&(tex1_parallel|tex1_early)) {
                CHECK(GetCurrentThreadId()!=caller);
                CHECK(GetThreadPriority(GetCurrentThread())==THREAD_PRIORITY_NORMAL);
            }
            for(unsigned n=0;n<100;++n){++values[i];std::this_thread::yield();}
        });
        const auto result=jobs.finish();
        for(auto value:values)CHECK(value==100);
        CHECK(result.work.tex_parallel_jobs==((flags&tex1_parallel)?values.size():0));
        CHECK(result.work.tex_early_jobs==((flags&tex1_early)?values.size():0));
        CHECK(!jobs.finish().work.tex_parallel_jobs);
    }
}
int main() try {
    CHECK(!_putenv_s("CORE_LIVE_PSO_ANIM_LANES","0")); // Old policy here; live_smooth covers the animation policy.
    CHECK(tex1_flags("all")==3 && !tex1_flags("none") && !tex1_flags("off"));
    CHECK(tex1_flags("parallel,early,two_frames,parallel")==7 && tex1_flags("two_frames")==4);
    for(auto value:{"","parallel,","all,early","unknown","off,early"})rejects([&]{tex1_flags(value);});
    for(auto flags:{0u,uint32_t(tex1_parallel),uint32_t(tex1_early),uint32_t(tex1_all),uint32_t(tex1_two_frames)})hammer(flags);
    for(auto flags:{uint32_t(tex1_parallel),uint32_t(tex1_all)}) {
        unsigned done=0;std::atomic<unsigned> drained{};const auto caller=GetCurrentThreadId();TextureDecodeJobs jobs(flags);
        for(size_t i=0;i<TextureDecodeJobs::threshold;++i)jobs.enqueue([&]{CHECK(GetCurrentThreadId()==caller);++done;});
        CHECK(done==0);CHECK(!jobs.finish().work.tex_parallel_jobs && done==TextureDecodeJobs::threshold);
        for(unsigned i=0;i<96;++i)jobs.enqueue([&,i]{if(i==7)throw std::runtime_error("decode failure");++drained;});
        rejects([&]{jobs.finish();});CHECK(drained==95);
        jobs.enqueue([&]{++done;});jobs.finish();CHECK(done==TextureDecodeJobs::threshold+1);
    }
    // Early dispatch completes before finish(), while parallel alone remains staged.
    for(auto flags:{uint32_t(tex1_parallel),uint32_t(tex1_early),uint32_t(tex1_all)}) {
        std::promise<void> started;auto ready=started.get_future();TextureDecodeJobs jobs(flags);
        for(unsigned i=0;i<5;++i)jobs.enqueue([&,i]{if(!i)started.set_value();});
        if(flags&tex1_early)CHECK(ready.wait_for(std::chrono::seconds(5))==std::future_status::ready);
        else CHECK(ready.wait_for(std::chrono::seconds(0))==std::future_status::timeout);
        jobs.finish();
    }
    std::atomic<unsigned> destroyed{};
    {TextureDecodeJobs jobs(tex1_all);for(unsigned i=0;i<96;++i)jobs.enqueue([&]{++destroyed;});}
    CHECK(destroyed==96);
    {TextureDecodeJobs jobs(tex1_parallel);jobs.enqueue([]{throw std::runtime_error("destructor drain");});jobs.enqueue([&]{++destroyed;});}
    CHECK(destroyed==97);
    std::cout<<"TEX1 pool checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
