// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "l4b.h"
#include "pso_phase.h"
#include "load_gate.h"
#include "smooth_load.h"
#include "../diagnostics.h"
#include <Windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <future>
#include <mutex>
#include <set>
#include <unordered_set>
#include <vector>

namespace core::live {
class PsoJobs {
    std::mutex mutex;
    std::condition_variable work;
    struct Job {std::string key;std::packaged_task<void()> task;bool pipeline;bool shader=false;};
    std::atomic<uint32_t> shaders_submitted{0},shaders_finished{0};
    std::deque<Job> shaders,urgent,background;
    // PSO2 warm-up: lowest priority, never taken while boot/loading, dropped on stop. Empty when warm-up is off.
    std::deque<Job> warm,shaders_warm;
    std::vector<std::string> active;
    std::set<std::string> completed,demanded;
    bool stopping=false,cancelled=false,boot=false,loading=false,retire_surplus=false,menus=false;
    const bool wakeable=bool(pso1_config()&pso1_load_enqueue);
    // B10: while frames are animated (everything except the boot wait) lanes stay at BELOW_NORMAL, at most anim.lanes
    // run, on anim.cpus. Urgent work still goes first: only thread priority, lane count and placement change.
    const AnimPolicy anim=anim_policy();
    size_t busy=0; // lanes running a job (caller holds mutex)
public:
    // LOADHOOK holds the guest on these jobs: PSO lanes also drain the shader queue, so readiness never
    // waits behind one serial DXC lane. Off keeps the original single shader lane.
    const bool shared_shader_lanes=loadhook_config();
private:
    unsigned boot_count,play_count;
    bool shader_done=false;
    HANDLE done{};
    std::vector<std::thread> workers;
    std::atomic<size_t> finished_{};
public:
    explicit PsoJobs(const L4BConfig& c):boot_count(c.flags&l4b_workers?c.workers:1),play_count(c.flags&l4b_workers?c.play_workers:1) {
        const unsigned count=c.flags&l4b_workers?std::max(c.workers,c.play_workers):1;active.resize(count+1);
        done=CreateEventW(nullptr,FALSE,FALSE,nullptr);require(done!=nullptr,"cannot create PSO job event");
    }
    void start() {
        const unsigned count=unsigned(active.size()-1);
        core::diagnostic_log("LIVE pso_anim lanes=%u physical=%u boot_lanes=%u cpus=%zu decode_cpus=%zu\n",anim.lanes,anim.physical,boot_count,anim.cpus.lanes.size(),anim.cpus.decode.size());
        try {for(unsigned lane=0;lane<=count;++lane){workers.emplace_back([this,lane] {
            {std::lock_guard lock(mutex);SetThreadPriority(GetCurrentThread(),boot?THREAD_PRIORITY_ABOVE_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);} // A late start must not undo boot_phase.
            const auto name=lane?L"Core PSO compilation "+std::to_wstring(lane):L"Core shader compilation";
            SetThreadDescription(GetCurrentThread(),name.c_str());
            for(;;) {
                Job job;bool elevated=false;
                {std::unique_lock lock(mutex);work.wait(lock,[&]{return !lane?(stopping || !shaders.empty() || warm_ready(shaders_warm)):
                    ((stopping && shader_done) || (retire_surplus && lane>play_count) || ((stopping || lane<=lane_limit()) &&
                        anim_slot() && (!urgent.empty() || !background.empty() || (shared_shader_lanes && !stopping && !shaders.empty()) || warm_ready(warm))));});
                    if(lane && retire_surplus && lane>play_count && !stopping)return;
                    auto& queue=!lane?(shaders.empty() && warm_ready(shaders_warm)?shaders_warm:shaders):!urgent.empty()?urgent:
                        (shared_shader_lanes && !stopping && !shaders.empty() && !(necessary && !background.empty()))?shaders:(background.empty() && warm_ready(warm))?warm:background;
                    if(queue.empty()){if(!lane){shader_done=true;work.notify_all();}return;}
                    job=std::move(queue.front());queue.pop_front();active[lane]=job.key;++busy;elevated=boot || (loading && !anim.lanes);
                    SetThreadPriority(GetCurrentThread(),elevated?THREAD_PRIORITY_ABOVE_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);}
                job.task();if(job.pipeline)++finished_;if(job.shader)++shaders_finished;
                {std::lock_guard lock(mutex);completed.insert(job.key);active[lane].clear();--busy;}SetEvent(done);
                if(anim.lanes)work.notify_all(); // a slot is free
            }
        });
            if(anim.lanes)select_cpus(workers.back().native_handle(),anim.cpus.lanes);}
        }catch(...){stop();throw;}
    }
    ~PsoJobs() {stop();if(done)CloseHandle(done);}
private:
    // Callers hold mutex. Warm-up never runs during boot or loading (those keep their elevated lanes and priority).
    bool warm_ready(const std::deque<Job>& queue) const {return !stopping && !boot && !loading && !queue.empty();}
    // Menus with warm-up work left use the boot lane count at BELOW_NORMAL; races keep play_count.
    size_t lane_limit() const {
        const size_t limit=loading?active.size()-1:boot?boot_count:(menus && !warm.empty())?boot_count:play_count;
        return anim.lanes && !boot?(std::min)(limit,size_t(anim.lanes)):limit;
    }
    // Lane 0 may always start, so a PSO job that needs lane-0 work can never deadlock on the cap; it counts in `busy`.
    bool anim_slot() const {return !anim.lanes || boot || stopping || busy<anim.lanes;}
    // BOOT2: the PSOs the menus need go ahead of the shader translations the title queues as it loads (several hundred,
    // about 110 s on a first launch); their own shaders are already translated when they reach the background queue.
    bool necessary=false;
public:
    HANDLE event() const {return done;}
    void necessary_phase(bool value) {{std::lock_guard lock(mutex);necessary=value;}work.notify_all();}
    // Shader translations queued and finished, for the progress panel.
    std::pair<uint32_t,uint32_t> shader_progress() const {return {shaders_submitted.load(),shaders_finished.load()};}
    // For the progress log: queue sizes, lanes busy and what each lane runs.
    std::string debug_state() {
        std::lock_guard lock(mutex);
        std::string out="urgent="+std::to_string(urgent.size())+" background="+std::to_string(background.size())+" shaders="+std::to_string(shaders.size())+
            " warm="+std::to_string(warm.size())+" shaders_warm="+std::to_string(shaders_warm.size())+" busy="+std::to_string(busy)+
            " boot="+std::to_string(boot)+" loading="+std::to_string(loading)+" menus="+std::to_string(menus)+" limit="+std::to_string(lane_limit())+" active=";
        for(const auto& key:active)if(!key.empty())out+=key.substr(0,20)+",";
        return out;
    }
    void boot_phase(bool value) {
        {std::lock_guard lock(mutex);boot=value;if(!value && !wakeable)retire_surplus=true;
            for(auto& worker:workers) {
                SetThreadPriority(worker.native_handle(),value?THREAD_PRIORITY_ABOVE_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);
                if(anim.lanes)select_cpus(worker.native_handle(),value?std::span<const ULONG>{}:std::span<const ULONG>(anim.cpus.lanes));
            }}
        work.notify_all();
    }
    // B10: loading scenes keep animating, so with the animation policy this only lets the course's jobs use the capped
    // lanes and keeps warm work out; it never raises priority. Only the boot wait (nothing animates yet) does that.
    void loading_phase(bool value) {
        {std::lock_guard lock(mutex);if(loading==value)return;loading=value;
            if(!anim.lanes)for(auto& worker:workers)SetThreadPriority(worker.native_handle(),value?THREAD_PRIORITY_ABOVE_NORMAL:THREAD_PRIORITY_BELOW_NORMAL);}
        work.notify_all();
    }
    // Helper threads a running job may add, and their placement (shader translation).
    size_t helper_limit(size_t wanted) {std::lock_guard lock(mutex);return anim.lanes && !boot?(std::min)(wanted,size_t(anim.lanes)):wanted;}
    void place_helper(HANDLE thread) {std::lock_guard lock(mutex);if(anim.lanes && !boot)select_cpus(thread,anim.cpus.lanes);}
    void stop() {
        std::deque<Job> dropped,dropped_shaders;
        {std::lock_guard lock(mutex);stopping=true;dropped.swap(warm);dropped_shaders.swap(shaders_warm);}
        work.notify_all();for(auto& worker:workers)if(worker.joinable())worker.join();
    }
    void cancel_pending() {
        {std::lock_guard lock(mutex);cancelled=true;shaders.clear();urgent.clear();background.clear();warm.clear();shaders_warm.clear();}work.notify_all();
    }
    // PSO2: whether the render thread is in menus (phase 0). Only the warm-up path calls this.
    void warm_menus(bool value) {{std::lock_guard lock(mutex);if(menus==value)return;menus=value;}work.notify_all();}
    size_t warm_queued() {std::lock_guard lock(mutex);return warm.size()+shaders_warm.size();}
    // A warm shader translation yields lane 0 to demanded shader work and to course loading.
    bool warm_yield() {std::lock_guard lock(mutex);return cancelled || stopping || boot || loading || !shaders.empty();}
    bool cancel_requested() {std::lock_guard lock(mutex);return cancelled;}
    bool idle() {
        std::lock_guard lock(mutex);
        return shaders.empty() && urgent.empty() && background.empty() && warm.empty() && shaders_warm.empty() && std::all_of(active.begin(),active.end(),[](const auto& key){return key.empty();});
    }
    size_t finished() const {return finished_.load();}
    // Queued plus running pipeline compilations (title statistics; called a few times per second).
    size_t pending_pipelines() {
        std::lock_guard lock(mutex);size_t n=0;
        for(const auto* q:{&urgent,&background,&warm})n+=size_t(std::count_if(q->begin(),q->end(),[](const Job& j){return j.pipeline;}));
        for(const auto& key:active)if(key.starts_with("pso-") || key.starts_with("copy-"))++n;
        return n;
    }
    void missing_pipeline() {++finished_;SetEvent(done);}
    void promote(const std::string& key) {
        std::lock_guard lock(mutex);
        const bool first=demanded.insert(key).second;auto it=std::find_if(background.begin(),background.end(),[&](const auto& j){return j.key==key;});
        if(it!=background.end()){urgent.push_back(std::move(*it));background.erase(it);work.notify_all();}
        // A key demanded before can no longer sit in a warm queue: submit() honours demanded.
        else if(first && !(warm.empty() && shaders_warm.empty()))promote_warm(std::unordered_set<std::string>{key});
    }
    // PSO2: one pass per queue for a whole course selection (the warm backlog holds thousands of jobs).
    void promote_many(const std::vector<std::string>& keys) {
        std::lock_guard lock(mutex);std::unordered_set<std::string> wanted;
        for(const auto& key:keys)if(demanded.insert(key).second)wanted.insert(key);
        if(wanted.empty())return;
        for(auto it=background.begin();it!=background.end();)if(wanted.contains(it->key)){urgent.push_back(std::move(*it));it=background.erase(it);}else ++it;
        promote_warm(wanted);work.notify_all();
    }
    // B7 GP-NEXT: move the matching warm jobs to the front of the warm queues (relative order kept). They stay warm
    // work: not demanded, not urgent, never taken during boot/loading. Returns how many jobs moved.
    size_t warm_front(const std::vector<std::string>& keys) {
        std::lock_guard lock(mutex);const std::unordered_set<std::string> wanted(keys.begin(),keys.end());size_t moved=0;
        for(auto* queue:{&warm,&shaders_warm}) {
            std::deque<Job> front;
            for(auto it=queue->begin();it!=queue->end();)if(wanted.contains(it->key)){front.push_back(std::move(*it));it=queue->erase(it);}else ++it;
            moved+=front.size();
            for(auto it=front.rbegin();it!=front.rend();++it)queue->push_front(std::move(*it));
        }
        return moved;
    }
private:
    void promote_warm(const std::unordered_set<std::string>& wanted) {
        bool moved=false;
        for(auto [from,to]:{std::pair{&warm,&urgent},std::pair{&shaders_warm,&shaders}}) {
            for(auto it=from->begin();it!=from->end();)if(wanted.contains(it->key)){to->push_back(std::move(*it));it=from->erase(it);moved=true;}else ++it;
        }
        if(moved)work.notify_all();
    }
public:
    std::string status(const std::string& key,bool pso) {
        std::lock_guard lock(mutex);
        if(std::find(active.begin(),active.end(),key)!=active.end())return "running";
        for(const auto* q:{pso?&urgent:&shaders,&background,pso?&warm:&shaders_warm}) {
            const auto found=std::find_if(q->begin(),q->end(),[&](const auto& job){return job.key==key;});
            if(found!=q->end())return "queued position="+std::to_string(found-q->begin());
        }
        return completed.contains(key)?"completed-after-readiness-poll":"never-queued key-mismatch";
    }
    // warm_up (PSO2): lowest-priority warm-up queue (shaders_warm on lane 0 for shader jobs) unless the key was demanded.
    template<class F> auto submit(std::string key,bool pso,F action,bool low=false,bool warm_up=false) {
        std::packaged_task<std::invoke_result_t<F>()> task(std::move(action));auto future=task.get_future().share();
        std::packaged_task<void()> job([task=std::move(task)]() mutable {task();});
        const bool pipeline=pso && (key.starts_with("pso-") || key.starts_with("copy-"));
        {std::lock_guard lock(mutex);if(cancelled)return future;
            const bool demand=demanded.contains(key);
            if(!pso)++shaders_submitted;
            (warm_up && !demand?(pso?warm:shaders_warm):pso?(low && !demand?background:urgent):shaders).push_back({std::move(key),std::move(job),pipeline,!pso});}work.notify_all();return future;
    }
};
}
