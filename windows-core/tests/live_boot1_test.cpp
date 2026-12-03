// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/boot1.h"
#include "live/pso_jobs.h"
#include "live/pso_library.h"
#include "live/preparation_screen.h"
#include "live/fence_wait.h"
#include <wrl/implements.h>
#include <iostream>

using namespace core::live;
using Microsoft::WRL::ComPtr;
#define CHECK(x) require(bool(x),#x)
using namespace std::chrono_literals;

struct FakeLibrary : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,ID3D12PipelineLibrary> {
    std::mutex mutex;std::condition_variable entered;
    std::map<std::wstring,unsigned> names;
    unsigned active{},peak{},arrivals{};bool overlap{},same_name{},expired{};
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID,UINT*,void*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID,UINT,const void*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID,const IUnknown*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID,void**) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE StorePipeline(LPCWSTR,ID3D12PipelineState*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE LoadGraphicsPipeline(LPCWSTR name,const D3D12_GRAPHICS_PIPELINE_STATE_DESC*,REFIID,void** out) override {
        std::unique_lock lock(mutex);same_name|=++names[name]>1;peak=std::max(peak,++active);++arrivals;entered.notify_all();
        if(overlap)expired|=!entered.wait_for(lock,2s,[&]{return arrivals>=2;});
        lock.unlock();Sleep(10);lock.lock();--names[name];--active;*out=nullptr;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE LoadComputePipeline(LPCWSTR,const D3D12_COMPUTE_PIPELINE_STATE_DESC*,REFIID,void**) override {return E_NOTIMPL;}
    SIZE_T STDMETHODCALLTYPE GetSerializedSize() override {return 0;}
    HRESULT STDMETHODCALLTYPE Serialize(void*,SIZE_T) override {return S_OK;}
};

void loads(const char* mode,bool same) {
    CHECK(_putenv_s("CORE_LIVE_BOOT1",mode)==0);
    auto fake=Microsoft::WRL::Make<FakeLibrary>();fake->overlap=!same && std::string_view(mode)=="parallel_load";
    ComPtr<ID3D12PipelineLibrary> native;CHECK(SUCCEEDED(fake.As(&native)));PsoLibrary library(native);
    const auto load=[&](const char* name){library.create(nullptr,name,{},false,0);};
    auto first=std::async(std::launch::async,load,"one");
    auto second=std::async(std::launch::async,load,same?"one":"two");first.get();second.get();
    CHECK(library.hits==2 && !library.misses && library.load_ns>0 && !fake->same_name && !fake->expired);
    CHECK(fake->peak==(fake->overlap?2u:1u));CHECK(library.parallelism==fake->peak);
}

void cancelled() {
    L4BConfig c;c.workers=c.play_workers=1;PsoJobs jobs(c);jobs.start();jobs.boot_phase(true);
    struct FakeDevice {
        std::atomic<unsigned> calls{};std::promise<void> entered,release;
        void compile(){++calls;entered.set_value();release.get_future().wait();}
    } device,translator;
    auto entered=device.entered.get_future(),translating=translator.entered.get_future();
    auto running=jobs.submit("pso-running",true,[&]{device.compile();});
    auto shader=jobs.submit("shader-running",false,[&]{translator.compile();return jobs.submit("pso-late",true,[&]{++device.calls;});});
    CHECK(entered.wait_for(2s)==std::future_status::ready && translating.wait_for(2s)==std::future_status::ready);
    auto pending=jobs.submit("pso-pending",true,[&]{++device.calls;});
    auto pending_shader=jobs.submit("shader-pending",false,[&]{++translator.calls;});
    jobs.cancel_pending();CHECK(jobs.cancel_requested() && !jobs.idle());
    const auto broken=[](auto& future){bool failed=false;try{future.get();}catch(const std::future_error&){failed=true;}CHECK(failed);};
    broken(pending);broken(pending_shader);
    auto rejected=jobs.submit("pso-rejected",true,[&]{++device.calls;});broken(rejected);
    device.release.set_value();translator.release.set_value();running.get();auto late=shader.get();broken(late);
    const auto deadline=std::chrono::steady_clock::now()+2s;
    while(!jobs.idle()){CHECK(std::chrono::steady_clock::now()<deadline);WaitForSingleObject(jobs.event(),10);}
    jobs.stop();CHECK(device.calls==1 && translator.calls==1 && jobs.finished()==1);
    // Cancelling before worker startup must also discard everything.
    PsoJobs unopened(c);auto queued=unopened.submit("pso-never-started",true,[]{return 1;});unopened.cancel_pending();broken(queued);CHECK(unopened.idle());
}

void stale_fence_signal() {
    struct FakeFence {
        uint64_t completed=1;unsigned arms{};HRESULT result=S_OK;
        uint64_t GetCompletedValue() const {return completed;}
        HRESULT SetEventOnCompletion(uint64_t value,HANDLE) {CHECK(value==2);++arms;return result;}
    } fence;
    const auto event=CreateEventW(nullptr,FALSE,TRUE,nullptr);CHECK(event);
    unsigned wakes=0;
    const auto wait=[&](HANDLE handle) {
        CHECK(handle==event);
        // The first wake consumes a stale frame-1 signal; frame 2 completes on the second wait.
        if(wakes){fence.completed=2;CHECK(SetEvent(event));}
        CHECK(WaitForSingleObject(event,0)==WAIT_OBJECT_0);++wakes;
    };
    wait_for_fence(&fence,2,event,wait);
    CHECK(fence.completed==2 && fence.arms==1 && wakes==2);
    wait_for_fence(&fence,2,event,wait);CHECK(fence.arms==1 && wakes==2);
    fence.completed=1;fence.result=E_FAIL;bool failed=false;
    try {wait_for_fence(&fence,2,event,wait);}catch(const std::runtime_error&){failed=true;}
    CHECK(failed && fence.arms==2 && wakes==2);CHECK(CloseHandle(event));
}

void manifest() {
    const auto directory=std::filesystem::temp_directory_path()/("boot1-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    CHECK(std::filesystem::create_directory(directory));const auto path=directory/"local.manifest";
    PsoManifest m;m.generation=7;m.copies.insert({87,0});auto bytes=encode_manifest(m);
    CHECK(write_pso_file_if_changed(path,bytes));
    const auto stamp=std::filesystem::file_time_type::clock::now()-std::chrono::hours(1);std::filesystem::last_write_time(path,stamp);
    CHECK(!write_pso_file_if_changed(path,bytes) && std::filesystem::last_write_time(path)==stamp);
    CHECK(!std::filesystem::exists(directory/"local.manifest.tmp"));
    ++m.generation;CHECK(write_pso_file_if_changed(path,encode_manifest(m)));CHECK(read_manifest(path).generation==8);
    std::filesystem::remove_all(directory);
}

int main() try {
    CHECK(boot1_flags("all")==7 && !boot1_flags("none") && !boot1_flags("off"));
    CHECK(boot1_flags("screen,lazy,screen")==5 && boot1_flags("parallel_load")==2);
    for(auto value:{"","all,screen","screen,",",lazy","near"}) {
        bool failed=false;try{boot1_flags(value);}catch(const std::exception&){failed=true;}CHECK(failed);
    }
    for(auto mode:{"parallel_load","none","off"})for(bool same:{false,true})loads(mode,same);
    cancelled();stale_fence_signal();manifest();
    for(auto size:{std::pair{1,1},std::pair{1280,720},std::pair{5120,1440}})for(bool cancelling:{false,true})for(size_t total:{0u,271u}) {
        size_t calls=0;
        draw_preparation(size.first,size.second,300,total,cancelling,[&](const std::array<float,4>&,std::span<const D3D12_RECT> rects) {
            ++calls;CHECK(rects.size()<=16);
            for(auto r:rects)CHECK(r.left>=0 && r.top>=0 && r.right<=size.first && r.bottom<=size.second && r.left<r.right && r.top<r.bottom);
        });CHECK(calls>0);
    }
    std::cout<<"BOOT1 loads, cancellation, fence waits, manifest and screen geometry passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
