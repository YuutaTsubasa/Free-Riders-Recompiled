// SPDX-License-Identifier: GPL-3.0-or-later
#include "texture_jobs.h"
#include <Windows.h>
#include <chrono>
#include <immintrin.h>
#include <utility>

namespace core::live {
void TextureDecodeJobs::stop() {
    {std::lock_guard lock(mutex_);stopping_=true;}work_.notify_all();
    for(auto& worker:workers_)worker.join();workers_.clear();
}
TextureDecodeJobs::~TextureDecodeJobs() {
    try {finish();}catch(...){} // All jobs are drained even when a decoder fails.
    stop();
}
void TextureDecodeJobs::dispatch() {
    if(staged_.empty())return;
    if(workers_.empty()) {
        stopping_=false;
        const size_t count=(flags_&tex1_parallel)?(anim_.lanes?(std::min)(worker_count,size_t(anim_.lanes)):worker_count):1;
        try {for(size_t i=0;i<count;++i)workers_.emplace_back([this] {
            SetThreadDescription(GetCurrentThread(),L"Core texture decode");
            SetThreadPriority(GetCurrentThread(),anim_.lanes?THREAD_PRIORITY_BELOW_NORMAL:THREAD_PRIORITY_NORMAL);
            if(anim_.lanes)select_cpus(GetCurrentThread(),anim_.cpus.decode);
            for(;;) {
                Task task;
                {std::unique_lock lock(mutex_);work_.wait(lock,[&]{return stopping_ || !queued_.empty();});
                    if(queued_.empty()){if(stopping_)return;continue;}
                    task=std::move(queued_.front());queued_.pop_front();}
                task();
            }
        });}catch(...){stop();throw;}
    }
    std::lock_guard lock(mutex_);
    // Count each successfully transferred job, including a partial transfer if allocation fails.
    try {for(auto& task:staged_)if(task.valid()) {
        queued_.push_back(std::move(task));
        if(flags_&tex1_parallel)++counts_.tex_parallel_jobs;
        if(flags_&tex1_early)++counts_.tex_early_jobs;
    }}catch(...){work_.notify_all();throw;}
    staged_.clear();work_.notify_all();
}
void TextureDecodeJobs::enqueue(std::function<void()> action) {
    Task task([action=std::move(action)]() mutable {
        auto decode=std::move(action);
        // Flush write-combined upload stores before publishing completion, including on failure.
        struct Publish {~Publish(){_mm_sfence();}} publish;
        const auto start=std::chrono::steady_clock::now();decode();
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    });
    results_.push_back(task.get_future());staged_.push_back(std::move(task));
    if((flags_&tex1_early) && (!(flags_&tex1_parallel) || results_.size()>threshold))dispatch();
}
TextureDecodeJobs::Result TextureDecodeJobs::finish() {
    if(results_.empty())return {};
    const auto start=std::chrono::steady_clock::now();std::exception_ptr error;
    if((flags_&tex1_parallel) && results_.size()>threshold)try{dispatch();}catch(...){error=std::current_exception();}
    for(auto& task:staged_)if(task.valid())task();staged_.clear();
    Result result;
    for(auto& future:results_)try{result.decode_ms+=future.get();}catch(...){if(!error)error=std::current_exception();}
    results_.clear();result.work=std::exchange(counts_,{});
    if(result.work.tex_parallel_jobs || result.work.tex_early_jobs)
        result.work.ph_tex_parallel_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(error)std::rethrow_exception(error);return result;
}
}
