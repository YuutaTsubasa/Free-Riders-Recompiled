// SPDX-License-Identifier: GPL-3.0-or-later
#include "device.h"
#include "../diagnostics.h"
#include "../settings.h"
#include "dpi.h"
#include "raw_draw.h"
#include "tap.h"
#include "state.h"
#include "l4.h"
#include "l4b.h"
#include "boot1.h"
#include "preparation_screen.h"
#include "fence_wait.h"
#include "title_stats.h"
#include "input_script.h"
#include "interp.h"
#include "photo_mode.h"
#include "photo_camera_file.h"
#include "printscreen_hook.h"
#include "smooth_load.h"
#include "surface.h"
#include "gfx_options.h"
#include <map>
#include "aspect.h"
#include "menu_pointer.h"
#include "ui_layout.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <imm.h>
#include <shellapi.h>
#include <filesystem>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <atomic>
#include <utility>

namespace core::live {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
static void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("live D3D12 HRESULT " + std::to_string(uint32_t(hr)));
}
static ComPtr<ID3D12Device> create_device(IDXGIFactory4* factory, bool warp) {
    // Agility selection belongs here when L1 enables the approved runtime.
    ComPtr<IDXGIAdapter> adapter;
    if (warp) check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
    ComPtr<ID3D12Device> device;
    check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    return device;
}
struct Device::Impl {
    const std::thread::id owner = std::this_thread::get_id();
    Options options;
    PhaseClock phases{bool(l4_config().flags&l4_phases)};
    uint64_t slow_frames{};
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Device> device;
    AdapterIdentity adapter;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event{}, latency{};
    HWND window{};
    bool closing{}, tearing{}, initialized{}, occluded{};
    const uint32_t boot1=boot1_config();
    ComPtr<ID3D12CommandAllocator> preparation_allocator;
    ComPtr<ID3D12GraphicsCommandList> preparation_list;
    uint64_t preparation_fence{};
    ComPtr<ID3D12Fence> loading_fence;
    uint64_t loading_serial{};
    bool pso_loading=false;
    Clock::time_point preparation_present{};
    // Title statistics: fed and applied by this (window-owning) render thread only; WM_TIMER is delivered by messages().
    static constexpr UINT_PTR title_timer=0x5affe;
    TitleStats title_stats;Clock::time_point title_last{},title_prev_frame{};bool title_started=false;
    static constexpr UINT notice_message=WM_APP+37;
    static constexpr UINT_PTR notice_timer=0x5afff;
    TitleNotice title_notice;
    std::mutex notice_mutex;std::deque<std::wstring> notices;
    void normal_title(std::wstring text) {
        title_notice.normal=std::move(text);
        if(window && !title_notice.active(photo::seconds()))SetWindowTextW(window,title_notice.normal.c_str());
    }
    void saved_notice(std::wstring text) {
        {std::lock_guard lock(notice_mutex);notices.push_back(std::move(text));}
        if(window)PostMessageW(window,notice_message,0,0);
    }
    void notice_tick() {
        std::deque<std::wstring> pending;
        {std::lock_guard lock(notice_mutex);pending.swap(notices);}
        if(!pending.empty()) {
            if(title_notice.normal.empty()) {
                title_notice.normal.resize(size_t(GetWindowTextLengthW(window))+1);
                title_notice.normal.resize(size_t(GetWindowTextW(window,title_notice.normal.data(),int(title_notice.normal.size()))));
            }
            title_notice.show(std::move(pending.back()),photo::seconds());
            SetTimer(window,notice_timer,1000,nullptr);
        }
        if(window)SetWindowTextW(window,title_notice.text(photo::seconds()).c_str());
        if(!title_notice.active(photo::seconds()))KillTimer(window,notice_timer);
    }
    std::wstring title_base;uint32_t title_w{},title_h{};
    void title_frame() {
        if(!options.title_stats || !window)return;
        const auto now=Clock::now();
        if(!title_started){title_started=true;title_last=now;title_prev_frame=now;
            if(title_notice.normal.empty()){title_notice.normal.resize(size_t(GetWindowTextLengthW(window))+1);title_notice.normal.resize(size_t(GetWindowTextW(window,title_notice.normal.data(),int(title_notice.normal.size()))));}
            title_base=title_notice.normal;
            SetTimer(window,title_timer,500,nullptr);return;}
        title_stats.frame(std::chrono::duration<double,std::milli>(now-title_prev_frame).count());title_prev_frame=now;
    }
    void title_tick() {
        const auto now=Clock::now();const auto snapshot=title_stats.take(std::chrono::duration<double>(now-title_last).count());title_last=now;
        if(fullscreen || closing || !window)return; // borderless title is invisible; stats still reset each window
        normal_title(format_title_stats(title_base,snapshot,title_w,title_h,raw?raw->pso_pending():0));
    }
    bool fullscreen{}; RECT windowed_rect{}; // Alt+Enter borderless toggle
    uint32_t width{}, height{}, pending_width{}, pending_height{}, guest_width = 1280, guest_height = 720;
    uint32_t shown_width{}, shown_height{};
    uint64_t next_fence{}, frequency{};
    size_t slot{};
    ComPtr<IDXGISwapChain3> swapchain;
    struct Texture {
        ComPtr<ID3D12Resource> resource;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    } color, depth, output[4];
    Texture loading_image;
    ComPtr<ID3D12DescriptorHeap> loading_srv;
    ComPtr<ID3D12DescriptorHeap> rtvs, dsv, srv;
    UINT rtv_stride{};
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> blit;
    struct Readback {
        ComPtr<ID3D12Resource> resource;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        uint32_t width{}, height{};
        uint64_t size{};
    };
    // Screenshot state stays separate from frame dumps and from the pacing driver.
    struct Screenshot {
        Readback data;
        std::filesystem::path directory;
        screenshot::Format format;
        ComPtr<ID3D12Fence> fence;
        uint64_t value{};
        SYSTEMTIME time{};
        HANDLE event{};
        std::atomic<bool> busy{false},stop{false};
        std::mutex mutex;std::condition_variable cv;bool ready=false;
        std::thread worker;
        std::function<void(std::wstring)> notify;
        Screenshot(std::filesystem::path path,screenshot::Format kind,std::function<void(std::wstring)> notify):directory(std::move(path)),format(kind),notify(std::move(notify)) {
            if(directory.is_relative())directory=core::executable_directory()/directory;
            event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(!event)throw std::runtime_error("cannot create screenshot fence event");
            try {worker=std::thread([this]{run();});}catch(...){CloseHandle(event);throw;}
        }
        ~Screenshot() {{std::lock_guard lock(mutex);stop=true;}cv.notify_all();if(worker.joinable())worker.join();CloseHandle(event);}
        void wait() {std::unique_lock lock(mutex);cv.wait(lock,[&]{return !busy.load();});}
        void write_wic(const std::filesystem::path& path,std::span<const uint8_t> rows) {
            check(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
            struct ComScope {~ComScope(){CoUninitialize();}} scope;
            ComPtr<IWICImagingFactory> factory;check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
            ComPtr<IWICStream> stream;check(factory->CreateStream(&stream));check(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE));
            ComPtr<IWICBitmapEncoder> encoder;
            check(factory->CreateEncoder(format==screenshot::Format::jpg?GUID_ContainerFormatJpeg:GUID_ContainerFormatPng,nullptr,&encoder));
            check(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
            ComPtr<IWICBitmapFrameEncode> frame;ComPtr<IPropertyBag2> properties;check(encoder->CreateNewFrame(&frame,&properties));
            if(format==screenshot::Format::jpg) {
                PROPBAG2 property{};property.pstrName=const_cast<wchar_t*>(L"ImageQuality");
                VARIANT quality{};quality.vt=VT_R4;quality.fltVal=0.95f;check(properties->Write(1,&property,&quality));
            }
            check(frame->Initialize(properties.Get()));check(frame->SetSize(data.width,data.height));
            WICPixelFormatGUID pixel=GUID_WICPixelFormat24bppBGR;check(frame->SetPixelFormat(&pixel));
            if(pixel!=GUID_WICPixelFormat24bppBGR)throw std::runtime_error("screenshot encoder rejected BGR");
            std::vector<uint8_t> row(size_t(data.width)*3);
            for(uint32_t y=0;y<data.height;++y) {
                const auto* src=rows.data()+size_t(y)*data.footprint.Footprint.RowPitch;
                for(uint32_t x=0;x<data.width;++x)std::memcpy(row.data()+size_t(x)*3,src+size_t(x)*4,3);
                check(frame->WritePixels(1,UINT(row.size()),UINT(row.size()),row.data()));
            }
            check(frame->Commit());check(encoder->Commit());
        }
        void save() {
            std::filesystem::path temporary;bool temporary_owned=false;
            try {
                // UINT64_MAX is device removal, not a completed screenshot.
                auto completed=fence->GetCompletedValue();
                if(completed!=UINT64_MAX && completed<value)check(fence->SetEventOnCompletion(value,event));
                while(completed!=UINT64_MAX && completed<value) {
                    if(stop)throw std::runtime_error("closing before screenshot submission completed");
                    const auto result=WaitForSingleObject(event,250);
                    if(result!=WAIT_OBJECT_0 && result!=WAIT_TIMEOUT)throw std::runtime_error("screenshot fence wait failed");
                    completed=fence->GetCompletedValue();
                }
                if(completed==UINT64_MAX)throw std::runtime_error("screenshot device removed");
                std::filesystem::create_directories(directory);
                std::tm local{};local.tm_year=time.wYear-1900;local.tm_mon=time.wMonth-1;local.tm_mday=time.wDay;
                local.tm_hour=time.wHour;local.tm_min=time.wMinute;local.tm_sec=time.wSecond;
                const auto stem=screenshot::file_stem(local,time.wMilliseconds);
                const auto exists=[](const auto& p){return std::filesystem::exists(std::filesystem::symlink_status(p));};
                auto path=screenshot::available_name(directory,stem,format,exists);
                // CREATE_NEW reserves the temporary file; MoveFileW never replaces an existing final file.
                for(uint64_t i=0;;++i) {
                    temporary=path;temporary+=L".tmp."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(i);
                    const auto file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
                    if(file!=INVALID_HANDLE_VALUE){temporary_owned=true;CloseHandle(file);break;}
                    const auto error=GetLastError();temporary.clear();
                    if(error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS)throw std::runtime_error("cannot create screenshot temporary file: "+std::to_string(error));
                }
                {
                    void* bytes=nullptr;D3D12_RANGE range{0,SIZE_T(data.size)};check(data.resource->Map(0,&range,&bytes));
                    struct Unmap {ID3D12Resource* resource;~Unmap(){D3D12_RANGE empty{};resource->Unmap(0,&empty);}} unmap{data.resource.Get()};
                    const auto rows=std::span(static_cast<const uint8_t*>(bytes)+data.footprint.Offset,size_t(data.size-data.footprint.Offset));
                    if(format==screenshot::Format::bmp) {
                        const auto bmp=screenshot::bmp(rows,data.width,data.height,data.footprint.Footprint.RowPitch);
                        const auto file=_wfopen(temporary.c_str(),L"wb");if(!file)throw std::runtime_error("cannot open screenshot BMP");
                        const bool written=std::fwrite(bmp.data(),1,bmp.size(),file)==bmp.size();const auto closed=std::fclose(file);
                        if(!written || closed)throw std::runtime_error("cannot write screenshot BMP");
                    } else write_wic(temporary,rows);
                }
                while(!MoveFileW(temporary.c_str(),path.c_str())) {
                    const auto error=GetLastError();
                    if(error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS)throw std::runtime_error("cannot rename screenshot: "+std::to_string(error));
                    path=screenshot::available_name(directory,stem,format,exists);
                }
                temporary_owned=false;notify(path.wstring());const auto name=path.u8string();
                core::diagnostic_log("LIVE screenshot saved %s\n",reinterpret_cast<const char*>(name.c_str()));
            } catch(const std::exception& e) {
                if(temporary_owned)DeleteFileW(temporary.c_str());
                notify(L"Screenshot failed: "+std::wstring(e.what(),e.what()+std::strlen(e.what())));
                core::diagnostic_log("LIVE screenshot failed: %s\n",e.what());
            } catch(...) {
                if(temporary_owned)DeleteFileW(temporary.c_str());
                notify(L"Screenshot failed: unknown error");
                core::diagnostic_log("LIVE screenshot failed: unknown error\n");
            }
        }
        void run() {
            SetThreadDescription(GetCurrentThread(),L"Core screenshot");
            if(!SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL))
                core::diagnostic_log("LIVE screenshot failed to set worker priority: %lu\n",GetLastError());
            for(;;) {
                {std::unique_lock lock(mutex);cv.wait(lock,[&]{return stop || ready;});if(!ready)return;ready=false;}
                save();
                {std::lock_guard lock(mutex);busy=false;}cv.notify_all();
            }
        }
    };
    std::unique_ptr<Screenshot> shot;
    bool shot_hotkey=false;
    screenshot::PrintScreenHook shot_hook;
    void screenshot_focus(HWND hwnd,bool focused) {
        if(!screenshot::hook_wanted(focused,options.screenshot_key,closing)) {
            shot_hook.stop();
            if(shot_hotkey){UnregisterHotKey(hwnd,1);shot_hotkey=false;}
            return;
        }
        if(shot_hook.installed())return;
        if(!shot_hotkey)shot_hotkey=RegisterHotKey(hwnd,1,MOD_NOREPEAT,VK_SNAPSHOT)!=0;
        const auto error=shot_hook.start(hwnd);
        core::diagnostic_log("LIVE screenshot path=%s registered=%u hook_error=%lu\n",
            shot_hook.installed()?"low_level_keyup":shot_hotkey?"RegisterHotKey":"WM_KEYUP",unsigned(shot_hotkey),error);
    }
    // Photo controls are drawn after screenshot capture.
    enum:uint8_t {step_shot=1};
    uint8_t output_steps=0;
    void screenshot_request() {
        if(closing || (photo::mode.active.load() && photo::mode.menu_open.load()))return;
        if(!shot || !shot->data.resource){saved_notice(L"Screenshot failed: readback unavailable");core::diagnostic_log("LIVE screenshot failed: readback unavailable\n");return;}
        if((output_steps&step_shot) || shot->busy){core::diagnostic_log("LIVE screenshot dropped: capture in progress\n");return;}
        GetLocalTime(&shot->time);output_steps|=step_shot;
    }
    void screenshot_resize() {
        if(!swapchain)return;
        try {
            if(!shot)shot=std::make_unique<Screenshot>(options.screenshot_directory,options.screenshot_format,[this](std::wstring text){saved_notice(std::move(text));});
            shot->wait();shot->data={};
            auto desc=output[0].resource->GetDesc();Readback data;data.width=uint32_t(desc.Width);data.height=desc.Height;
            device->GetCopyableFootprints(&desc,0,1,0,&data.footprint,nullptr,nullptr,&data.size);
            if(desc.Format!=DXGI_FORMAT_B8G8R8A8_UNORM || data.footprint.Footprint.RowPitch<uint64_t(data.width)*4 ||
               data.size<data.footprint.Offset+uint64_t(data.height-1)*data.footprint.Footprint.RowPitch+uint64_t(data.width)*4)
                throw std::runtime_error("invalid screenshot readback footprint");
            data.resource=buffer(data.size);shot->data=std::move(data);
        } catch(const std::exception& e) {output_steps&=~step_shot;core::diagnostic_log("LIVE screenshot failed to create readback: %s\n",e.what());}
    }
    void screenshot_copy(ID3D12GraphicsCommandList* list,Texture& target,ID3D12Fence* submitted_fence,uint64_t value) {
        if(!output_steps)return;
        if(output_steps&step_shot) {
            // These lists submit next on the owner thread; a key arriving after submission stays for the next list.
            const auto from=target.state;
            if(from!=D3D12_RESOURCE_STATE_COPY_SOURCE) {
                D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition={target.resource.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,D3D12_RESOURCE_STATE_COPY_SOURCE};
                list->ResourceBarrier(1,&barrier);target.state=D3D12_RESOURCE_STATE_COPY_SOURCE;
                if(interp_n)states.note(target.resource.Get(),from,target.state);
            }
            D3D12_TEXTURE_COPY_LOCATION dst{},src{};dst.pResource=shot->data.resource.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint=shot->data.footprint;src.pResource=target.resource.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);output_steps&=~step_shot;
            {std::lock_guard lock(shot->mutex);shot->fence=submitted_fence;shot->value=value;shot->busy=true;shot->ready=true;}
            shot->cv.notify_one();
        }
    }
    // A request only moves `wanted`; begin() applies it while no list is open, so a frame is all one setting.
    struct Gfx {
        GfxValues wanted,values;
        uint32_t waiting=0,incomplete=0; // Options whose new value no complete frame has shown yet; frames that left draws out meanwhile.
        uint64_t frame=0,switched=0;Clock::time_point start;
    };
    std::unique_ptr<Gfx> gfx;
    bool gfx_work=false; // The one test on the frame path, in begin().
    void gfx_create() {
        if(gfx)return;
        if(!options.tap.empty()){core::diagnostic_log("LIVE gfx switches ignored reason=tap\n");return;}
        gfx=std::make_unique<Gfx>();gfx->values=gfx->wanted={options.anisotropy,options.shadow_scale,options.msaa_used,options.transparency_aa,options.resolution_scale};
    }
    void gfx_press(GfxOption option) {
        gfx_create();
        if(!gfx)return;
        gfx->wanted=gfx_next(gfx->wanted,option,options.msaa_supported);gfx_work=true;
        if(option==GfxOption::transparency_aa && !gfx->wanted.msaa)core::diagnostic_log("LIVE gfx transparency_aa no_effect reason=msaa_off value=%u\n",unsigned(gfx->wanted.transparency_aa));
    }
    void gfx_switch(const GfxValues& next) {
        auto& g=*gfx;
        for(const auto option:gfx_all)if(gfx_value(next,option)!=gfx_value(g.values,option)) {
            core::diagnostic_log("LIVE gfx option=%s value=%s frame=%llu\n",gfx_name(option),gfx_value(next,option).c_str(),g.frame);
            g.waiting|=1u<<unsigned(option);
        }
        const bool rescaled=next.resolution!=g.values.resolution;
        if(raw && (next.msaa!=g.values.msaa || next.shadow_scale!=g.values.shadow_scale || rescaled)) {
            // Targets go away: the GPU must be done with them and the last frame's list must not run again. Its blends are lost, one frame's worth.
            flush_deferred(true);
            if(recorded.key)for(auto& guard:guards)if(guard.key==recorded.key && !guard.done)guard.done=std::max(recorded.last_use,uint64_t(1));
            recorded={};states.prune(frame_segment);
            wait_fence(next_fence);collect();
        }
        options.anisotropy=next.anisotropy;options.shadow_scale=next.shadow_scale;options.msaa=options.msaa_used=next.msaa;options.transparency_aa=next.transparency_aa;
        if(rescaled)rescale(next.resolution);
        if(raw)raw->gfx_switch(next);
        g.values=next;g.switched=g.frame;g.incomplete=0;g.start=Clock::now();
        if(next.transparency_aa && !next.msaa)core::diagnostic_log("LIVE transparency_aa ignored reason=no_msaa\n");
    }
    // Render Size (percent of the output height, 0 = Original): new native colour and depth at the new scale. The
    // frame keeps the size chosen at boot for its logical width; only the pixels behind it change. Kept after Photo Mode.
    void rescale(uint32_t percent) {
        const uint32_t logical=options.guest_width;
        const auto sx=output_scale(height,percent,720).fitted(logical),sy=output_scale(height,percent,720).fitted(720);
        options.resolution_scale=percent;options.percent_scale=true;
        if(sx==options.scale_x && sy==options.scale_y)return;
        options.scale_x=sx;options.scale_y=sy;
        held.resource.Reset(); // Made again at the colour's size before its next use.
        if(complete.resource)complete=texture(sx.extent(logical),sy.extent(720)); // A held frame may still show it (blank until the next complete frame).
        color=texture(sx.extent(logical),sy.extent(720));title_w=sx.extent(logical);title_h=sy.extent(720);
        depth=texture(sx.extent(logical),sy.extent(720),true);
        device->CreateRenderTargetView(color.resource.Get(),nullptr,rtv(0));
        D3D12_DEPTH_STENCIL_VIEW_DESC depth_view{};depth_view.Format=DXGI_FORMAT_D32_FLOAT_S8X24_UINT;depth_view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.resource.Get(),&depth_view,dsv->GetCPUDescriptorHandleForHeapStart());
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        device->CreateShaderResourceView(color.resource.Get(),&view,srv->GetCPUDescriptorHandleForHeapStart());
        if(raw)raw->rescale(NativeTarget{color.resource.Get(),&color.state,rtv(0)},NativeTarget{depth.resource.Get(),&depth.state,dsv->GetCPUDescriptorHandleForHeapStart()},sx,sy);
    }
    void gfx_boundary() {
        gfx_work=false;auto& g=*gfx;
        const auto& last=batches[(slot+1)%2].timing;
        if(last.frame)g.frame=last.frame;
        // A frame recorded wholly after the switch that left nothing out: what it drew is the new setting.
        if(g.waiting && last.frame>g.switched) {
            if(last.draws_skipped_not_ready+last.compilation.blits_skipped_not_ready)++g.incomplete;
            else if(last.draws_submitted) {
                for(const auto option:gfx_all)if(g.waiting&(1u<<unsigned(option)))
                    core::diagnostic_log("LIVE gfx applied option=%s value=%s frame=%llu incomplete_frames=%u ms=%.1f\n",gfx_name(option),gfx_value(g.values,option).c_str(),g.frame,g.incomplete,elapsed(g.start));
                g.waiting=0;
            }
        }
        if(const auto next=g.wanted;next!=g.values)gfx_switch(next);
        gfx_work=g.wanted!=g.values || g.waiting;
        photo::mode.graphics(g.values,g.wanted,g.waiting!=0);
    }
    struct Batch {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12QueryHeap> queries;
        ComPtr<ID3D12Resource> timestamps;
        uint64_t fence{};
        Timing timing;
        Readback dump,native_dump;
        uint64_t dump_id{}; // S5B-P1: dumps of batches submitted without a frame id (0 = use timing.frame)
        Clock::time_point submitted{};
    } batches[2];
    Batch* current{};
    std::unique_ptr<RawDraw> raw;
    std::unique_ptr<OverlayRenderer> host_overlay;
    std::unique_ptr<StreamTap> tap;
    std::deque<Batch*> pending;
    std::vector<Timing> ready;
    std::vector<std::pair<uint64_t, Image>> dumps,native_dumps;
    // S5B-P2 interpolation state (all unused when interp_n == 0). Blended images re-execute the previous frame's
    // recorded render list after patching its constant buffers in place (no re-record, no RawDraw work).
    uint32_t interp_n=0;
    std::unique_ptr<photo::Probe> photo;
    std::unique_ptr<photo::CameraFile> photo_camera_file;
    bool photo_boundary=true;
    bool interp_enabled=true,interp_fallback=true,raw_hooked=false;
    uint32_t interp_mask=0; // CORE_LIVE_INTERP_MASK: interp::Mask bits (64 = V1 bone rule); take-next is always off in P2
    std::unique_ptr<interp::Tracker> tracker;
    Texture held;
    StateLog states;
    uint64_t frame_segment=0,frame_key=0;bool frame_dirty=false;
    // The previous real frame's render list, kept alive (with its slot's upload memory) for re-execution.
    struct Recorded {bool ok=false,racing=false,paused=false;uint64_t frame=0,segment=0,last_use=0,key=0;struct Batch* batch=nullptr;std::vector<interp::ConstTarget> constants;} recorded;
    // Upload/descriptor memory of a frame's list must outlive its last re-execution: RawDraw only retires what was
    // released while recording frame F once F's guard is done (key = F's predicted fence).
    struct Guard {uint64_t key,done;};
    std::deque<Guard> guards;
    struct Aux {ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> list;ComPtr<ID3D12QueryHeap> queries;ComPtr<ID3D12Resource> timestamps;uint64_t fence=0;bool cost_pending=false,cost_racing=false;};
    std::vector<std::unique_ptr<Aux>> aux;
    ID3D12GraphicsCommandList* rec=nullptr; // list override for transition/copy/blit while recording aux lists
    struct AuxDump {uint64_t fence,id;bool native;Readback data;};
    std::vector<AuxDump> aux_dumps;
    struct InterpLog {uint64_t frames{},fallbacks{};double ms{};};
    std::map<uint64_t,InterpLog> interp_log;
    std::vector<PresentRecord> presents;
    bool present_log=false;
    PacingMetrics pacing_metrics;
    std::deque<PacingFrame> pacing_log;
    uint64_t pacing_step=0;
    const double pacing_frequency=[]{LARGE_INTEGER f;QueryPerformanceFrequency(&f);return double(f.QuadPart);}();
    // seconds: when the image reaches the display, when that is not simply now (time pacing issues Presents ahead).
    void note_present(uint64_t frame,double t,double seconds=-1) {
        if(frame)pacing_step=frame;
        if(!pacing_step)return;
        LARGE_INTEGER at;QueryPerformanceCounter(&at);
        const auto values=pacing_metrics.present(seconds>=0?seconds:double(at.QuadPart)/pacing_frequency,pacing_step,t);
        if(pacing_log.empty() || pacing_log.back().frame!=pacing_step)pacing_log.push_back({pacing_step,{}});
        pacing_log.back().values.include(values);
    }
    // B10 SMOOTH-LOAD: outside races a frame with draws left out never reaches the screen. `complete` keeps the native
    // image of the last complete frame; a held frame overwrites `color` with it, so the blit, the overlay, the frame
    // repeats and the interpolation fallback all show it unchanged. show_boot: nothing to repeat yet, boot image instead.
    bool hold_enabled=false,show_boot=false,first_image_logged=false,first_paint_logged=false;
    double hold_limit_ms=0,hold_run_start=0;
    PresentHold hold;
    Texture complete;
    // The boot wait shows black and, when work stays outstanding, the top-right panel. CORE_LIVE_BOOT_SCREEN=text: the
    // old centred "PREPARING PIPELINES" screen and window-title counter.
    const bool boot_text_screen=[]{const auto* v=std::getenv("CORE_LIVE_BOOT_SCREEN");return v && std::string_view(v)=="text";}();
    uint32_t complete_shown_width{},complete_shown_height{};
    uint64_t hold_run_frames=0,hold_run_first=0,hold_run_logs=0;
    size_t preparation_total{};
    bool hold_active() const {return racing_reported && (!racing_now || pso_loading);} // the cone scene is outside the race proper
    static double process_ms() {
        FILETIME created{},exited{},kernel{},user{},now{};
        if(!GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user))return 0;
        GetSystemTimeAsFileTime(&now);
        const auto ticks=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
        return double(ticks(now)-ticks(created))/10000.0;
    }
    // Before raw->timing() starts the next frame.
    HoldDecision hold_decide(uint64_t frame) {
        if(!hold_enabled)return {};
        const auto draws=raw?raw->frame_draws():FrameDraws{};
        const auto decision=hold.decide(hold_active(),draws.skipped,draws.submitted,now_ms(),hold_limit_ms);
        if(decision.expired)core::diagnostic_log("LIVE_HOLD limit_reached frame=%llu limit_ms=%.0f skipped=%llu\n",frame,hold_limit_ms,draws.skipped);
        const bool held=decision.show!=HoldShow::frame;
        if(held && !hold_run_frames){hold_run_first=frame;hold_run_start=now_ms();}
        if(held)++hold_run_frames;
        else if(hold_run_frames) {
            if(hold_run_logs++<64)core::diagnostic_log("LIVE_HOLD run first=%llu frames=%llu ms=%.3f\n",hold_run_first,hold_run_frames,now_ms()-hold_run_start);
            hold_run_frames=0;
        }
        return decision;
    }
    // Records on cmd(); returns the frame-log value. May replace `color` and the shown area of the frame.
    uint64_t hold_apply(const HoldDecision& decision,uint32_t frame_width,uint32_t frame_height) {
        if(!hold_enabled)return 0;
        show_boot=decision.show==HoldShow::boot_image;
        if(decision.keep) {
            if(!complete.resource){const auto desc=color.resource->GetDesc();complete=texture(uint32_t(desc.Width),desc.Height);}
            copy_texture(complete,color);complete_shown_width=frame_width;complete_shown_height=frame_height;
        }
        if(decision.show==HoldShow::last_complete) {
            copy_texture(color,complete);shown_width=complete_shown_width;shown_height=complete_shown_height;
        }
        return present_held_value(decision.show);
    }
    void paint_boot_image(ID3D12GraphicsCommandList* list,D3D12_CPU_DESCRIPTOR_HANDLE target) {
        if(!boot_text_screen)return; // already cleared to black; progress is the top-right panel
        draw_preparation(int(width),int(height),preparation_total,preparation_total,false,[&](const std::array<float,4>& rgba,std::span<const D3D12_RECT> rectangles) {
            list->ClearRenderTargetView(target,rgba.data(),UINT(rectangles.size()),rectangles.data());
        },false);
    }
    void note_first_image(uint64_t frame,uint64_t held) {
        if(first_image_logged || !frame || held)return;
        first_image_logged=true;core::diagnostic_log("LIVE first_image frame=%llu since_process_ms=%.3f\n",frame,process_ms());
    }
    // S5B-P3: per-frame race bit (backend: guest word 0x83E52F8C at Present). Never reported (tools) = racing.
    bool racing_now=true,racing_reported=false,race_paused=false,interp_menus=false,interp_early_track=true;
    bool frame_racing() const {return !race_paused && (!racing_reported || racing_now);}
    // A <=61 Hz display needs no full tracking; GPU load never disables tracking for a later pair.
    bool adapt_light=false,race_running=false;
    // PacingDriver schedules every image by display time; interp_n only says interpolation is on. Only a deterministic replay, which has no clock, counts images.
    bool pacing=false,pace_vrr_wanted=false,pace_vrr_refused=false,pace_can_tear=false,pace_token_held=false,pace_moved=false,pace_display_changed=false;
    PacingDriver pace;
    double pace_forced_hz=0,pace_next_poll=0,pace_last_present=-1,pace_logged_hz=-1;
    std::optional<RefreshRange> pace_range;
    HMONITOR pace_monitor{};
    uint32_t pace_token_misses=0;
    double pace_stats_at=0,pace_blend_seconds=0;
    uint64_t pace_blend_samples=0;
    std::vector<double> pace_busy_samples,pace_arrival_late_samples,pace_logic_interval_samples;
    PacingDriver::Counters pace_stats;
    UINT swap_buffers() const {return 3;}
    int pace_logged_vrr=-1;
    uint64_t pace_repatches=0,pace_prepatched=0,pace_shown=0;
    double pace_clock_at=0,pace_flip_at=-1;
    UINT pace_flip_count=0;
    struct PaceSent {UINT count=0;double target=0;};
    std::array<PaceSent,8> pace_sent; // The targets of the last Presents, by their numbers in the frame statistics.
    // Images wait for their refresh here, not in the swapchain: the back buffer only moves on at a Present, and a Present(1)
    // ahead of its refresh leaves the queue stalled behind it when the display takes them slower than planned (measured: a
    // composed window here flips at 60 Hz on a 144 Hz mode, and the next real frame's GPU work then waited for those flips).
    static constexpr uint32_t pace_ring_size=8,pace_ring_ready=5,pace_ring_view=4; // Views after the color target and four back buffers.
    struct PaceImage {Texture texture;uint64_t frame=0;uint32_t kind=0;double render_ms=0;uint8_t reason=0;double t=1,target_ms=0,issue_ms=0;uint32_t trace=~0u;bool queued=false;};
    std::array<PaceImage,pace_ring_size> pace_ring;
    std::array<PaceImage*,pace_ring_size> pace_queue{};
    uint32_t pace_queued=0;
    PaceImage* pace_target=nullptr; // Where blit_present_list draws instead of a back buffer.
    // A recorded list never touches these, and they change while the next frame is being recorded.
    const Texture* pace_quiet[2]={};
    unsigned pace_view(const PaceImage& image) const {return pace_ring_view+unsigned(&image-pace_ring.data());}
    // CORE_LIVE_PACE_TRACE=path: every image and logic step with its times, the fences as they complete and the flips as the
    // swapchain reports them, written to path.*.csv at exit. Two polling threads: for looking at a machine, not for playing on it.
    struct TraceImage {uint64_t frame=0,fence=0;uint32_t k=0,where=0,count=0;double t=0,target=0,issue=0,rb=0,re=0,flush=0,token=0,call=0,ret=0;};
    struct TraceStep {uint64_t frame=0,fence=0,c[7]{};uint32_t plan=0,path=0,reason=0;double arrival=0,clock=0,margin=0,cost=0,busy=0,patch=0,cpu=0,gpu=0,track=0,flush=0,fwait=0,done=0,first_ready=0;};
    struct TraceFlip {double at=0,sync=0;uint32_t count=0,prefresh=0,srefresh=0,hr=0;};
    struct TraceFence {double at=0,vlast=0,vperiod=0;uint64_t completed=0;};
    std::string trace_path;std::thread trace_a,trace_b;std::atomic<bool> trace_stop{false};uint32_t trace_cur=~0u;
    std::vector<TraceImage> trace_images;std::vector<TraceStep> trace_steps;std::vector<TraceFlip> trace_flips;std::vector<TraceFence> trace_fences;
    TraceImage* trace_image(uint32_t i) {return i<trace_images.size()?&trace_images[i]:nullptr;}
    void trace_begin() {
        const char* p=std::getenv("CORE_LIVE_PACE_TRACE");if(!p || !*p)return;
        trace_path=p;trace_images.reserve(400000);trace_steps.reserve(100000);trace_flips.reserve(600000);trace_fences.reserve(2000000);
        trace_a=std::thread([this]{
            HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
            TraceFence last;
            while(!trace_stop.load()) {
                LARGE_INTEGER due;due.QuadPart=-3000;SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE);WaitForSingleObject(timer,5);
                TraceFence s;s.at=now_ms();s.completed=fence->GetCompletedValue();
                if(const auto v=query_vblank()){s.vlast=v->last_seconds*1000;s.vperiod=v->period_seconds*1000;}
                if((s.completed!=last.completed || s.vlast!=last.vlast) && trace_fences.size()<trace_fences.capacity()){trace_fences.push_back(s);last=s;}
            }
            CloseHandle(timer);
        });
        if(swapchain)trace_b=std::thread([this]{
            HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
            TraceFlip last;
            while(!trace_stop.load()) {
                LARGE_INTEGER due;due.QuadPart=-5000;SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE);WaitForSingleObject(timer,5);
                DXGI_FRAME_STATISTICS st{};const HRESULT hr=swapchain->GetFrameStatistics(&st);
                TraceFlip s;s.at=now_ms();s.hr=uint32_t(hr);s.count=st.PresentCount;s.prefresh=st.PresentRefreshCount;s.srefresh=st.SyncRefreshCount;s.sync=double(st.SyncQPCTime.QuadPart)/pacing_frequency*1000;
                if((s.count!=last.count || s.srefresh!=last.srefresh || s.hr!=last.hr) && trace_flips.size()<trace_flips.capacity()){trace_flips.push_back(s);last=s;}
            }
            CloseHandle(timer);
        });
    }
    void trace_end() {
        if(trace_path.empty())return;
        trace_stop=true;if(trace_a.joinable())trace_a.join();if(trace_b.joinable())trace_b.join();
        if(FILE* f=std::fopen((trace_path+".images.csv").c_str(),"w")) {
            std::fprintf(f,"frame,k,where,t,target,issue,rb,re,flush,token,call,ret,count,fence\n");
            for(const auto& i:trace_images)std::fprintf(f,"%llu,%u,%u,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%u,%llu\n",i.frame,i.k,i.where,i.t,i.target,i.issue,i.rb,i.re,i.flush,i.token,i.call,i.ret,i.count,i.fence);
            std::fclose(f);
        }
        if(FILE* f=std::fopen((trace_path+".steps.csv").c_str(),"w")) {
            std::fprintf(f,"frame,path,reason,plan,arrival,clock,margin,cost,busy,cpu,gpu,track,flush,fwait,done,fence,blends,reals,passed,budget,dropped,late,reanchors\n");
            for(const auto& s:trace_steps)std::fprintf(f,"%llu,%u,%u,%u,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",s.frame,s.path,s.reason,s.plan,s.arrival,s.clock,s.margin,s.cost,s.busy,s.cpu,s.gpu,s.track,s.flush,s.fwait,s.done,s.fence,s.c[0],s.c[1],s.c[2],s.c[3],s.c[4],s.c[5],s.c[6]);
            std::fclose(f);
        }
        if(FILE* f=std::fopen((trace_path+".flips.csv").c_str(),"w")) {
            std::fprintf(f,"at,hr,count,prefresh,srefresh,sync\n");
            for(const auto& s:trace_flips)std::fprintf(f,"%.3f,%08x,%u,%u,%u,%.3f\n",s.at,s.hr,s.count,s.prefresh,s.srefresh,s.sync);
            std::fclose(f);
        }
        if(FILE* f=std::fopen((trace_path+".fences.csv").c_str(),"w")) {
            std::fprintf(f,"at,completed,vlast,vperiod\n");
            for(const auto& s:trace_fences)std::fprintf(f,"%.3f,%llu,%.3f,%.4f\n",s.at,s.completed,s.vlast,s.vperiod);
            std::fclose(f);
        }
    }
    TraceStep& trace_step(uint64_t frame,uint32_t path,double arrival) {
        static TraceStep none;if(trace_path.empty() || trace_steps.size()==trace_steps.capacity())return none;
        TraceStep s;s.frame=frame;s.path=path;s.arrival=arrival;s.clock=pace.clock()*1000;s.margin=pace.margin()*1000;s.cost=pace.cost()*1000;s.busy=(pace.gpu_limit()-pace.cpu_limit())*1000;s.cpu=pace.cpu_limit()*1000;s.gpu=pace.gpu_limit()*1000;
        const auto& c=pace.counters();s.c[0]=c.blends;s.c[1]=c.reals;s.c[2]=c.skip_passed;s.c[3]=c.skip_budget;s.c[4]=c.real_dropped;s.c[5]=c.late;s.c[6]=c.reanchors;
        trace_steps.push_back(s);return trace_steps.back();
    }
    void pace_log_display() {
        const double hz=pace.refresh_hz();const int vrr=pace.is_vrr();
        if(std::abs(hz-pace_logged_hz)<=0.01*hz && vrr==pace_logged_vrr)return; // An estimate wanders; a monitor does not.
        pace_logged_hz=hz;pace_logged_vrr=vrr;
        core::diagnostic_log("LIVE pacing display hz=%.3f source=%s vrr=%d\n",hz,PacingDriver::source_name(pace.source()),vrr);
    }
    void pace_log_slots(double now,bool racing,double busy) {
        const auto& c=pace.counters();
        if(!racing || !pace_stats_at) {
            pace_stats_at=racing?now:0;pace_stats=c;pace_blend_seconds=0;pace_blend_samples=0;
            pace_busy_samples.clear();pace_arrival_late_samples.clear();pace_logic_interval_samples.clear();return;
        }
        if(std::isfinite(busy) && busy>=0)pace_busy_samples.push_back(busy);
        if(pace.arrival_late_sample()>=0)pace_arrival_late_samples.push_back(pace.arrival_late_sample());
        if(pace.logic_interval()>0)pace_logic_interval_samples.push_back(pace.logic_interval());
        if(now-pace_stats_at<5)return;
        const auto slots=c.slots-pace_stats.slots,issued=c.blends+c.reals-pace_stats.blends-pace_stats.reals;
        const auto busy_p=RecentCosts::percentiles(pace_busy_samples.begin(),pace_busy_samples.end());
        const auto late_p=RecentCosts::percentiles(pace_arrival_late_samples.begin(),pace_arrival_late_samples.end());
        const auto interval_p=RecentCosts::percentiles(pace_logic_interval_samples.begin(),pace_logic_interval_samples.end());
        core::diagnostic_log("LIVE pacing slots hz=%.3f slots=%llu issued=%llu skipped=%llu avg_blend_ms=%.3f blend_p50_ms=%.3f blend_p90_ms=%.3f real_p50_ms=%.3f real_p90_ms=%.3f skip_budget=%llu skip_passed=%llu margin_ms=%.2f busy_p50_ms=%.3f busy_p90_ms=%.3f busy_mean_ms=%.3f arrival_late_p50_ms=%.3f arrival_late_p90_ms=%.3f logic_interval_p50_ms=%.3f logic_interval_p90_ms=%.3f skip_budget_cpu=%llu skip_budget_gpu=%llu skip_budget_capacity=%llu margin_real_p90_ms=%.3f margin_blend_p90_ms=%.3f margin_late_p90_ms=%.3f margin_target_ms=%.3f\n",
            pace.refresh_hz(),slots,issued,slots-issued,pace_blend_samples?pace_blend_seconds*1000/double(pace_blend_samples):0,
            pace.blend_p50()*1000,pace.blend_p90()*1000,pace.real_p50()*1000,pace.real_p90()*1000,
            c.skip_budget-pace_stats.skip_budget,c.skip_passed-pace_stats.skip_passed,pace.margin()*1000,
            busy_p[0]*1000,busy_p[1]*1000,pace.busy_mean()*1000,late_p[0]*1000,late_p[1]*1000,interval_p[0]*1000,interval_p[1]*1000,
            c.skip_budget_cpu-pace_stats.skip_budget_cpu,c.skip_budget_gpu-pace_stats.skip_budget_gpu,c.skip_budget_capacity-pace_stats.skip_budget_capacity,
            pace.real_p90()*1000,pace.cost()*1000,pace.late_p90()*1000,pace.margin_target()*1000);
        pace_stats_at=now;pace_stats=c;pace_blend_seconds=0;pace_blend_samples=0;
        pace_busy_samples.clear();pace_arrival_late_samples.clear();pace_logic_interval_samples.clear();
    }
    void pace_query_display() {
        DisplayInfo info;
        if(window){info=query_display(window);pace_monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);}
        bool vrr=false;
        if(pace_vrr_wanted) {
            std::optional<RefreshRange> range=pace_range;
            if(!range && info.vrr)range=vrr_range_in_mode(*info.vrr,info.refresh_hz());
            if(pace_can_tear && range)vrr=pace.vrr(range->min_hz,range->max_hz,pace_range?PacingDriver::Source::forced:PacingDriver::Source::reported);
            if(!vrr && !pace_vrr_refused) {
                pace_vrr_refused=true;
                core::diagnostic_log("LIVE pacing vrr=0 reason=%s\n",!pace_can_tear?"no_tearing_support":range?"unusable_range":"no_range");
            }
        }
        if(!vrr) {
            if(pace_forced_hz>0)pace.display(pace_forced_hz,PacingDriver::Source::forced);
            else pace.display(info.refresh_hz(),PacingDriver::Source::reported);
        }
        pace_log_display();
    }
    void pace_poll(double now) {
        if(!window)return;
        const bool due=now>=pace_next_poll;
        if(!due && !pace_moved && !pace_display_changed)return;
        const bool other=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST)!=pace_monitor;
        if(other || pace_display_changed)pace_query_display();
        pace_moved=pace_display_changed=false;
        if(!due)return;
        pace_next_poll=now+1;
        if(const auto vblank=query_vblank())pace.vblank(vblank->period_seconds,vblank->last_seconds);
        pace_log_display();
    }
    // What the display really takes, as opposed to the mode Windows reports for it.
    void pace_sample_clock(double now) {
        if(!swapchain || now-pace_clock_at<0.001)return;
        pace_clock_at=now;
        DXGI_FRAME_STATISTICS stats{};
        if(SUCCEEDED(swapchain->GetFrameStatistics(&stats)) && stats.PresentCount && stats.PresentCount!=pace_flip_count) {
            pace_flip_count=stats.PresentCount;pace_flip_at=now;
            const auto& sent=pace_sent[stats.PresentCount%pace_sent.size()];
            if(sent.count==stats.PresentCount)pace.flip_late((double(stats.SyncQPCTime.QuadPart)/pacing_frequency-sent.target)*pace.refresh_hz());
        }
        if(const auto vblank=query_vblank())pace.composition(vblank->last_seconds,now-pace_flip_at<0.1);
    }
    // Blends get what the next frame's own consumption leaves of the logic step.
    void pace_note(uint64_t frame) {
        const double now=now_ms()/1000;
        pace_poll(now);pace_sample_clock(now);
        const double busy=current?current->timing.render_ms/1000:0;
        pace.consume_cost(busy);
        const bool racing=racing_reported && frame_racing() && race_running && interp_enabled && !pso_loading;
        pace.logic_frame(now,frame,racing);
        pace_log_slots(now,racing,busy);
        adapt_light=pace.real_only() && frame_racing();
    }
    UINT present_sync() const {return pacing?(pace.is_vrr()?0:1):options.vsync?1:0;}
    UINT present_flags() const {return (pacing?pace.is_vrr() && tearing:tearing)?DXGI_PRESENT_ALLOW_TEARING:0;}
    // The latency object is one credit per Present, also when an image is dropped after taking it: it stays held.
    bool pace_take_token(double until_ms) {
        if(!latency || pace_token_held)return true;
        const double began=now_ms();
        HANDLE events[]={latency,pace_timer};const DWORD count=pace_timer?2:1;
        for(;;) {
            const double left=until_ms-now_ms();
            if(left<=0) {
                if(WaitForSingleObject(latency,0)==WAIT_OBJECT_0)break;
                // A swapchain that never answers must still reach the 10 s failure of wait().
                if(++pace_token_misses<120)return false;
                wait(latency);break;
            }
            if(pace_timer){LARGE_INTEGER due;due.QuadPart=-LONGLONG(left*10000.0);SetWaitableTimer(pace_timer,&due,0,nullptr,nullptr,FALSE);}
            const auto r=MsgWaitForMultipleObjectsEx(count,events,DWORD(left)+20,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(r==WAIT_OBJECT_0) {
                const double at=now_ms();if(at-began>0.2)pace.observed_flip(at/1000);
                break;
            }
            if(r==WAIT_OBJECT_0+count){messages();if(closing || !pending_width || !pending_height)return true;}
        }
        pace_token_held=true;pace_token_misses=0;return true;
    }
    double frame_arrival=0; // end_frame start of the frame being presented (present log only)
    HANDLE pace_timer{};
    struct Profile {bool enabled=false;uint64_t blends=0,frames=0;double wait=0,patch=0,fix=0,submit=0,track=0,close=0;} prof; // CORE_LIVE_INTERP_PROFILE=1
    // Tracking worker: the render thread only copies batches into the queue and waits at end_frame.
    // End jobs may also patch the first blended image (k=1) as soon as N+1's summary exists, off the render thread.
    struct TrackJob {int kind=0;std::vector<capture::Command> commands;std::vector<std::byte> bytes;uint64_t id=0;
        const std::vector<interp::ConstTarget>* targets=nullptr;uint64_t previous=0,fence_needed=0;double t=0;bool racing_a=false,racing_b=false,paused=false,light=false;};
    bool track_patched=false;double track_patched_t=-1;
    std::thread track_thread;std::mutex track_mutex;std::condition_variable track_cv,track_done;
    std::deque<TrackJob> track_jobs;bool track_stop=false;uint64_t track_ended=0;std::exception_ptr track_error;
    static double now_ms() {return std::chrono::duration<double,std::milli>(Clock::now().time_since_epoch()).count();}

    void assert_owner() const {
        assert(owner == std::this_thread::get_id());
        if (owner != std::this_thread::get_id()) throw std::runtime_error("live D3D12 used outside render thread");
    }
    bool mouse_captured=false;
    unsigned cursor_hides=0;
    LPARAM mouse_position=0;bool mouse_position_known=false;
    void mouse_release() {
        if(!mouse_captured)return;
        photo::mode.mouse.capture(false);
        RAWINPUTDEVICE mouse{1,2,RIDEV_REMOVE,nullptr};RegisterRawInputDevices(&mouse,1,sizeof(mouse));
        ClipCursor(nullptr);
        while(cursor_hides){ShowCursor(TRUE);--cursor_hides;}
        mouse_captured=false;
    }
    void mouse_clip() {
        RECT rect{};GetClientRect(window,&rect);
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&rect),2);ClipCursor(&rect);
    }
    void mouse_update() {
        if(!photo::mode.active.load() || closing){mouse_release();return;}
        const bool focused=window && GetForegroundWindow()==window && !(GetAsyncKeyState(VK_MENU)&0x8000);
        photo::mode.focused=focused;
        if(!photo::capture_allowed(photo::mode.active.load(),focused,photo::mode.menu_open.load(),closing)){mouse_release();return;}
        if(mouse_captured)return;
        RAWINPUTDEVICE mouse{1,2,0,window};
        if(!RegisterRawInputDevices(&mouse,1,sizeof(mouse)))return;
        mouse_captured=true;mouse_clip();
        do {++cursor_hides;} while(ShowCursor(FALSE)>=0);
        photo::mode.mouse.capture(true);
    }
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if(self && (message==WM_CLOSE || message==WM_DESTROY || (message==WM_ENDSESSION && wparam))) {
            self->closing=true;self->screenshot_focus(hwnd,false);self->mouse_release();photo::mode.shutdown();
            if(message==WM_CLOSE){ShowWindow(hwnd,SW_HIDE);return 0;}
        }
        if(self && (message==WM_KILLFOCUS || (message==WM_ACTIVATE && LOWORD(wparam)==WA_INACTIVE) ||
            (message==WM_SYSKEYDOWN && wparam==VK_MENU))) {photo::mode.focused=false;self->mouse_release();}
        if(self && message==WM_INPUT && self->mouse_captured) {
            RAWINPUT input{};UINT size=sizeof(input);
            if(GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam),RID_INPUT,&input,&size,sizeof(RAWINPUTHEADER))==sizeof(input) &&
               input.header.dwType==RIM_TYPEMOUSE && !(input.data.mouse.usFlags&MOUSE_MOVE_ABSOLUTE)) {
                photo::mode.mouse.add(input.data.mouse.lLastX,input.data.mouse.lLastY);
                if(input.data.mouse.lLastX || input.data.mouse.lLastY)photo::mode.keyboard_activity();
            }
        }
        if(self && (message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_HOTKEY))photo::mode.keyboard_activity();
        if(self && message==WM_MOUSEMOVE) {
            if(self->mouse_position_known && self->mouse_position!=lparam)photo::mode.keyboard_activity();
            self->mouse_position=lparam;self->mouse_position_known=true;
            // The menus' hand cursor follows the mouse (menu_pointer.h); not in Photo Mode, not for pen/touch-made moves.
            const bool touch_made=(GetMessageExtraInfo()&0xFFFFFF00)==0xFF515700;
            if(!self->mouse_captured && !photo::mode.active.load() && !touch_made && self->width && self->height) {
                const auto area=centered_placement(self->width,self->height,visible_width(self->width,self->height,self->options.guest_width));
                const auto at=menu_pointer::layout_point(float(GET_X_LPARAM(lparam)),float(GET_Y_LPARAM(lparam)),area.x,area.y,area.width,area.height);
                // Only a move inside the menus' screen counts: a mouse resting, or moving over the bars beside it or
                // outside the window, never takes the cursor from the sensor or the pad (the user, 2026-11-28).
                if(at[0]>=0 && at[0]<=1280 && at[1]>=0 && at[1]<=720)menu_pointer::publish(at[0],at[1]);

            }
        }
        if(self && message==WM_LBUTTONDOWN) {
            const bool touch_made=(GetMessageExtraInfo()&0xFFFFFF00)==0xFF515700;
            if(!self->mouse_captured && !photo::mode.active.load() && !touch_made)menu_pointer::held.store(true);
        }
        if(message==WM_LBUTTONUP || message==WM_KILLFOCUS || message==WM_CAPTURECHANGED)menu_pointer::held.store(false);
        if(self && message==WM_SETCURSOR && self->mouse_captured){SetCursor(nullptr);return TRUE;}
        if(self && message==notice_message){self->notice_tick();return 0;}
        if(self && message==WM_TIMER && wparam==notice_timer){self->notice_tick();return 0;}
        if(self && (message==WM_ACTIVATE || message==WM_SETFOCUS || message==WM_KILLFOCUS))
            self->screenshot_focus(hwnd,message!=WM_KILLFOCUS && !(message==WM_ACTIVATE && LOWORD(wparam)==WA_INACTIVE) && GetForegroundWindow()==hwnd);
        // No function-key shortcuts (user, 2026-11-11): graphics options change only in the Photo Mode menu.
        if(self && message==WM_HOTKEY && wparam==1){if(!self->shot_hook.installed() && GetForegroundWindow()==hwnd)self->screenshot_request();return 0;}
        if(self && !self->shot_hotkey && !self->shot_hook.installed() && (message==WM_KEYUP || message==WM_SYSKEYUP) && wparam==self->options.screenshot_key && GetForegroundWindow()==hwnd) {
            self->screenshot_request();return 0; // Key-down repeats never request a capture; PrintScreen may only send key-up.
        }
        // Alt+Enter toggles borderless fullscreen on the window's monitor (DXGI's own handler is disabled).
        if (self && message == WM_SYSKEYDOWN && wparam == VK_RETURN && (lparam & (1 << 29)) && !(lparam & (1 << 30))) {
            if (!self->fullscreen) {
                GetWindowRect(hwnd, &self->windowed_rect);
                MONITORINFO monitor{sizeof(monitor)};
                GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
                const RECT r = monitor.rcMonitor;
                SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            } else {
                RECT r = self->windowed_rect;
                if (r.right <= r.left || r.bottom <= r.top) { // started borderless: 1920x540 at 96 dpi, in physical pixels
                    const auto dpi_now = dpi::window_dpi(hwnd);
                    r = RECT{80, 80, 80 + dpi::scale_by_dpi(1920, dpi::base_dpi, dpi_now), 80 + dpi::scale_by_dpi(540, dpi::base_dpi, dpi_now)};
                }
                SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
                SetWindowPos(hwnd, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            }
            self->fullscreen = !self->fullscreen;
            return 0;
        }
        if (message == WM_SYSCHAR && wparam == VK_RETURN) return 0; // no beep for Alt+Enter
        if (self && message == WM_DPICHANGED) {
            // Moved to a monitor with another scale (or the scale changed). Fullscreen: refit the monitor.
            // Windowed: keep the physical client size when it fits the new monitor, else take the suggestion.
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            const UINT new_dpi = HIWORD(wparam);
            RECT r = *suggested;
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST), &monitor)) {
                if (self->fullscreen) r = monitor.rcMonitor;
                else {
                    RECT client{};
                    GetClientRect(hwnd, &client);
                    RECT adjust{0, 0, client.right, client.bottom};
                    dpi::adjust_rect(adjust, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), new_dpi);
                    const dpi::Extent frame{(adjust.right - adjust.left) - client.right, (adjust.bottom - adjust.top) - client.bottom};
                    const auto size = dpi::dpi_changed_size({r.right - r.left, r.bottom - r.top}, {client.right, client.bottom}, frame,
                        {monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top});
                    r.right = r.left + size.width; r.bottom = r.top + size.height;
                }
            }
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            core::diagnostic_log( "LIVE dpi changed dpi=%u scale=%u%%\n", unsigned(new_dpi), dpi::scale_percent(new_dpi));
            return 0;
        }
        if (self && message == WM_SIZE) {
            self->pending_width = LOWORD(lparam); self->pending_height = HIWORD(lparam);
            self->occluded = false;
            if(self->mouse_captured)self->mouse_clip();
            return 0;
        }
        if (self && message == WM_ACTIVATE && LOWORD(wparam) != WA_INACTIVE) self->occluded = false;
        if (self && message == WM_TIMER && wparam == title_timer) {self->title_tick();return 0;}
        if(self && self->mouse_captured && message==WM_MOVE)self->mouse_clip();
        if (self && message == WM_MOVE) self->pace_moved = true;
        if (self && message == WM_DISPLAYCHANGE) self->pace_display_changed = true;
        if (message == WM_NCDESTROY && core::input_window.load()==hwnd) core::input_window.store(nullptr);
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    void messages() {
        if(shot_hook.take() && window && GetForegroundWindow()==window) {photo::mode.keyboard_activity();screenshot_request();}
        // PrintScreen held for a second opens the screenshots folder (made first if no screenshot has been taken yet).
        if(shot_hook.take_long_press() && window && GetForegroundWindow()==window) {
            std::error_code error;std::filesystem::create_directories(options.screenshot_directory,error);
            ShellExecuteW(nullptr,L"open",options.screenshot_directory.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        }
        assert_owner();
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if(message.message==WM_QUIT){closing=true;screenshot_focus(window,false);photo::mode.shutdown();mouse_release();}
            TranslateMessage(&message); DispatchMessageW(&message);
        }
        mouse_update();
    }
    void wait(HANDLE event) {
        for (;;) {
            const auto result = MsgWaitForMultipleObjectsEx(1, &event, 10000, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (result == WAIT_OBJECT_0) return;
            if (result == WAIT_OBJECT_0 + 1) {
                messages();
                if (event == latency && (closing || !pending_width || !pending_height)) return;
                continue;
            }
            check(device->GetDeviceRemovedReason());
            throw std::runtime_error("live GPU/presentation wait failed or timed out");
        }
    }
    void wait_fence(uint64_t value) {
        wait_for_fence(fence.Get(),value,fence_event,[this](HANDLE event){wait(event);});
    }
    void wait_loading() {
        if(loading_serial)wait_for_fence(loading_fence.Get(),loading_serial,fence_event,[this](HANDLE event){wait(event);});
    }
    ComPtr<ID3D12Resource> resource(const D3D12_RESOURCE_DESC& desc, D3D12_HEAP_TYPE type,
                                   D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = type;
        ComPtr<ID3D12Resource> out;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&out)));
        return out;
    }
    ComPtr<ID3D12Resource> buffer(uint64_t size) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = size; desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return resource(desc, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    Texture texture(uint32_t w, uint32_t h, bool is_depth = false) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = w; desc.Height = h;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = is_depth ? DXGI_FORMAT_R32G8X24_TYPELESS : DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Flags = is_depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Texture out; out.state = is_depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
        out.resource = resource(desc, D3D12_HEAP_TYPE_DEFAULT, out.state);
        return out;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(unsigned index) const {
        auto handle = rtvs->GetCPUDescriptorHandleForHeapStart(); handle.ptr += index * rtv_stride; return handle;
    }
    void transition(Texture& texture, D3D12_RESOURCE_STATES state) {
        if (texture.state == state) return;
        D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {texture.resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, texture.state, state};
        if(interp_n && &texture!=pace_quiet[0] && &texture!=pace_quiet[1])states.note(texture.resource.Get(),texture.state,state);
        cmd()->ResourceBarrier(1, &barrier); texture.state = state;
    }
    ID3D12GraphicsCommandList* cmd() {return rec?rec:current->list.Get();}
    // RawDraw may only free what the GPU can no longer reach, including pending re-executions (S5B-P2 guards).
    uint64_t raw_completed() {
        const uint64_t done=fence->GetCompletedValue();if(!interp_n)return done;
        while(!guards.empty() && guards.front().done && guards.front().done<=done)guards.pop_front();
        uint64_t limit=done;for(const auto& g:guards)if(!g.done || g.done>done)limit=std::min(limit,g.key-1);
        return limit;
    }
    void begin() {
        assert_owner();
        if (current) return;
        if(gfx_work)gfx_boundary();
        const auto begin_start=Clock::now();
        auto& batch = batches[slot];
        if (batch.fence) { wait_fence(batch.fence); collect(); }
        check(batch.allocator->Reset()); check(batch.list->Reset(batch.allocator.Get(), nullptr));
        batch.timing = {}; batch.dump = {}; batch.native_dump = {}; batch.dump_id = 0;
        current = &batch;
        if(interp_n) {
            if(raw && !raw_hooked){raw->state_log(&states);raw->capture_constants(true);raw_hooked=true;}
            if(raw)raw->take_draw_constants();
            frame_segment=states.open();frame_key=next_fence+1;frame_dirty=!raw_hooked;guards.push_back({frame_key,0});
        }
        if(raw)raw->begin(batch.list.Get(),slot,raw_completed(),next_fence+1,
            [this](uint64_t value){wait_fence(value);});
        if(raw && swapchain)raw->visible_width(visible_width(width,height,options.guest_width));
        batch.list->EndQuery(batch.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        batch.timing.begin_ms=elapsed(begin_start);
        if (!initialized) {
            const float black[4] = {0, 0, 0, 1};
            batch.list->ClearRenderTargetView(rtv(0), black, 0, nullptr);
            batch.list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(),
                D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1, 0, 0, nullptr);
            initialized = true;
        }
    }
    Image image(const Readback& readback) {
        Image out{readback.width, readback.height, std::vector<uint8_t>(size_t(readback.width) * readback.height * 4)};
        void* bytes; D3D12_RANGE read{0, SIZE_T(readback.size)};
        check(readback.resource->Map(0, &read, &bytes));
        for (uint32_t row = 0; row < out.height; ++row)
            std::memcpy(out.bgra.data() + size_t(row) * out.width * 4,
                static_cast<uint8_t*>(bytes) + readback.footprint.Offset + size_t(row) * readback.footprint.Footprint.RowPitch,
                size_t(out.width) * 4);
        D3D12_RANGE empty{0, 0}; readback.resource->Unmap(0, &empty);
        return out;
    }
    Readback copy(Texture& texture) {
        Readback out;
        auto desc = texture.resource->GetDesc(); out.width = uint32_t(desc.Width); out.height = desc.Height;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &out.footprint, nullptr, nullptr, &out.size);
        out.resource = buffer(out.size);
        transition(texture, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = out.resource.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = out.footprint;
        src.pResource = texture.resource.Get(); src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd()->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        return out;
    }
    void submit(uint64_t frame) {
        auto& batch = *current; batch.timing.frame = frame;
        if(raw)raw->finish_textures();
        if(raw && frame)raw->timing(batch.timing);
        batch.list->EndQuery(batch.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
        batch.list->ResolveQueryData(batch.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, batch.timestamps.Get(), 0);
        check(batch.list->Close());
        ID3D12CommandList* lists[] = {batch.list.Get()}; queue->ExecuteCommandLists(1, lists);
        check(queue->Signal(fence.Get(), ++next_fence)); batch.fence = next_fence;batch.submitted=Clock::now();
        if(interp_n)for(auto& g:guards)if(g.key==frame_key && !g.done)g.done=next_fence; // not kept for re-execution
        pending.push_back(&batch); current = nullptr; slot = (slot + 1) % 2;
    }
    void collect() {
        assert_owner();
        const uint64_t completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX) { check(device->GetDeviceRemovedReason()); throw std::runtime_error("live device removed"); }
        for(auto& a:aux)if(a->fence<=completed)pace_collect_cost(*a);
        while (!pending.empty() && pending.front()->fence <= completed) {
            auto& batch = *pending.front();
            void* bytes; D3D12_RANGE read{0, 16}; check(batch.timestamps->Map(0, &read, &bytes));
            uint64_t ticks[2]; std::memcpy(ticks, bytes, sizeof(ticks));
            D3D12_RANGE empty{0, 0}; batch.timestamps->Unmap(0, &empty);
            batch.timing.gpu_ms += double(ticks[1] - ticks[0]) * 1000.0 / frequency;
            if(pacing && batch.timing.frame)pace.image_cost(batch.timing.gpu_ms/1000);
            if(options.title_stats && batch.timing.frame)title_stats.gpu(batch.timing.gpu_ms);
            if(raw)raw->gpu_timing(size_t(&batch-batches),batch.timing);
            if(batch.submitted!=Clock::time_point{})batch.timing.fence_lag_ms=elapsed(batch.submitted);
            if (batch.timing.frame) ready.push_back(batch.timing);
            if (const auto id = batch.dump_id ? batch.dump_id : batch.timing.frame) {
                if (batch.dump.resource) dumps.emplace_back(id, image(batch.dump));
                if (batch.native_dump.resource) native_dumps.emplace_back(id,image(batch.native_dump));
            }
            batch.dump = {}; batch.native_dump = {}; batch.dump_id = 0; batch.fence = 0; pending.pop_front();
        }
        for(auto i=aux_dumps.begin();i!=aux_dumps.end();) {
            if(i->fence>completed){++i;continue;}
            (i->native?native_dumps:dumps).emplace_back(i->id,image(i->data));i=aux_dumps.erase(i);
        }
    }
    void drain() { assert_owner(); if (!pending.empty()) wait_fence(pending.back()->fence); collect(); }
    void build_blit() {
        static constexpr char source[] = R"(
Texture2D<float4> image : register(t0); SamplerState linearClamp : register(s0);
cbuffer Present : register(b0) { float2 shown; float2 origin; }
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID) {
    Vertex v; float2 uv = float2((id << 1) & 2, id & 2);
    v.position = float4(uv * float2(2,-2) + float2(-1,1), 0, 1); v.uv = uv * shown + origin; return v;
}
float4 ps(Vertex v) : SV_Target { return float4(image.Sample(linearClamp, v.uv).rgb, 1); }
)";
        ComPtr<ID3DBlob> vs, ps, errors;
        check(D3DCompile(source, sizeof(source) - 1, "L0 present", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &errors));
        check(D3DCompile(source, sizeof(source) - 1, "L0 present", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &errors));
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1, &range}; parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0, 0, 4}; parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS; sampler.MaxAnisotropy = 1;
        sampler.MaxLOD = D3D12_FLOAT32_MAX; sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{2, parameters, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
        ComPtr<ID3DBlob> serialized;
        check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
        check(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&root)));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = root.Get(); pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.BlendState.RenderTarget[0].SrcBlend = pso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlend = pso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
        pso.BlendState.RenderTarget[0].BlendOp = pso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        pso.DepthStencilState.StencilReadMask = pso.DepthStencilState.StencilWriteMask = 0xFF;
        pso.DepthStencilState.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
        pso.DepthStencilState.BackFace = pso.DepthStencilState.FrontFace;
        pso.SampleMask = UINT_MAX; pso.SampleDesc.Count = 1;
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets = 1; pso.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
        check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&blit)));
    }
    void make_outputs() {
        if (swapchain) {
            for (unsigned i = 0; i < swap_buffers(); ++i) {
                check(swapchain->GetBuffer(i, IID_PPV_ARGS(&output[i].resource)));
                output[i].state = D3D12_RESOURCE_STATE_PRESENT;
                device->CreateRenderTargetView(output[i].resource.Get(), nullptr, rtv(i + 1));
            }
            // Not in the first frames of a race: created there, they made it start late (measured: 44 ms, four updates undrawn).
            if(pacing)for(uint32_t i=0;i<pace_ring_ready;++i)pace_ring_image(pace_ring[i]);
        } else {
            output[0] = texture(width, height);
            device->CreateRenderTargetView(output[0].resource.Get(), nullptr, rtv(1));
        }
    }
    explicit Impl(const Options& opts) : options(opts), width(opts.width), height(opts.height) {
        if(!options.debug)options.debug=debug_flags(std::getenv("CORE_LIVE_DEBUG")?std::getenv("CORE_LIVE_DEBUG"):"");
        if(!options.tap.empty()) {
            options.deterministic=true;
            const auto read=options.texture_reader;
            options.texture_reader=[this,read](uint32_t address,uint32_t length) {
                require(bool(read),"live tap texture reader unavailable");std::vector<std::byte> bytes;
                try {bytes=read(address,length);}
                catch(const TextureReadUnavailable&){tap->read(address,length,{},false);throw;}
                tap->read(address,length,bytes,true);return bytes;
            };
            const auto write=options.texture_writer;
            options.texture_writer=[this,write](uint32_t address,uint64_t generation,std::span<const std::byte> bytes) {
                require(bool(write),"live tap guest writer unavailable");write(address,generation,bytes);tap->write(address,generation,bytes);
            };
        }
        present_log=options.present_log;
        hold_enabled=options.hold_partial.value_or(hold_partial_config() && !options.deterministic);
        hold_limit_ms=hold_limit_config();
        const char* mode=std::getenv("CORE_LIVE_INTERP");
        interp_n=options.interp?*options.interp:interp::parse_mode(mode?mode:"");
        require(interp_n==0 || interp_n==2 || interp_n==3,"live interpolation must be 0, 2 or 3");
        photo=std::make_unique<photo::Probe>(std::vector<photo::Offset>{});
        if(const char* path=std::getenv("CORE_PHOTO_CAMERA_FILE");path && *path)photo_camera_file=std::make_unique<photo::CameraFile>(std::filesystem::path(reinterpret_cast<const char8_t*>(path)));
        if(const char* setting=std::getenv("CORE_PHOTO_PROBE"))photo=std::make_unique<photo::Probe>(photo::parse_offsets(setting));
        if(const auto* path=std::getenv("CORE_PHOTO_AUDIT");path && *path) {
            const auto* tag=std::getenv("CORE_PHOTO_AUDIT_TAG");
            photo->audit=std::make_unique<photo::audit::Session>(path,tag?tag:"");
        }
        if(interp_n && (!options.deterministic || options.window)) { // A window has a clock, even in a replay.
            pacing=true;
            if(const char* v=std::getenv("CORE_LIVE_VRR"))pace_vrr_wanted=parse_vrr_switch(v);
            if(const char* v=std::getenv("CORE_LIVE_VRR_RANGE");v && *v)pace_range=parse_vrr_range(v);
            if(const char* v=std::getenv("CORE_LIVE_REFRESH_HZ");v && *v)pace_forced_hz=parse_refresh_hz(v);
        }
        if(interp_n) {
            // Blended images re-execute recorded GPU work only: no guest reads, guest writes or RawDraw state changes.
            tracker=std::make_unique<interp::Tracker>(3,false);tracker->pair_options(interp::pair_options_from_env());
            if(const char* f=std::getenv("CORE_LIVE_INTERP_FALLBACK"))interp_fallback=std::string_view(f)!="0";
            if(const char* q=std::getenv("CORE_LIVE_INTERP_EARLY_TRACK"))interp_early_track=std::string_view(q)!="0";
            if(const char* m=std::getenv("CORE_LIVE_INTERP_MENUS"))interp_menus=std::string_view(m)=="1";
            if(const char* q=std::getenv("CORE_LIVE_INTERP_PROFILE"))prof.enabled=std::string_view(q)=="1";
            if(const char* m=std::getenv("CORE_LIVE_INTERP_MASK"))interp_mask=uint32_t(std::strtoul(m,nullptr,0))&interp::bones_v1;
            pace_timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
            if(!pace_timer)pace_timer=CreateWaitableTimerExW(nullptr,nullptr,0,TIMER_ALL_ACCESS);
            track_thread=std::thread([this]{track_loop();});
            core::diagnostic_log("LIVE interp=%u fallback=%d mask=%u menus=%d pair=%d max_jump=%.3f mechanism=reexecute\n",interp_n,int(interp_fallback),interp_mask,int(interp_menus),
                int(tracker->pair_options().position),tracker->pair_options().max_jump);
        }
    }
    void track_loop() {
        SetThreadDescription(GetCurrentThread(),L"Core interp tracking");
        for(;;) {
            TrackJob job;
            {std::unique_lock lock(track_mutex);track_cv.wait(lock,[&]{return track_stop || !track_jobs.empty();});
                if(track_jobs.empty())return;job=std::move(track_jobs.front());track_jobs.pop_front();}
            try {
                if(job.kind!=1)tracker->light(job.light);
                if(job.kind==0)tracker->record(job.commands,job.bytes);
                else if(job.kind==1)tracker->resize();
                else {
                    tracker->end_frame(job.id);track_patched=false;track_patched_t=-1;
                    const auto* fb=tracker->latest();const auto* fa=fb?tracker->before(*fb):nullptr;
                    if(job.targets && fa && fa->id==job.previous && fa->id+1==fb->id && fence->GetCompletedValue()>=job.fence_needed &&
                        interp::decide_live(fa->summary,fb->summary,job.racing_a,job.racing_b,interp_menus,interp_fallback,job.paused)==interp::Reason::blend) {
                        const auto ctx=interp::context(*tracker,*fa,*fb,fb->pair_from_prev);
                        interp::patch_constants(*tracker,*fa,*fb,fb->pair_from_prev,ctx,job.t,interp_mask,*job.targets,4);track_patched=true;track_patched_t=job.t;
                    }
                }
            } catch(...) {std::lock_guard lock(track_mutex);if(!track_error)track_error=std::current_exception();}
            if(job.kind==2){std::lock_guard lock(track_mutex);track_ended=job.id;track_done.notify_all();}
        }
    }
    void track_push(TrackJob&& job) {{std::lock_guard lock(track_mutex);track_jobs.push_back(std::move(job));}track_cv.notify_one();}
    void track_end_push(uint64_t frame,bool patch,bool light=false,double first_t=-1) {
        TrackJob job;job.kind=2;job.id=frame;job.light=light;
        if(patch && recorded.ok){job.targets=&recorded.constants;job.previous=recorded.frame;job.fence_needed=recorded.last_use;job.t=first_t>=0?first_t:1.0/double(interp_n);job.racing_a=recorded.racing;job.racing_b=frame_racing();job.paused=recorded.paused || race_paused;}
        track_push(std::move(job));
    }
    void track_end_wait(uint64_t frame) {
        std::unique_lock lock(track_mutex);
        // Images of the step before may fall due meanwhile.
        if(pacing)while(!track_done.wait_for(lock,std::chrono::milliseconds(1),[&]{return track_ended==frame || track_error;})){lock.unlock();flush_deferred(false);lock.lock();}
        track_done.wait(lock,[&]{return track_ended==frame || track_error;});
        if(track_error)std::rethrow_exception(track_error);
    }
    void initialize() {
        const auto& opts = options;
        if (!width || !height || width > 16384 || height > 16384) throw std::runtime_error("invalid live output dimensions");
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))); device = create_device(factory.Get(), opts.warp);
        if(l4b_flags(pso_env("CORE_LIVE_L4B","all"))) {
            const auto luid=device->GetAdapterLuid();ComPtr<IDXGIAdapter1> selected;
            if(opts.warp)check(factory->EnumWarpAdapter(IID_PPV_ARGS(&selected)));else check(factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(&selected)));
            DXGI_ADAPTER_DESC1 identity{};check(selected->GetDesc1(&identity));
            LARGE_INTEGER umd{};selected->CheckInterfaceSupport(__uuidof(IDXGIDevice),&umd);
            adapter={luid.LowPart,uint32_t(luid.HighPart),identity.VendorId,identity.DeviceId,identity.SubSysId,identity.Revision,uint64_t(umd.QuadPart)};
        }
        D3D12_COMMAND_QUEUE_DESC desc{}; desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        check(queue->GetTimestampFrequency(&frequency));
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event) throw std::runtime_error("cannot create live fence event");
        D3D12_DESCRIPTOR_HEAP_DESC heap{}; heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; heap.NumDescriptors = 5 + pace_ring_size;
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&rtvs)));
        rtv_stride = device->GetDescriptorHandleIncrementSize(heap.Type);
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; heap.NumDescriptors = 1;
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&dsv)));
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        check(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&srv)));
        for (auto& batch : batches) {
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&batch.allocator)));
            check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, batch.allocator.Get(), nullptr, IID_PPV_ARGS(&batch.list)));
            check(batch.list->Close());
            D3D12_QUERY_HEAP_DESC query{}; query.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; query.Count = 2;
            check(device->CreateQueryHeap(&query, IID_PPV_ARGS(&batch.queries))); batch.timestamps = buffer(16);
        }
        build_blit();
        if (opts.overlay) host_overlay = std::make_unique<OverlayRenderer>(device.Get(), opts.overlay);
        if (opts.window) {
            // B2: normally already set process-wide at startup (main / backend constructor); idempotent here.
            if (dpi::enable_process_awareness() == dpi::Level::unaware) {
                core::diagnostic_log( "LIVE warning: DPI awareness unavailable; sizes may be virtualised\n");
                SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            }
            WNDCLASSW wc{}; wc.lpfnWndProc = procedure; wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"SFRCoreLiveL0"; wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("cannot register live window");
            const DWORD style = opts.borderless ? WS_POPUP : WS_OVERLAPPEDWINDOW;
            fullscreen = opts.borderless;
            RECT rect{0, 0, LONG(width), LONG(height)}; dpi::adjust_rect(rect, style, dpi::window_dpi(nullptr));
            window = CreateWindowExW(0, wc.lpszClassName, L"SFR Core", style,
                0, 0, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, this);
            if (!window) throw std::runtime_error("cannot create live window");
            if(opts.borderless) {
                MONITORINFO monitor{sizeof(monitor)};
                if(!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor))throw std::runtime_error("cannot get live monitor size");
                const auto r=monitor.rcMonitor;
                if(!SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE))throw std::runtime_error("cannot size live borderless window");
            }
            RECT client{};if(!GetClientRect(window,&client))throw std::runtime_error("cannot get live client size");
            width=pending_width=uint32_t(client.right);height=pending_height=uint32_t(client.bottom);
            dpi::log_awareness(window,width,height);
            if(!width || !height || width>16384 || height>16384)throw std::runtime_error("invalid live output dimensions");
            // Keep the user's IME (e.g. Chinese input) from intercepting game keys in this window only.
            ImmAssociateContextEx(window, nullptr, 0);
            // Keep the display awake while the game window exists; an idle display-off throttles vsync presents.
            SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
            ComPtr<IDXGIFactory5> factory5;
            BOOL supported = FALSE;
            if (SUCCEEDED(factory.As(&factory5)))
                factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &supported, sizeof(supported));
            pace_can_tear = pacing && supported;
            tearing = supported && (!opts.vsync || (pacing && pace_vrr_wanted));
            DXGI_SWAP_CHAIN_DESC1 swap{}; swap.Width = width; swap.Height = height;
            swap.Format = DXGI_FORMAT_B8G8R8A8_UNORM; swap.SampleDesc.Count = 1;
            swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; swap.BufferCount = swap_buffers();
            swap.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            swap.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
            ComPtr<IDXGISwapChain1> created;
            check(factory->CreateSwapChainForHwnd(queue.Get(), window, &swap, nullptr, nullptr, &created));
            check(created.As(&swapchain)); check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER));
            check(swapchain->SetMaximumFrameLatency(1)); latency = swapchain->GetFrameLatencyWaitableObject();
            if (!latency) throw std::runtime_error("missing swapchain waitable object");
            ShowWindow(window, SW_SHOW);
            core::input_window.store(window);
        }
        options.width=width;options.height=height;
        const uint32_t logical=options.guest_width;
        if(logical<layout_width || logical>max_logical_width)throw std::runtime_error("invalid live guest logical width");
        if(options.percent_scale) {
            // Square pixels from the output height: the frame may be wider than the window (live crop).
            options.scale_x=output_scale(height,options.resolution_scale,720);
            options.scale_y=output_scale(height,options.resolution_scale,720);
            if(options.resolution_scale && (uint64_t(width)*options.resolution_scale>1638400 || uint64_t(height)*options.resolution_scale>1638400))
                core::diagnostic_log("LIVE scale_clamped output=%ux%u resolution_scale=%u limit=16384\n",width,height,options.resolution_scale);
        }
        const auto sx=options.scale_x.fitted(logical),sy=options.scale_y.fitted(720);
        if(sx!=options.scale_x || sy!=options.scale_y)core::diagnostic_log("LIVE scale_clamped guest=%ux720 limit=16384\n",logical);
        options.scale_x=sx;options.scale_y=sy;
        options.msaa_supported=msaa_supported(device.Get())&options.msaa_limit;options.msaa_used=msaa_step_down(options.msaa,options.msaa_supported);
        if(options.msaa)core::diagnostic_log("LIVE msaa requested=%u used=%u supported=%s%s%s\n",options.msaa,options.msaa_used,options.msaa_supported&2?"2,":"",options.msaa_supported&4?"4,":"",options.msaa_supported&8?"8,":"");
        if(options.transparency_aa && !options.msaa_used)core::diagnostic_log("LIVE transparency_aa ignored reason=no_msaa\n");
        if(!options.tap.empty())tap=std::make_unique<StreamTap>(options.tap,options);
        if(photo::mode.active.load())gfx_create();
        color = texture(sx.extent(logical), sy.extent(720));title_w=sx.extent(logical);title_h=sy.extent(720);
        depth = texture(sx.extent(logical), sy.extent(720), true);
        device->CreateRenderTargetView(color.resource.Get(), nullptr, rtv(0));
        D3D12_DEPTH_STENCIL_VIEW_DESC depth_view{};depth_view.Format=DXGI_FORMAT_D32_FLOAT_S8X24_UINT;depth_view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.resource.Get(), &depth_view, dsv->GetCPUDescriptorHandleForHeapStart());
        D3D12_SHADER_RESOURCE_VIEW_DESC view{}; view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; view.Texture2D.MipLevels = 1;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        device->CreateShaderResourceView(color.resource.Get(), &view, srv->GetCPUDescriptorHandleForHeapStart());
        make_outputs();
        screenshot_resize();
        if(pacing){pace.present_model(bool(swapchain));pace_query_display();}
        trace_begin();
    }
    ~Impl() {
        assert_owner();closing=true;screenshot_focus(window,false);mouse_release();photo::mode.shutdown();
        trace_end();
        if(pacing) {
            const auto& c=pace.counters();
            core::diagnostic_log("LIVE pacing summary images=%llu blends=%llu reals=%llu skip_passed=%llu skip_budget=%llu real_dropped=%llu late=%llu reanchors=%llu prepatched=%llu repatches=%llu margin_ms=%.2f hz=%.3f source=%s vrr=%d\n",
                pace_shown,c.blends,c.reals,c.skip_passed,c.skip_budget,c.real_dropped,c.late,c.reanchors,pace_prepatched,pace_repatches,pace.margin()*1000,pace.refresh_hz(),PacingDriver::source_name(pace.source()),int(pace.is_vrr()));
        }
        if(track_thread.joinable()){{std::lock_guard lock(track_mutex);track_stop=true;}track_cv.notify_all();track_thread.join();}
        if(loading_serial)try {wait_loading();}catch(...){}
        if (fence && next_fence) {
            try { wait_fence(next_fence); }
            catch (...) {
                ComPtr<ID3D12Device5> removable;
                if (SUCCEEDED(device.As(&removable))) removable->RemoveDevice();
            }
        }
        if(output_steps&step_shot)core::diagnostic_log("LIVE screenshot failed: closing before an image was recorded\n");
        shot.reset();
        if (window) DestroyWindow(window);
        if (latency) CloseHandle(latency);
        if (fence_event) CloseHandle(fence_event);
        if (pace_timer) CloseHandle(pace_timer);
    }
    void paint_preparation(size_t done,size_t total,bool finish=false,bool overlay=false) {
        if(!window || (!overlay && !(boot1&boot1_screen)))return;
        if(!finish && Clock::now()-preparation_present<std::chrono::milliseconds(16))return;
        if(loading_serial && loading_fence->GetCompletedValue()<loading_serial)return;
        if(preparation_fence && fence->GetCompletedValue()<preparation_fence) {
            if(!finish)return;
            wait_fence(preparation_fence);
        }
        sync_output();
        if(!pending_width || !pending_height || !IsWindowVisible(window) || (finish && closing))return;
        if(!preparation_allocator) {
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&preparation_allocator)));
            check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,preparation_allocator.Get(),nullptr,IID_PPV_ARGS(&preparation_list)));
            check(preparation_list->Close());
        }
        check(preparation_allocator->Reset());check(preparation_list->Reset(preparation_allocator.Get(),nullptr));
        const auto index=swapchain->GetCurrentBackBufferIndex();auto& target=output[index];
        const auto transition=[&](D3D12_RESOURCE_STATES state) {
            if(target.state==state)return;
            D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={target.resource.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,target.state,state};
            preparation_list->ResourceBarrier(1,&barrier);target.state=state;
        };
        transition(D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto clear=[&](const std::array<float,4>& color,std::span<const D3D12_RECT> rectangles) {
            preparation_list->ClearRenderTargetView(rtv(index+1),color.data(),UINT(rectangles.size()),rectangles.data());
        };
        if(overlay) {
            clear({0,0,0,1},{});
            if(loading_image.resource) {
                const auto rtv_handle=rtv(index+1);D3D12_VIEWPORT viewport{0,0,float(width),float(height),0,1};D3D12_RECT scissor{0,0,LONG(width),LONG(height)};
                preparation_list->RSSetViewports(1,&viewport);preparation_list->RSSetScissorRects(1,&scissor);
                preparation_list->OMSetRenderTargets(1,&rtv_handle,FALSE,nullptr);preparation_list->SetPipelineState(blit.Get());preparation_list->SetGraphicsRootSignature(root.Get());
                ID3D12DescriptorHeap* heaps[]={loading_srv.Get()};preparation_list->SetDescriptorHeaps(1,heaps);
                preparation_list->SetGraphicsRootDescriptorTable(0,loading_srv->GetGPUDescriptorHandleForHeapStart());
                const float shown[]={1,1,0,0};preparation_list->SetGraphicsRoot32BitConstants(1,4,shown,0);
                preparation_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);preparation_list->DrawInstanced(3,1,0,0);
            }
            draw_loading_progress(int(width),int(height),done,total,clear);
        } else if(finish) {
            // B10: the boot image stays up until the first frame worth showing replaces it.
            if(hold_enabled && boot_text_screen)draw_preparation(int(width),int(height),preparation_total,preparation_total,false,clear,false);
            else clear({0,0,0,1},{});
        } else {
            if(total)preparation_total=total;
            if(boot_text_screen)draw_preparation(int(width),int(height),done,total,closing,clear);
            else clear({0,0,0,1},{});
        }
        if(overlay && !loading_fence)check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&loading_fence)));
        screenshot_copy(preparation_list.Get(),target,overlay?loading_fence.Get():fence.Get(),overlay?loading_serial+1:next_fence+1);
        // The boot panel over the boot wait (its own timeline keeps it away from a warm launch).
        if(!overlay && host_overlay && host_overlay->prepare(width,height)) {
            transition(D3D12_RESOURCE_STATE_RENDER_TARGET);
            host_overlay->draw(preparation_list.Get(),rtv(index+1),fence->GetCompletedValue(),next_fence+1);
        }
        transition(D3D12_RESOURCE_STATE_PRESENT);check(preparation_list->Close());
        ID3D12CommandList* lists[]={preparation_list.Get()};queue->ExecuteCommandLists(1,lists);
        if(overlay) {
            check(queue->Signal(loading_fence.Get(),++loading_serial));
        } else {check(queue->Signal(fence.Get(),++next_fence));preparation_fence=next_fence;}
        const auto result=swapchain->Present(0,(finish?0:DXGI_PRESENT_DO_NOT_WAIT)|(tearing?DXGI_PRESENT_ALLOW_TEARING:0));
        if(result!=DXGI_ERROR_WAS_STILL_DRAWING)check(result);
        preparation_present=Clock::now();
        if(!first_paint_logged){first_paint_logged=true;core::diagnostic_log("LIVE first_paint since_process_ms=%.3f\n",process_ms());}
    }
    void sync_output() {
        messages();
        if (!swapchain || !pending_width || !pending_height || (pending_width == width && pending_height == height)) return;
        if(preparation_fence)wait_fence(preparation_fence);
        wait_loading();
        drain();
        if(pacing && next_fence)wait_fence(next_fence); // Images shown after the last frame's list still copy from the ring.
        if(shot)shot->wait();
        for (auto& texture : output) texture.resource.Reset();
        pace_drop_all();for(auto& image:pace_ring)image.texture.resource.Reset();
        width = pending_width; height = pending_height;
        check(swapchain->ResizeBuffers(swap_buffers(), width, height, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT | (tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0)));
        make_outputs();
        screenshot_resize();
    }
    RawDraw& raw_draw() {
        if(!raw){raw=std::make_unique<RawDraw>(device.Get(),options,
            NativeTarget{color.resource.Get(),&color.state,rtv(0)},NativeTarget{depth.resource.Get(),&depth.state,dsv->GetCPUDescriptorHandleForHeapStart()},phases,adapter,photo.get());
            raw->guest_size(guest_width,guest_height);
            if(swapchain)raw->visible_width(visible_width(width,height,options.guest_width));
            raw->begin(current->list.Get(),slot,raw_completed(),next_fence+1,
                [this](uint64_t value){wait_fence(value);});}
        return *raw;
    }
    // real=false: an interpolated re-submission (no tap, no tracking).
    void consume(const RecordedBatch& batch,bool real) {
        if(real)flush_deferred(false);
        begin();const auto start=Clock::now();
        {
            PhaseScope phase(phases,Phase::decode);
            if(real && tap)tap->record(batch);
            auto& r=raw_draw();
            transition(color,D3D12_RESOURCE_STATE_RENDER_TARGET);
            for(const auto& c:batch.commands) {
                if(c.offset>batch.bytes.size() || c.length>batch.bytes.size()-c.offset)throw std::runtime_error("live recorder payload range");
                r.consume(c,batch.bytes.subspan(c.offset,c.length));
            }
        }
        current->timing.render_ms+=elapsed(start);
        if(real && tracker){TrackJob job;job.light=adapt_light;job.commands.assign(batch.commands.begin(),batch.commands.end());job.bytes.assign(batch.bytes.begin(),batch.bytes.end());track_push(std::move(job));}
    }
    void clear_targets(const Clear& clear,bool real) {
        if(real)flush_deferred(false);
        begin(); const auto start = Clock::now();
        {
        PhaseScope phase(phases,Phase::clear);
        if(real && tap)tap->clear(clear);
        if (clear.flags & ~0x3Fu) throw std::runtime_error("invalid live clear flags");
        if ((clear.flags & 0x10) && (!std::isfinite(clear.depth) || clear.depth < 0 || clear.depth > 1))
            throw std::runtime_error("invalid live clear depth");
        std::vector<D3D12_RECT> rectangles;
        const auto add = [&](Rect rect) {
            rect.left = std::max({rect.left, clear.clip.left, 0}); rect.top = std::max({rect.top, clear.clip.top, 0});
            rect.right = std::min({rect.right, clear.clip.right, int32_t(options.guest_width)}); rect.bottom = std::min({rect.bottom, clear.clip.bottom, 720});
            if(rect.left>=rect.right || rect.top>=rect.bottom)return;
            const D3D12_RECT mapped{LONG(options.scale_x.edge(rect.left)),LONG(options.scale_y.edge(rect.top)),
                                   LONG(options.scale_x.edge(rect.right)),LONG(options.scale_y.edge(rect.bottom))};
            if(mapped.left<mapped.right && mapped.top<mapped.bottom)rectangles.push_back(mapped);
        };
        if (clear.rectangles.empty()) add({0, 0, int32_t(guest_width), int32_t(guest_height)});
        else for (auto rect : clear.rectangles) add(rect);
        if (!rectangles.empty()) {
            if (clear.flags & 1) {
                transition(color, D3D12_RESOURCE_STATE_RENDER_TARGET);
                const float rgba[] = {float((clear.color >> 16) & 255) / 255, float((clear.color >> 8) & 255) / 255,
                                      float(clear.color & 255) / 255, float(clear.color >> 24) / 255};
                current->list->ClearRenderTargetView(rtv(0), rgba, UINT(rectangles.size()), rectangles.data());
            }
            if (clear.flags & 0x30) {
                transition(depth,D3D12_RESOURCE_STATE_DEPTH_WRITE);
                auto flags = D3D12_CLEAR_FLAGS(((clear.flags & 0x10) ? D3D12_CLEAR_FLAG_DEPTH : 0) |
                                             ((clear.flags & 0x20) ? D3D12_CLEAR_FLAG_STENCIL : 0));
                current->list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(), flags,
                    clear.depth, uint8_t(clear.stencil), UINT(rectangles.size()), rectangles.data());
            }
        }
        }
        current->timing.render_ms += elapsed(start);

    }
    // What the frame's shown_width (with its flags, aspect.h) means for the logical frame.
    struct OutputView {uint32_t logical,pixels;bool centered,wrapped,part;float shown[2];};
    OutputView output_view() const {
        OutputView v{};v.logical=options.guest_width;
        v.centered=(shown_width&centered_view)!=0;v.wrapped=v.centered && (shown_width&wrapped_backdrop)!=0;
        v.pixels=shown_width&~(centered_view|wrapped_backdrop|middle_part);
        v.part=v.pixels && shown_height && v.pixels<=v.logical && shown_height<=720;
        v.shown[0]=v.part?float(v.pixels)/float(v.logical):1;v.shown[1]=v.part?float(shown_height)/720:1;
        return v;
    }
    // Native color -> a cleared output, for the normal and the interpolated present. The console display scaler
    // stretches an 880x720 shown area into the usual 16:9 display area. A wide frame fills a logical:720 area: the whole
    // window when the shapes match, letterboxed otherwise (aspect_override, resizes).
    void draw_output(ID3D12GraphicsCommandList* list,D3D12_CPU_DESCRIPTOR_HANDLE target) {
        const auto v=output_view();
        // Live crop: a window narrower than the frame shows its middle, at the frame's own pixel size (aspect.h).
        const uint32_t visible=visible_width(width,height,v.logical);
        const float kept=float(visible)/float(v.logical);
        const auto place=v.centered && v.part?centered_placement(width,height,visible):placement(width,height,visible);
        D3D12_VIEWPORT viewport{place.x,place.y,place.width,place.height,0,1};
        D3D12_RECT scissor{0,0,LONG(width),LONG(height)};
        list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&scissor);
        list->OMSetRenderTargets(1,&target,FALSE,nullptr);list->SetPipelineState(blit.Get());
        list->SetGraphicsRootSignature(root.Get());ID3D12DescriptorHeap* heaps[]={srv.Get()};
        list->SetDescriptorHeaps(1,heaps);list->SetGraphicsRootDescriptorTable(0,srv->GetGPUDescriptorHandleForHeapStart());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if(show_boot) {
            paint_boot_image(list,target);
        } else if(v.wrapped && v.part && v.pixels==1280 && v.logical>1280) {
            // W3: a 1280 view with its backdrop wrapped around it (ui_layout.h): left bar | centre | right bar, each from
            // its own region of the W-wide buffer, inside the full logical rectangle.
            const auto wide=place;
            const auto regions=ui::wrap_regions(v.logical,visible);
            float x=wide.x;
            for(const auto& region:regions) {
                const float part_width=float(region.width)*wide.width/kept;
                const D3D12_VIEWPORT part_viewport{x,wide.y,part_width,wide.height,0,1};
                const float constants[]={float(region.width),v.shown[1],float(region.x),0};
                list->RSSetViewports(1,&part_viewport);
                list->SetGraphicsRoot32BitConstants(1,4,constants,0);list->DrawInstanced(3,1,0,0);
                x+=part_width;
            }
        } else {
            // A centred 16:9 screen is shown whole; anything across the frame loses the sides the window cannot show.
            const bool crop=!(v.centered && v.part);
            const float constants[]={crop?v.shown[0]*kept:v.shown[0],v.shown[1],
                (shown_width&middle_part)?middle_origin(v.logical):crop?v.shown[0]*(1-kept)/2:0,0};
            list->SetGraphicsRoot32BitConstants(1,4,constants,0);list->DrawInstanced(3,1,0,0);
        }
    }
    void blit_to(Texture& target,unsigned index) {
        transition(color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); transition(target, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const float black[] = {0, 0, 0, 1}; const auto target_rtv = rtv(index + 1);
        auto* list = cmd(); list->ClearRenderTargetView(target_rtv, black, 0, nullptr);
        draw_output(list,target_rtv);
    }
    void copy_texture(Texture& to,Texture& from) {
        transition(from,D3D12_RESOURCE_STATE_COPY_SOURCE);transition(to,D3D12_RESOURCE_STATE_COPY_DEST);
        cmd()->CopyResource(to.resource.Get(),from.resource.Get());
    }
    // ---------------------------------------------------------------- S5B-P2 interpolation
    void wait_until(double target) {
        for(;;) {
            const double left=target-now_ms();
            if(left<=0)return;
            if(left>1.2 && pace_timer) {
                LARGE_INTEGER due;due.QuadPart=-LONGLONG((left-1.0)*10000.0);
                if(SetWaitableTimer(pace_timer,&due,0,nullptr,nullptr,FALSE)) {
                    const auto r=MsgWaitForMultipleObjectsEx(1,&pace_timer,DWORD(left)+20,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
                    if(r==WAIT_OBJECT_0+1)messages();
                    continue;
                }
            }
            YieldProcessor();
        }
    }
    // The real frame's Present is deferred so the render thread can consume the next logic frame meanwhile; it is
    // issued from record()/clear() once its pacing slot is due, or (waiting) before the next end_frame.
    struct Deferred {bool active=false;uint64_t frame{};uint32_t kind{};double render_ms{};uint8_t reason{};double t=1,target_ms=0,issue_ms=0;uint32_t trace=~0u;};
    void pace_ring_image(PaceImage& image) {
        if(image.texture.resource)return;
        image.texture=texture(width,height);device->CreateRenderTargetView(image.texture.resource.Get(),nullptr,rtv(pace_view(image)+1));
    }
    PaceImage* pace_free_image() {
        for(auto& image:pace_ring)if(!image.queued){pace_ring_image(image);return &image;}
        return nullptr;
    }
    void pace_pop() {
        pace_queue[0]->queued=false;--pace_queued;
        for(uint32_t i=0;i<pace_queued;++i)pace_queue[i]=pace_queue[i+1];
    }
    void pace_drop_all() {while(pace_queued){pace_pop();pace.slot_lost();}}
    // Presents the images that are due. In a window nothing here blocks: one Present is in flight at most, and an image
    // whose refresh has gone gives way to the next one rather than being shown late.
    void flush_time(bool wait_slot) {
        while(pace_queued) {
            auto& image=*pace_queue[0];
            const bool shown=swapchain && pending_width && pending_height && !closing;
            // Leaving this path, or nothing to show it on. Windowless tests keep every image.
            if(swapchain && (wait_slot || !shown)){if(auto* i=trace_image(image.trace))i->where=8;pace_pop();pace.slot_lost();continue;}
            if(now_ms()<image.issue_ms) {
                if(!wait_slot)return;
                wait_until(image.issue_ms);
            }
            if(image_turn(now_ms()/1000,image.issue_ms/1000,image.target_ms/1000,pace_queued>1?pace_queue[1]->issue_ms/1000:-1)==ImageTurn::drop){if(auto* i=trace_image(image.trace))i->where=9;pace_pop();pace.slot_lost();continue;}
            if(swapchain && latency && !pace_token_held) {
                if(WaitForSingleObject(latency,0)!=WAIT_OBJECT_0) {
                    // A swapchain that never answers must still reach the 10 s failure of wait().
                    if(pace_last_present>=0 && now_ms()-pace_last_present>2000)wait(latency);
                    else return;
                }
                pace_token_held=true;
            }
            if(pace_flip_pending())return;
            pace_show(image);
        }
    }
    // The credit comes back when a Present leaves for the display, not when it is on screen. Only with direct flips does
    // the swapchain say; there a second Present behind one that missed its refresh would stay a refresh late for good, and
    // with all back buffers taken the GPU queue would stop at the next image.
    bool pace_flip_pending() {
        const uint32_t lag=pace.flip_lag();
        if(!swapchain || pace_last_present<0 || now_ms()-pace_last_present>(2.5+lag)*1000/pace.refresh_hz())return false;
        DXGI_FRAME_STATISTICS stats{};UINT last=0;
        if(FAILED(swapchain->GetFrameStatistics(&stats)) || !stats.PresentCount || FAILED(swapchain->GetLastPresentCount(&last)))return false;
        return stats.PresentCount+lag<last;
    }
    void pace_wait_fence(uint64_t value) {
        const double began=now_ms();
        while(fence->GetCompletedValue()<value) {
            if(now_ms()-began>2000){wait_fence(value);return;} // wait() knows what a dead device looks like
            check(fence->SetEventOnCompletion(value,fence_event));
            // The event may be left over from a smaller value: only the fence itself says.
            if(WaitForSingleObject(fence_event,1)!=WAIT_OBJECT_0)flush_deferred(false);
        }
    }
    void pace_show(PaceImage& image) {
        auto& a=acquire_aux();rec=a.list.Get();
        auto& back=output[swapchain?swapchain->GetCurrentBackBufferIndex():0];
        pace_quiet[0]=&back;pace_quiet[1]=&image.texture;
        copy_texture(back,image.texture);
        transition(back,swapchain?D3D12_RESOURCE_STATE_PRESENT:D3D12_RESOURCE_STATE_RENDER_TARGET);
        pace_quiet[0]=pace_quiet[1]=nullptr;
        rec=nullptr;check(a.list->Close());a.fence=execute({a.list.Get()});
        Deferred d{true,image.frame,image.kind,image.render_ms,image.reason,image.t,image.target_ms,image.issue_ms,image.trace};
        if(auto* i=trace_image(d.trace)){i->where=1;i->flush=now_ms();i->fence=next_fence;}
        pace_pop();present_time(d);++pace_shown;
    }
    void present_time(const Deferred& d) {
        double at=now_ms();const double ready=at;
        wait_until(d.issue_ms);
        const double target=d.target_ms/1000;
        if(swapchain && pending_width && pending_height && !closing) {
            if(auto* i=trace_image(d.trace))i->call=now_ms();
            const auto result=swapchain->Present(present_sync(),present_flags());
            UINT sent=0;
            if(SUCCEEDED(swapchain->GetLastPresentCount(&sent)))pace_sent[sent%pace_sent.size()]={sent,target};
            if(auto* i=trace_image(d.trace)){i->ret=now_ms();i->count=sent;}
            check(result);occluded=result==DXGI_STATUS_OCCLUDED;pace_token_held=false;
            at=now_ms();
            if(result==S_OK)note_present(d.frame,d.t,pace.shown(target,at/1000));
            if(pace_last_present>=0)pace.present_interval((at-pace_last_present)/1000);
            pace_last_present=at;
        } else {
            at=now_ms();
            if(!swapchain)note_present(d.frame,d.t,pace.shown(target,at/1000));
        }
        pace.presented(target,at/1000);
        if(present_log)presents.push_back({d.frame,d.kind,at,d.render_ms,d.reason,ready,d.target_ms,frame_arrival,d.t});
        title_frame();
    }
    void pace_enqueue(PaceImage& image,uint64_t frame,uint32_t kind,double render_ms,uint8_t reason,const PacingDriver::Slot& slot) {
        image.frame=frame;image.kind=kind;image.render_ms=render_ms;image.reason=reason;image.t=slot.t;image.target_ms=slot.target*1000;image.issue_ms=pace.issue(slot.target)*1000;image.queued=true;image.trace=~0u;
        pace_queue[pace_queued++]=&image;
        if(!trace_path.empty() && trace_images.size()<trace_images.capacity()){TraceImage i;i.frame=frame;i.k=kind;i.t=slot.t;i.target=slot.target*1000;i.issue=image.issue_ms;i.re=now_ms();i.rb=i.re-render_ms;image.trace=uint32_t(trace_images.size());trace_images.push_back(i);}
    }
    void flush_deferred(bool wait_slot) {
        if(pacing){pace_sample_clock(now_ms()/1000);flush_time(wait_slot);}
    }
    void present_image(uint64_t frame,uint32_t kind,double render_ms,uint8_t reason) {
        double at=now_ms();const double ready=at;
        if(swapchain && pending_width && pending_height && !closing) {
            const auto result=swapchain->Present(options.vsync ? 1 : 0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
            check(result); occluded = result == DXGI_STATUS_OCCLUDED;
            at=now_ms();
            if(!trace_path.empty() && trace_images.size()<trace_images.capacity()){TraceImage i;i.frame=frame;i.k=kind;i.t=kind>0 && kind<100?double(kind)/double(interp_n):1.0;i.target=i.issue=i.call=ready;i.ret=at;i.where=1;UINT n=0;swapchain->GetLastPresentCount(&n);i.count=n;trace_images.push_back(i);}
            if(result==S_OK)note_present(frame,kind>0 && kind<100?double(kind)/double(interp_n):1.0);
        }
        if(present_log)presents.push_back({frame,kind,at,render_ms,reason,ready,ready,frame_arrival});
        title_frame();
    }
    void pace_collect_cost(Aux& a) {
        if(!a.cost_pending)return;
        void* bytes;D3D12_RANGE read{0,16};check(a.timestamps->Map(0,&read,&bytes));
        uint64_t ticks[2];std::memcpy(ticks,bytes,sizeof(ticks));D3D12_RANGE empty{};a.timestamps->Unmap(0,&empty);
        const double seconds=double(ticks[1]-ticks[0])/frequency;
        pace.blend_cost(seconds);
        if(a.cost_racing){pace_blend_seconds+=seconds;++pace_blend_samples;}
        a.cost_pending=false;
    }
    // Small pool of command lists outside the frame-batch ring (fix-ups, tails, blits).
    Aux& acquire_aux() {
        const auto done=fence->GetCompletedValue();
        Aux* pick=nullptr;
        for(auto& a:aux)if(a->fence<=done){pick=a.get();break;}
        if(!pick && aux.size()<16) {
            auto a=std::make_unique<Aux>();
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&a->allocator)));
            check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,a->allocator.Get(),nullptr,IID_PPV_ARGS(&a->list)));
            check(a->list->Close());aux.push_back(std::move(a));pick=aux.back().get();
        }
        if(!pick){pick=aux.front().get();for(auto& a:aux)if(a->fence<pick->fence)pick=a.get();wait_fence(pick->fence);}
        pace_collect_cost(*pick);
        check(pick->allocator->Reset());check(pick->list->Reset(pick->allocator.Get(),nullptr));pick->fence=UINT64_MAX;
        return *pick;
    }
    uint64_t execute(std::initializer_list<ID3D12CommandList*> lists) {
        std::vector<ID3D12CommandList*> v(lists);queue->ExecuteCommandLists(UINT(v.size()),v.data());
        check(queue->Signal(fence.Get(),++next_fence));return next_fence;
    }
    // Barrier fix-ups around a re-execution of `recorded`: before, every resource goes to the state it had when the
    // recorded list started; after, from the state that list leaves to what the CPU-side tracking now believes.
    void fixups(ID3D12GraphicsCommandList* list,bool after) {
        const auto* first=states.segment(recorded.segment);if(!first)return;
        std::unordered_map<ID3D12Resource*,D3D12_RESOURCE_STATES> start=first->first;
        for(uint64_t id=recorded.segment+1;const auto* s=states.segment(id);++id)for(auto& [r,state]:s->first)start.try_emplace(r,state);
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        for(auto& [r,state]:start) {
            const auto now=states.current.find(r);if(now==states.current.end())continue;
            D3D12_RESOURCE_STATES from=now->second,to=state;
            if(after){const auto l=first->last.find(r);from=l==first->last.end()?state:l->second;to=now->second;}
            if(from==to)continue;
            D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};barriers.push_back(b);
        }
        if(!barriers.empty())list->ResourceBarrier(UINT(barriers.size()),barriers.data());
    }
    void blit_present_list(ID3D12GraphicsCommandList* list,uint64_t dump_id,bool dump_native,bool dump_output,uint64_t* dump_fence_slot) {
        rec=list;
        if(dump_native)aux_dumps.push_back({0,dump_id,true,copy(color)});
        const unsigned index=pace_target?pace_view(*pace_target):swapchain?swapchain->GetCurrentBackBufferIndex():0;auto& target=pace_target?pace_target->texture:output[index];
        blit_to(target,index);
        if(dump_output)aux_dumps.push_back({0,dump_id,false,copy(target)});
        screenshot_copy(list,target,fence.Get(),next_fence+1);
        // Host overlay (achievements, boot panel) after the dump copy, as in the normal present.
        if(host_overlay && host_overlay->prepare(width,height)) {
            transition(target,D3D12_RESOURCE_STATE_RENDER_TARGET);
            host_overlay->draw(list,rtv(index+1),fence->GetCompletedValue(),next_fence+1);
        }
        transition(target, pace_target ? D3D12_RESOURCE_STATE_COPY_SOURCE : swapchain ? D3D12_RESOURCE_STATE_PRESENT : D3D12_RESOURCE_STATE_RENDER_TARGET);
        transition(color, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rec=nullptr;(void)dump_fence_slot;
    }
    void end_frame_interp(uint64_t frame,uint32_t shown_w,uint32_t shown_h,bool dump);
    void time_images(uint64_t frame,interp::Reason reason,const interp::Frame* fa,const interp::Frame& fb,bool dump,InterpLog& log);
};
// The images of a logic step are rendered in one go, into pace_ring, and leave it when their refresh
// comes: the render thread is back for the next logic frame even while the last of them is still to be shown.
void Device::Impl::time_images(uint64_t frame,interp::Reason reason,const interp::Frame* fa,const interp::Frame& fb,bool dump,InterpLog& log) {
    if(fence->GetCompletedValue()>=next_fence)pace.gpu_idle(now_ms()/1000);
    const auto plan=pace.plan(now_ms()/1000,reason==interp::Reason::blend,reason!=interp::Reason::not_racing);
    auto& trace=trace_step(frame,0,frame_arrival);trace.plan=plan.count;trace.reason=uint32_t(reason);trace.track=now_ms()-frame_arrival;trace.fence=next_fence;
    bool color_is_real=true,real_shown=false,have_ctx=false;uint32_t k=0;interp::FrameCtx ctx;
    for(uint32_t i=0;i<plan.count;++i) {
        auto slot=plan.slots[i];
        flush_deferred(false);
        if(!pace.admit(slot,now_ms()/1000,k>0 || !track_patched))continue;
        auto* image=pace_free_image();
        if(!image){pace.slot_lost();continue;}
        const auto start=Clock::now();
        if(slot.real) {
            auto& real=acquire_aux();rec=real.list.Get();
            if(!color_is_real)copy_texture(color,held);
            color_is_real=true;rec=nullptr;
            pace_target=image;pace_quiet[0]=&image->texture;
            blit_present_list(real.list.Get(),frame,false,dump,nullptr);
            pace_target=nullptr;pace_quiet[0]=nullptr;
            check(real.list->Close());real.fence=execute({real.list.Get()});
            for(auto& d:aux_dumps)if(!d.fence)d.fence=real.fence;
            pace.real_queued(slot);real_shown=true;
            pace_enqueue(*image,frame,0,elapsed(start),uint8_t(reason),slot);
            break;
        }
        const double trace_t1=now_ms();
        pace_wait_fence(recorded.last_use);   // N's constants are no longer read
        trace.fwait+=now_ms()-trace_t1;
        if(fence->GetCompletedValue()>=next_fence)pace.gpu_idle(now_ms()/1000);
        if(!pace.admit(slot,now_ms()/1000,k>0 || !track_patched))continue;
        ++k;
        auto& a=acquire_aux();auto& b=acquire_aux();
        if(!b.queries) {
            D3D12_QUERY_HEAP_DESC query{};query.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;query.Count=2;
            check(device->CreateQueryHeap(&query,IID_PPV_ARGS(&b.queries)));b.timestamps=buffer(16);
        }
        a.list->EndQuery(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        // patch_constants writes absolutes from the CPU snapshots of N and N+1: no order or history between ratios.
        if(k>1 || !track_patched || track_patched_t!=slot.t) {
            const auto tp=Clock::now();
            if(!have_ctx){ctx=interp::context(*tracker,*fa,fb,fb.pair_from_prev);have_ctx=true;}
            interp::patch_constants(*tracker,*fa,fb,fb.pair_from_prev,ctx,slot.t,interp_mask,recorded.constants,4);
            pace.patch_cost(elapsed(tp)/1000);
            if(k==1 && track_patched)++pace_repatches;
        } else ++pace_prepatched;
        if(!pace.admit(slot,now_ms()/1000,false)){check(a.list->Close());check(b.list->Close());a.fence=b.fence=0;continue;}
        fixups(a.list.Get(),false);
        rec=b.list.Get();fixups(rec,true);rec=nullptr;
        // Dump ids keep two bits for the image; the first three of a frame are plenty.
        pace_target=image;pace_quiet[0]=&image->texture;
        blit_present_list(b.list.Get(),interp_dump_id(frame,k&3),dump && k<=3,false,nullptr);
        pace_target=nullptr;pace_quiet[0]=nullptr;
        b.list->EndQuery(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
        b.list->ResolveQueryData(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,b.timestamps.Get(),0);
        check(a.list->Close());check(b.list->Close());
        const auto r=execute({a.list.Get(),recorded.batch->list.Get(),b.list.Get()});
        a.fence=b.fence=r;recorded.last_use=r;recorded.batch->fence=std::max(recorded.batch->fence,r);
        b.cost_pending=true;b.cost_racing=racing_reported && frame_racing() && race_running;
        for(auto& d:aux_dumps)if(!d.fence)d.fence=r;
        color_is_real=false;pace.started(slot,now_ms()/1000);
        const double rms=elapsed(start);++log.frames;log.ms+=rms;++prof.blends;
        pace_enqueue(*image,frame,k,rms,uint8_t(reason),slot);
    }
    // The real image of a step without a slot near t=1 is never shown, but the next frame still starts from it.
    if(!real_shown && (dump || !color_is_real)) {
        auto& tail=acquire_aux();rec=tail.list.Get();
        if(!color_is_real)copy_texture(color,held);
        transition(color,D3D12_RESOURCE_STATE_RENDER_TARGET);rec=nullptr;
        if(dump)blit_present_list(tail.list.Get(),frame,false,true,nullptr);
        check(tail.list->Close());tail.fence=execute({tail.list.Get()});
        for(auto& d:aux_dumps)if(!d.fence)d.fence=tail.fence;
    }
    flush_deferred(false);
    trace.done=now_ms();
}
void Device::Impl::end_frame_interp(uint64_t frame,uint32_t shown_w,uint32_t shown_h,bool dump) {
    const double arrival=now_ms();
    const double first_t=pacing?pace.first_blend(arrival/1000):-1;
    track_end_push(frame,interp_enabled && (!pacing || first_t>=0),false,first_t); // the worker summarises N+1 (and patches k=1) while the lists are closed
    // Time pacing: the images of the step before may be for well after this arrival. They wait; this frame's list does not.
    flush_deferred(!pacing);frame_arrival=arrival;
    // 1. Real frame N+1: close and execute its render list (kept for re-execution at the next frame), then a tail list
    //    that keeps the native image and resolves the frame timestamps.
    sync_output();
    if(tap)tap->end({frame,shown_w,shown_h,0,width,height,0});
    begin();auto start=Clock::now();
    const auto hold_decision=hold_decide(frame);
    shown_width=shown_w;shown_height=shown_h;
    auto& batch=*current;batch.timing.frame=frame;
    const uint64_t segment=frame_segment,key=frame_key;const bool dirty=frame_dirty;
    if(raw){raw->flush_native();raw->finish_textures();raw->timing(batch.timing);} // CORE_MSAA: inside the list that blends re-execute
    auto constants=raw?raw->take_draw_constants():std::vector<DrawConstants>{};
    check(batch.list->Close());
    const uint64_t render_fence=execute({batch.list.Get()});
    states.open(); // later transitions (tail, blits, the next frame) go to newer segments
    auto& tail=acquire_aux();rec=tail.list.Get();
    const uint64_t held_frame=hold_apply(hold_decision,shown_w,shown_h);
    batch.timing.present_held=held_frame;
    if(dump)aux_dumps.push_back({0,frame,true,copy(color)});
    const auto desc=color.resource->GetDesc();
    if(!held.resource || held.resource->GetDesc().Width!=desc.Width || held.resource->GetDesc().Height!=desc.Height)held=texture(uint32_t(desc.Width),desc.Height);
    copy_texture(held,color);transition(color,D3D12_RESOURCE_STATE_RENDER_TARGET);
    rec->EndQuery(batch.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
    rec->ResolveQueryData(batch.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,batch.timestamps.Get(),0);
    rec=nullptr;check(tail.list->Close());
    tail.fence=execute({tail.list.Get()});
    if(pacing)pace.real_submitted(now_ms()/1000);
    for(auto& d:aux_dumps)if(!d.fence)d.fence=tail.fence;
    batch.fence=tail.fence;batch.submitted=Clock::now();pending.push_back(&batch);current=nullptr;slot=(slot+1)%2;
    batch.timing.render_ms+=elapsed(start);
    phases.timing(batch.timing);if(phases.enabled)finish_phases(batch.timing);
    if(tap)tap->finish(frame);
    // 2. Tracking of N+1 ran on the worker while it was recorded; wait for its summary and pairing.
    const auto t_track=Clock::now();
    track_end_wait(frame);
    const double track_ms=elapsed(t_track);prof.track+=track_ms;++prof.frames;prof.close+=elapsed(start);
    const auto& fb=*tracker->latest();const auto* fa=tracker->before(fb);
    interp::Reason reason=interp::Reason::no_previous;
    const bool previous_ok=recorded.ok && fa && fa->id==recorded.frame && fa->id+1==fb.id;
    if(previous_ok && !held_frame)reason=interp::decide_live(fa->summary,fb.summary,recorded.racing,frame_racing(),interp_menus,interp_fallback,recorded.paused || race_paused);
    InterpLog log;log.ms=track_ms;
    bool color_is_real=true;
    if(pacing)time_images(frame,reason,fa,fb,dump,log);
    // 3. Deterministic replay: images at fixed ratios. Patch N's constant buffers in place and re-execute N's render list.
    else for(uint32_t k=1;k<interp_n;++k) {
        start=Clock::now();
        const bool blend=reason==interp::Reason::blend;
        auto& a=acquire_aux();auto& b=acquire_aux();
        if(blend) {
            const auto tw=Clock::now();wait_fence(recorded.last_use);prof.wait+=elapsed(tw);   // N's constants are no longer read
            const auto tp=Clock::now();
            if(k>1 || !track_patched) { // k=1 is usually patched by the tracking worker already
                const auto ctx=interp::context(*tracker,*fa,fb,fb.pair_from_prev);
                interp::patch_constants(*tracker,*fa,fb,fb.pair_from_prev,ctx,double(k)/double(interp_n),interp_mask,recorded.constants,4);
            }
            prof.patch+=elapsed(tp);const auto tf=Clock::now();
            fixups(a.list.Get(),false);
            rec=b.list.Get();fixups(rec,true);rec=nullptr;
            blit_present_list(b.list.Get(),interp_dump_id(frame,k),dump,false,nullptr);
            check(a.list->Close());check(b.list->Close());prof.fix+=elapsed(tf);
            const auto ts=Clock::now();
            const auto r=execute({a.list.Get(),recorded.batch->list.Get(),b.list.Get()});
            a.fence=b.fence=r;recorded.last_use=r;recorded.batch->fence=std::max(recorded.batch->fence,r);
            for(auto& d:aux_dumps)if(!d.fence)d.fence=r;
            prof.submit+=elapsed(ts);color_is_real=false;
        } else {
            rec=b.list.Get();if(!color_is_real){copy_texture(color,held);color_is_real=true;}rec=nullptr;
            blit_present_list(b.list.Get(),0,false,false,nullptr);
            check(a.list->Close());check(b.list->Close());
            a.fence=b.fence=execute({b.list.Get()});
        }
        const double rms=elapsed(start);
        if(blend){++log.frames;log.ms+=rms;++prof.blends;}else ++log.fallbacks;
        present_image(frame,blend?k:100+k,rms,uint8_t(reason));
        if(prof.enabled && prof.blends>=300) {
            core::diagnostic_log("LIVE interp_profile blends=%llu per_blend_ms wait=%.3f patch=%.3f fixups=%.3f submit=%.3f | per_frame_ms track_wait=%.3f end_frame=%.3f\n",
                prof.blends,prof.wait/double(prof.blends),prof.patch/double(prof.blends),prof.fix/double(prof.blends),prof.submit/double(prof.blends),
                prof.track/double(std::max<uint64_t>(1,prof.frames)),prof.close/double(std::max<uint64_t>(1,prof.frames)));
            const bool on=prof.enabled;prof={};prof.enabled=on;
        }
    }
    // 4. The real frame N+1.
    if(!pacing) {
    start=Clock::now();
    auto& real=acquire_aux();rec=real.list.Get();
    if(!color_is_real)copy_texture(color,held);
    rec=nullptr;
    blit_present_list(real.list.Get(),frame,false,dump,nullptr);
    check(real.list->Close());real.fence=execute({real.list.Get()});
    for(auto& d:aux_dumps)if(!d.fence)d.fence=real.fence;
    present_image(frame,0,elapsed(start),uint8_t(reason));
    }
    note_first_image(frame,held_frame);
    // 5. N is finished: its guard ends with its last re-execution. N+1 becomes the recorded frame.
    if(recorded.key)for(auto& g:guards)if(g.key==recorded.key && !g.done)g.done=std::max(recorded.last_use,uint64_t(1));
    recorded={};
    recorded.key=key;recorded.frame=frame;recorded.racing=frame_racing();recorded.paused=race_paused;recorded.segment=segment;recorded.last_use=render_fence;recorded.batch=&batch;
    recorded.ok=!held_frame && !dirty && raw && constants.size()==fb.draws.size();
    if(recorded.ok){recorded.constants.reserve(constants.size());for(auto& c:constants)recorded.constants.push_back({c.vs,c.ps});}
    else if(!held_frame && !dirty && fb.draws.size()!=constants.size())core::diagnostic_log("LIVE interp_draw_mismatch frame=%llu tracked=%zu recorded=%zu\n",frame,fb.draws.size(),constants.size());
    states.prune(segment);
    interp_log[frame]=log;
}
Device::Device(const Options& options) : impl_(std::make_unique<Impl>(options)) { impl_->initialize(); }
Device::~Device() = default;
const Options& Device::options() const {return impl_->options;}
void Device::pso_phase(uint32_t id,bool record_phase) {
    auto& p=*impl_;p.assert_owner();pso_phase_mask(id);
    if(!p.raw) {
        p.raw=std::make_unique<RawDraw>(p.device.Get(),p.options,
            NativeTarget{p.color.resource.Get(),&p.color.state,p.rtv(0)},NativeTarget{p.depth.resource.Get(),&p.depth.state,p.dsv->GetCPUDescriptorHandleForHeapStart()},p.phases,p.adapter,p.photo.get());
        p.raw->guest_size(p.guest_width,p.guest_height);
        if(p.current)p.raw->begin(p.current->list.Get(),p.slot,p.fence->GetCompletedValue(),p.next_fence+1,[&p](uint64_t value){p.wait_fence(value);});
    }
    p.raw->pso_phase(id);if(record_phase)p.raw->pso_record_phase(id);
    p.pso_loading=id!=0 && bool(pso1_config()&pso1_gate);
}
void Device::pso_record_phase(uint32_t id) {impl_->assert_owner();if(impl_->raw)impl_->raw->pso_record_phase(id);}
void Device::pso_calib(uint32_t id) {impl_->assert_owner();if(impl_->raw)impl_->raw->pso_calib(id);}
void Device::pso_gpnext(uint32_t id) {impl_->assert_owner();if(impl_->raw)impl_->raw->pso_gpnext(id);}
std::optional<PsoGateStatus> Device::pso_status() {
    impl_->assert_owner();return impl_->raw?impl_->raw->pso_status():std::optional<PsoGateStatus>{};
}
void Device::pso_loadgate_end(double ms) {
    auto& p=*impl_;p.assert_owner();if(p.raw)p.raw->pso_loadgate_end(ms);p.pso_loading=false;
}
void Device::pso_gate(const std::function<void(PsoGateStatus,double)>& progress) {
    auto& p=*impl_;p.assert_owner();if(!p.raw)return;
    p.raw->pso_gate([&](PsoGateStatus status,double ms) {
        // Short waits (PSOs already warm) must not flash the overlay: paint only once the gate has waited 150 ms.
        p.messages();if(ms>=150)p.paint_preparation(status.total-status.pending-status.failed,status.total,false,true);
        if(progress)progress(status,ms);return !p.closing;
    });
    p.wait_loading();p.pso_loading=false;
}
void Device::prepare(const std::function<void(size_t,size_t,double)>& progress) {
    auto& p=*impl_;p.assert_owner();
    if(!(l4b_flags(pso_env("CORE_LIVE_L4B","all"))&l4b_boot))return;
    p.messages();
    if(p.closing)return;
    p.paint_preparation(0,0);if(p.closing)return;
    if(!p.raw)p.raw=std::make_unique<RawDraw>(p.device.Get(),p.options,
        NativeTarget{p.color.resource.Get(),&p.color.state,p.rtv(0)},NativeTarget{p.depth.resource.Get(),&p.depth.state,p.dsv->GetCPUDescriptorHandleForHeapStart()},p.phases,p.adapter,p.photo.get());
    p.raw->guest_size(p.guest_width,p.guest_height);
    std::wstring title=p.title_notice.normal;
    if(p.window && title.empty()){title.resize(GetWindowTextLengthW(p.window)+1);const auto n=GetWindowTextW(p.window,title.data(),int(title.size()));title.resize(n);}
    Clock::time_point title_update{};bool title_closing=false;
    try {
        p.raw->prepare([&](size_t done,size_t total,double seconds) {
            p.messages();
            p.paint_preparation(done,total);
            if(p.boot_text_screen && p.window && !p.options.warp && !p.options.deterministic && (Clock::now()>=title_update || p.closing!=title_closing)) {
                const auto preparing=std::wstring(p.closing?L"SFR Core \u2014 cancelling ":L"SFR Core \u2014 preparing shaders ")+std::to_wstring(done)+L"/"+std::to_wstring(total)+L" ("+std::to_wstring(uint64_t(seconds))+L" s)";
                p.normal_title(preparing);
                title_update=Clock::now()+std::chrono::milliseconds(100);title_closing=p.closing;
            }
            if(progress)progress(done,total,seconds);return !p.closing;
        });
    }catch(...){if(p.window)p.normal_title(title);throw;}
    p.paint_preparation(0,0,true);
    if(p.window)p.normal_title(title);
}
void Device::record(const RecordedBatch& batch,bool photo_paused) {
    auto& p=*impl_;p.assert_owner();
    if(p.photo && p.photo_boundary) {
        p.photo_boundary=false;
        const auto frame=photo::mode.frame();
        if(frame.active && !p.photo->manual)p.photo->index=p.photo->wanted=0;
        p.photo->camera(frame.active,frame.active?photo::offset(frame.camera.v,frame.camera.fov):photo::Offset{});
        if(frame.active && frame.camera_index>=0)core::diagnostic_log("LIVE photo_mode camera index=%d\n",frame.camera_index);
        if(frame.active)p.gfx_create();
        photo::mode.projection(p.photo->projection.fov());
        if(p.gfx) {
            for(unsigned i=0;i<frame.changes.size();++i)for(int steps=frame.changes[i];steps;steps+=steps>0?-1:1) {
                p.gfx->wanted=gfx_next(p.gfx->wanted,photo::menu_options[i],p.options.msaa_supported,steps>0?1:-1);p.gfx_work=true;
            }
            photo::mode.graphics(p.gfx->values,p.gfx->wanted,p.gfx->waiting!=0);
        }
        p.mouse_update();
        if(frame.screenshot)p.screenshot_request();
        if(p.photo->audit) {
            const auto offset=frame.active?p.photo->current:p.photo->index?p.photo->offsets[p.photo->index-1]:photo::Offset{};
            p.photo->audit->sampler.begin(frame.active || (photo_paused && p.photo->index),offset.unchanged(),offset.forward,photo::seconds());
        }
    }
    if(p.photo)p.photo->pause(photo_paused || p.photo->manual);
    p.consume(batch,true);
}
void Device::messages() { impl_->messages(); }
void Device::gfx_press(GfxOption option) {impl_->assert_owner();impl_->gfx_press(option);}
void Device::record_stats(const Recording& stats) {
    auto& p=*impl_;p.assert_owner();p.begin();p.current->timing.recording=stats;p.current->timing.record_ms=stats.record_ms;
}
bool Device::closed() const { impl_->assert_owner(); return impl_->closing; }
bool Device::can_repeat() const {
    const auto& p = *impl_; p.assert_owner();
    // Interpolation paces its own presents; repeats would break the even spacing.
    return !p.current && !p.occluded && p.pending_width && p.pending_height && !p.tracker;
}
void Device::resize(uint32_t width, uint32_t height) {
    impl_->assert_owner();
    if (!width || !height || width > 8192 || height > 8192) throw std::runtime_error("invalid live guest dimensions");
    impl_->guest_width = width; impl_->guest_height = height;
    if(impl_->raw)impl_->raw->guest_size(width,height);
    if(impl_->tap)impl_->tap->resize(width,height);
    if(impl_->tracker){Impl::TrackJob job;job.kind=1;impl_->track_push(std::move(job));}
}
uint32_t Device::interp_mode() const {return impl_->interp_n;}
void Device::interp_enable(bool enabled) {impl_->assert_owner();impl_->interp_enabled=enabled;}
void Device::frame_racing(bool racing,bool running,bool paused) {
    auto& p=*impl_;
    if(p.pacing && p.interp_enabled && paused!=p.race_paused)p.pace_drop_all(); // Do not present queued images from the other side of a pause edge.
    p.racing_reported=true;p.racing_now=racing;p.race_running=running;p.race_paused=paused;
}
void Device::photo_paused(bool paused) {if(impl_->photo)impl_->photo->pause(paused || impl_->photo->manual);}
bool Device::resubmitting() const {return false;} // P2 re-executes recorded GPU work; nothing is re-recorded
DWORD Device::service() {
    auto& p=*impl_;p.assert_owner();p.flush_deferred(false);
    // Time pacing may be due and still waiting for the swapchain: poll, do not spin.
    if(p.pacing)return p.pace_queued?DWORD(std::max(1.0,std::ceil(p.pace_queue[0]->issue_ms-Impl::now_ms()))):INFINITE;
    return INFINITE;
}
PacingDriver::Counters Device::pacing_counters() const {return impl_->pace.counters();}
bool Device::time_paced() const {return impl_->pacing;}
std::vector<PresentRecord> Device::take_presents() {impl_->assert_owner();return std::exchange(impl_->presents,{});}
std::deque<PacingFrame> Device::take_pacing() {impl_->assert_owner();return std::exchange(impl_->pacing_log,{});}
std::string dump_stem(uint64_t id) {
    if(id&interp_dump_bit)return "frame-"+std::to_string((id&~interp_dump_bit)>>2)+"-interp"+std::to_string(id&3);
    return "frame-"+std::to_string(id);
}
void Device::output_size(uint32_t width,uint32_t height) {
    auto& p=*impl_;p.assert_owner();require(!p.options.window,"replay output size requires offscreen device");
    require(width && height && width<=16384 && height<=16384,"invalid live replay output dimensions");
    if(width==p.width && height==p.height)return;
    p.drain();p.width=width;p.height=height;p.output[0]=p.texture(width,height);p.device->CreateRenderTargetView(p.output[0].resource.Get(),nullptr,p.rtv(1));
}
void Device::clear(const Clear& clear) {
    auto& p = *impl_; p.clear_targets(clear,true);
}
void Device::end_frame(uint64_t frame, uint32_t shown_width, uint32_t shown_height, bool dump) {
    auto& p = *impl_; p.assert_owner();
    if(p.photo)p.photo->end(frame);
    p.photo_boundary=true;
    // B5: the interpolated path hands the frame to the tracking worker first, then waits for the real frame's slot,
    // so the first blend's constants are not started a whole slot late (CORE_LIVE_INTERP_EARLY_TRACK=0: old order).
    const bool real_only=p.adapt_light;
    const bool interpolated=p.tracker && frame && p.interp_enabled && !p.pso_loading && !real_only;
    if(p.pacing && frame)p.pace_note(frame);
    if(!interpolated || !p.interp_early_track)p.flush_deferred(true);
    if(p.tracker && frame) {
        if(interpolated){p.end_frame_interp(frame,shown_width,shown_height,dump);return;}
        // Interpolation paused (real frames only, or PSO loading): the frame is submitted normally and not kept for re-execution.
        p.track_end_push(frame,false,real_only);p.track_end_wait(frame);
        if(p.recorded.key)for(auto& g:p.guards)if(g.key==p.recorded.key && !g.done)g.done=std::max(p.recorded.last_use,uint64_t(1));
        p.recorded={};if(p.raw)p.raw->take_draw_constants();p.states.prune(p.frame_segment);
    }
    p.sync_output();
    if(p.tap && frame)p.tap->end({frame,shown_width,shown_height,0,p.width,p.height,0});
    const auto acquire = Clock::now();
    const bool paced_real = p.pacing && frame; // takes the swapchain's credit right before its Present, never before its GPU work
    if (p.latency && p.pending_width && p.pending_height && !paced_real && !p.pace_token_held) {p.wait(p.latency);p.pace_token_held=p.pacing;}
    const double acquire_ms = elapsed(acquire);
    p.begin(); const auto start = Clock::now();
    if(p.raw)p.raw->flush_native(); // CORE_MSAA: everything below reads the native colour.
    PhaseScope phase(p.phases,Phase::submit);
    // Aspect policy (W1): the native image is guest_width x 720. A shown area narrower than it (the 880-wide race
    // layout, or its widened form) is stretched to the whole logical shape, as the console's display scaler does.
    // A flagged 1280/880 view in a wide buffer (menus, loading, story) is shown as a centred 16:9 screen.
    // HUD/menu placement (W3) also belongs here.
    const uint64_t held_frame = frame ? p.hold_apply(p.hold_decide(frame), shown_width, shown_height) : 0;
    if (frame && !held_frame) { p.shown_width = shown_width; p.shown_height = shown_height; }
    p.current->timing.present_held = held_frame;
    const auto view = p.output_view();
    const unsigned index = p.swapchain ? p.swapchain->GetCurrentBackBufferIndex() : 0;
    auto& output = p.output[index];
    if(dump) {
        p.current->native_dump=p.copy(p.color);
        core::diagnostic_log("LIVE dump frame=%llu native_resource=%p native_rtv=%zu sampled_resource=%p output_resource=%p backbuffer=%u shown=%g,%g\n",
            frame,static_cast<void*>(p.color.resource.Get()),p.rtv(0).ptr,static_cast<void*>(p.color.resource.Get()),static_cast<void*>(output.resource.Get()),index,view.shown[0],view.shown[1]);
    }
    p.transition(p.color, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); p.transition(output, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const float black[] = {0, 0, 0, 1}; const auto rtv = p.rtv(index + 1);
    auto* list = p.current->list.Get(); list->ClearRenderTargetView(rtv, black, 0, nullptr);
    p.draw_output(list, rtv);
    if(frame && p.pso_loading && p.window) {
        if(!p.loading_image.resource || p.loading_image.resource->GetDesc().Width!=p.width || p.loading_image.resource->GetDesc().Height!=p.height) {
            p.wait_loading();p.loading_image=p.texture(p.width,p.height);
            if(!p.loading_srv){D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=1;heap.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                check(p.device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&p.loading_srv)));}
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=DXGI_FORMAT_B8G8R8A8_UNORM;view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            p.device->CreateShaderResourceView(p.loading_image.resource.Get(),&view,p.loading_srv->GetCPUDescriptorHandleForHeapStart());
        }
        p.transition(output,D3D12_RESOURCE_STATE_COPY_SOURCE);p.transition(p.loading_image,D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyResource(p.loading_image.resource.Get(),output.resource.Get());p.transition(p.loading_image,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    if (dump) p.current->dump = p.copy(output);
    p.screenshot_copy(list,output,p.fence.Get(),p.next_fence+1);
    // Host overlay (achievements) after the dump copy: frame dumps and taps never contain it.
    if (p.host_overlay && p.host_overlay->prepare(p.width, p.height)) {
        p.transition(output, D3D12_RESOURCE_STATE_RENDER_TARGET);
        p.host_overlay->draw(list, rtv, p.fence->GetCompletedValue(), p.next_fence + 1);
    }
    p.transition(output, p.swapchain ? D3D12_RESOURCE_STATE_PRESENT : D3D12_RESOURCE_STATE_RENDER_TARGET);
    p.transition(p.color, D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto* batch = p.current; p.submit(frame);
    batch->timing.render_ms += elapsed(start);
    phase.set(Phase::none);p.phases.timing(batch->timing);
    if(p.phases.enabled) {
        finish_phases(batch->timing);
        if(frame && batch->timing.render_ms>l4_config().slow_frame_ms && slow_frame_due(++p.slow_frames))log_slow_frame(batch->timing);
    }
    batch->timing.present_ms = acquire_ms;
    if (paced_real) {
        const auto present = Clock::now();
        const auto plan = p.pace.plan(Impl::now_ms()/1000,false);
        if(plan.count) {
            const auto& slot=plan.slots[0];p.pace.real_queued(slot);
            const bool shown=p.swapchain && p.pending_width && p.pending_height && !p.closing;
            // A short wait only: a display that takes images slower than the logic makes them must not set its pace.
            if(shown && !p.pace_take_token(Impl::now_ms()+4))p.pace.slot_lost();
            else {
                // Issued at once: the swapchain holds it for its refresh. It was never going to be later than this.
                Impl::Deferred d{true,frame,0,batch->timing.render_ms,0,1,slot.target*1000,0};
                {auto& trace=p.trace_step(frame,1,Impl::now_ms());trace.plan=1;trace.fence=p.next_fence;trace.done=Impl::now_ms();}
                if(!p.trace_path.empty() && p.trace_images.size()<p.trace_images.capacity()){Impl::TraceImage i;i.frame=frame;i.t=1;i.where=2;i.target=slot.target*1000;i.fence=p.next_fence;i.flush=Impl::now_ms();d.trace=uint32_t(p.trace_images.size());p.trace_images.push_back(i);}
                p.present_time(d);
            }
        }
        batch->timing.present_ms += elapsed(present);
    }
    else if (p.swapchain && p.pending_width && p.pending_height && !p.closing) {
        const auto present = Clock::now();
        const auto result = p.swapchain->Present(p.present_sync(), p.present_flags());
        check(result); p.occluded = result == DXGI_STATUS_OCCLUDED;p.pace_token_held=false;
        batch->timing.present_ms += elapsed(present);
        if(result==S_OK)p.note_present(frame,1);
    }
    if(p.present_log && frame && !paced_real)p.presents.push_back({frame,0,Impl::now_ms(),batch->timing.render_ms,0});
    p.note_first_image(frame,held_frame);
    if(p.tap && frame)p.tap->finish(frame);
    if(frame && !paced_real)p.title_frame(); // present_time counted it, or it was not shown
}
std::vector<Timing> Device::poll() {
    auto& p=*impl_;p.collect();auto ready=std::exchange(p.ready, {});
    for(auto& t:ready)if(auto i=p.interp_log.find(t.frame);i!=p.interp_log.end()) {
        t.interp_frames=i->second.frames;t.interp_fallbacks=i->second.fallbacks;t.interp_ms=i->second.ms;p.interp_log.erase(i);
    }
    return ready;
}
HANDLE Device::completion_event() {
    auto& p = *impl_; p.assert_owner();
    if (p.pending.empty()) return nullptr;
    check(p.fence->SetEventOnCompletion(p.pending.front()->fence, p.fence_event)); return p.fence_event;
}
void Device::drain() { impl_->drain(); }
Image Device::readback(bool output) {
    auto& p = *impl_; p.begin(); if(p.raw)p.raw->flush_native(); auto data = p.copy(output ? p.output[0] : p.color);
    p.submit(0); p.drain(); return p.image(data);
}
void Device::readback_memory(uint32_t address,uint32_t length) {
    auto& p=*impl_;p.assert_owner();if(!p.raw)return;p.begin();
    const auto readback_start=Clock::now();
    PhaseScope phase(p.phases,Phase::mirror);
    if(p.tap)p.tap->memory_lock(address,length);
    p.raw->readback(address,length,[&] {
        auto& b=*p.current;
        p.raw->finish_textures();
        b.list->EndQuery(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
        b.list->ResolveQueryData(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,b.timestamps.Get(),0);
        check(b.list->Close());ID3D12CommandList* lists[]={b.list.Get()};p.queue->ExecuteCommandLists(1,lists);
        check(p.queue->Signal(p.fence.Get(),++p.next_fence));p.wait_fence(p.next_fence);
        void* data;D3D12_RANGE range{0,16};check(b.timestamps->Map(0,&range,&data));uint64_t ticks[2];std::memcpy(ticks,data,16);
        D3D12_RANGE empty{};b.timestamps->Unmap(0,&empty);b.timing.gpu_ms+=double(ticks[1]-ticks[0])*1000.0/p.frequency;
        check(b.allocator->Reset());check(b.list->Reset(b.allocator.Get(),nullptr));
        p.frame_dirty=true;p.raw->resume(p.raw_completed(),p.next_fence+1);b.list->EndQuery(b.queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
    });
    p.current->timing.render_ms+=elapsed(readback_start);
}
std::vector<std::pair<uint64_t, Image>> Device::take_dumps(bool native) { impl_->assert_owner(); return std::exchange(native?impl_->native_dumps:impl_->dumps, {}); }
void write_png(const std::filesystem::path& path, const Image& image) {
    if (!image.width || !image.height || image.bgra.size() != uint64_t(image.width) * image.height * 4 || image.bgra.size() > UINT_MAX)
        throw std::runtime_error("invalid PNG image");
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    struct ComScope { ~ComScope() { CoUninitialize(); } } scope;
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream; check(factory->CreateStream(&stream));
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder; check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame; ComPtr<IPropertyBag2> properties;
    check(encoder->CreateNewFrame(&frame, &properties)); check(frame->Initialize(properties.Get()));
    check(frame->SetSize(image.width, image.height));
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA; check(frame->SetPixelFormat(&format));
    if (format != GUID_WICPixelFormat32bppBGRA) throw std::runtime_error("PNG encoder rejected BGRA");
    check(frame->WritePixels(image.height, image.width * 4, UINT(image.bgra.size()), const_cast<BYTE*>(image.bgra.data())));
    check(frame->Commit()); check(encoder->Commit());
}
}
