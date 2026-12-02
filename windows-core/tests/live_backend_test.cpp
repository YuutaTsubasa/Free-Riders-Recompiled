// SPDX-License-Identifier: GPL-3.0-or-later
#include "graphics_backend.h"
#include "live/aspect.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include "live/clear_diagnostics.h"
#include "diagnostics.h"
#include "input_script.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <io.h>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
static std::string capture_output(auto action) {
    core::flush_diagnostics();
    FILE* trace=std::tmpfile(); CHECK(trace);
    const int saved=_dup(_fileno(stderr)); CHECK(saved>=0);
    CHECK(_dup2(_fileno(trace),_fileno(stderr))==0);
    action();
    core::flush_diagnostics();
    CHECK(_dup2(saved,_fileno(stderr))==0); _close(saved);
    std::rewind(trace); std::string output; char line[1024];
    while (std::fgets(line,sizeof(line),trace)) output+=line;
    std::fclose(trace);
    return output;
}
static void clear_diagnostics() {
    const auto output=capture_output([] {
        core::live::ClearDiagnostics diagnostics(2);
        core::live::Clear clear; clear.color=0xFF000000; clear.native_targets=0x31;
        diagnostics.clear(1,clear); diagnostics.clear(1,clear);
        clear.color=0xFF204080; clear.native_targets=1; clear.foreign_targets=0x36;
        diagnostics.clear(1,clear);
        CHECK(diagnostics.frame_unsupported()==3 && diagnostics.total_unsupported()==3);
        diagnostics.end_frame(1);
        CHECK(!diagnostics.frame_unsupported());
        diagnostics.end_frame(2); // Empty frames still have one compact sample.
        for (uint64_t frame=3;frame<=12;++frame) {
            diagnostics.clear(frame,clear); diagnostics.end_frame(frame,frame==10);
        }
        diagnostics.window_end(12); diagnostics.window_end(12);
        diagnostics.end_frame(13,true); diagnostics.window_end(13); // A sampled boundary never duplicates a frame.
        CHECK(diagnostics.total_unsupported()==33);
    });
    const auto occurrences=[&](const char* text) {
        size_t count=0, offset=0;
        while ((offset=output.find(text,offset))!=output.npos) { ++count; offset+=std::strlen(text); }
        return count;
    };
    CHECK(occurrences("LIVE unsupported-clear-target ")==8);
    CHECK(occurrences("LIVE_CLEAR ")==5);
    CHECK(output.find("LIVE_CLEAR frame=1 boundary=sample calls=3 unsupported_clear_targets=3 argb=[0xFF000000:nc2/fc0/nd2/fd0,0xFF204080:nc1/fc2/nd0/fd1]\n")!=output.npos);
    CHECK(output.find("LIVE_CLEAR frame=2 boundary=sample calls=0 unsupported_clear_targets=0 argb=[]\n")!=output.npos);
    CHECK(output.find("LIVE_CLEAR frame=10 boundary=begin calls=1 unsupported_clear_targets=3 argb=[0xFF204080:nc1/fc2/nd0/fd1]\n")!=output.npos);
    CHECK(output.find("LIVE_CLEAR frame=12 boundary=end calls=1 unsupported_clear_targets=3")!=output.npos);
    CHECK(capture_output([] { core::live::ClearDiagnostics no_samples(0); no_samples.end_frame(1); }).empty());
}
static void pump_fixture() {
    _putenv_s("CORE_RENDER_SCALE","2x1");_putenv_s("CORE_WINDOW_MODE","windowed");
    _putenv_s("CORE_VSYNC","0");_putenv_s("CORE_PACING_HZ","0");_putenv_s("CORE_LIVE_CLEAR_FRAMES","0");
    _putenv_s("CORE_FRAME_DUMP","");_putenv_s("CORE_LIVE_TAP","");_putenv_s("CORE_FRAME_LOG","");
    auto backend=core::make_graphics_backend("warp");backend->create(1280,720);
    const auto window=static_cast<HWND>(core::input_window.load());CHECK(window && IsWindow(window));
    const auto until=[](auto predicate) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(!predicate()){CHECK(std::chrono::steady_clock::now()<deadline);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    };
    CHECK(PostMessageW(window,WM_SYSKEYDOWN,VK_RETURN,LPARAM(1)<<29));
    until([&]{return (GetWindowLongPtrW(window,GWL_STYLE)&WS_POPUP)!=0;});
    CHECK(PostMessageW(window,WM_SYSKEYDOWN,VK_RETURN,LPARAM(1)<<29));
    until([&]{return (GetWindowLongPtrW(window,GWL_STYLE)&WS_OVERLAPPEDWINDOW)!=0;});
    core::live::Clear clear;clear.flags=1;clear.color=0xFF123456;clear.clip={0,0,1280,720};
    for(unsigned frame=0;frame<3;++frame){for(unsigned command=0;command<256;++command)backend->clear(clear);backend->present();}
    CHECK(PostMessageW(window,WM_SIZE,SIZE_RESTORED,MAKELPARAM(640,360)));
    backend->clear(clear);backend->present();backend->present();
    CHECK(PostMessageW(window,WM_CLOSE,0,0));until([&]{return !IsWindow(window);});
    CHECK(!core::input_window.load());bool closed=false;
    try{backend->present();}catch(const std::runtime_error& e){closed=std::string_view(e.what())=="window-closed";}CHECK(closed);
}
// Race frame skipping through the real backend and render thread (WARP): undrawn updates leave gaps in the frame
// numbers, their batches travel with the next drawn frame, nothing deadlocks, one frames.csv row per update.
static void race_skip_fixture(const char* interp) {
    const auto log=std::filesystem::temp_directory_path()/("race-skip-"+std::to_string(GetCurrentProcessId())+".csv");
    _putenv_s("CORE_RENDER_SCALE","1x1");_putenv_s("CORE_WINDOW_MODE","windowed");_putenv_s("CORE_WINDOW_SIZE","320x180");
    _putenv_s("CORE_VSYNC","0");_putenv_s("CORE_LIVE_CLEAR_FRAMES","0");_putenv_s("CORE_FRAME_DUMP","");_putenv_s("CORE_LIVE_TAP","");
    _putenv_s("CORE_LIVE_PSO1","none");_putenv_s("CORE_LIVE_L4B","none");_putenv_s("CORE_PSO_LIBRARY","off");_putenv_s("CORE_PSO_MANIFEST_SHIPPED","off");
    _putenv_s("CORE_RACE_FRAMESKIP","on");_putenv_s("CORE_LIVE_INTERP",interp);_putenv_s("CORE_FRAME_LOG",log.string().c_str());
    unsigned drawn=0,undrawn=0,menu_skips=0;
    const auto output=capture_output([&] {
        auto backend=core::make_graphics_backend("warp");backend->create(1280,720);
        core::live::Clear clear;clear.flags=1;clear.color=0xFF123456;clear.clip={0,0,1280,720};
        struct Life {uint32_t address,length;uint64_t generation;} life{0xE0001000,4096,1};
        const core::capture::Command command{core::capture::Op::lifetime,0,uint32_t(sizeof(life)),0,0};
        for(unsigned frame=0;frame<240;++frame) {
            const bool skip=backend->race_skip_next();const bool race=frame>=20 && frame<200;
            if(skip){CHECK(race || frame==200);++undrawn;}
            else {for(unsigned i=0;i<8;++i)backend->clear(clear);++drawn;Sleep(30);}
            if(!race && frame!=200)menu_skips+=skip;
            backend->record(std::span(&command,1),std::as_bytes(std::span(&life,1)));
            backend->frame_racing(frame>=10 && frame<210,race);backend->present();
        }
        backend->freeze_statistics();backend->report();
    });
    CHECK(undrawn>30 && drawn>30 && !menu_skips);
    CHECK(output.find("LIVE race_skip enabled=1")!=output.npos && output.find("LIVE race_skip total=")!=output.npos);
    // Per-refresh pacing has no real-only mode to fall back to; a slow race shows as skipped slots, never a stall.
    if(std::string_view(interp)=="on")CHECK(output.find("LIVE pacing summary")!=output.npos);
    std::ifstream csv(log);std::string line;CHECK(std::getline(csv,line));
    const auto column=[](const std::string& row,const std::string& name){
        size_t at=0;for(size_t i=0,next;;++i,at=next+1){next=row.find(',',at);if(row.substr(at,next==row.npos?next:next-at)==name)return i;if(next==row.npos)return size_t(-1);}
    };
    const auto skipped_at=column(line,"race_skipped"),submitted_at=column(line,"draws_submitted");CHECK(skipped_at!=size_t(-1));
    const auto field=[](const std::string& row,size_t index){size_t at=0;for(size_t i=0;i<index;++i)at=row.find(',',at)+1;return row.substr(at,row.find(',',at)-at);};
    unsigned rows=0,skipped=0;
    while(std::getline(csv,line)){++rows;if(field(line,skipped_at)=="1"){++skipped;CHECK(field(line,submitted_at)=="0");}}
    CHECK(rows==240);CHECK(skipped==undrawn);
    csv.close();std::error_code ignored;std::filesystem::remove(log,ignored);
    _putenv_s("CORE_RACE_FRAMESKIP","");_putenv_s("CORE_LIVE_INTERP","");_putenv_s("CORE_FRAME_LOG","");
}
int main(int argc,char** argv) {
    if(argc==3 && std::string_view(argv[1])=="--race-skip"){race_skip_fixture(argv[2]);return 0;}
    if(argc==2 && std::string_view(argv[1])=="--pump"){pump_fixture();return 0;}
    if(argc==2 && std::string_view(argv[1])=="--pump-repeat"){for(unsigned i=0;i<4;++i)pump_fixture();return 0;}
    CHECK(argc==1);
    clear_diagnostics();
    _putenv_s("CORE_RENDER_BACKEND", ""); _putenv_s("CORE_FRAME_DUMP", "");
    _putenv_s("CORE_LIVE_CLEAR_FRAMES", "120");
    _putenv_s("CORE_RENDER_SCALE", "2x1"); _putenv_s("CORE_WINDOW_MODE", "windowed"); _putenv_s("CORE_VSYNC", "1");
    auto headless=core::make_graphics_backend();
    const auto* headless_pointer=headless.get();
    CHECK(typeid(*headless_pointer)==typeid(core::NullBackend) && !headless->renders());
    _putenv_s("CORE_LIVE_CLEAR_FRAMES", "invalid"); _putenv_s("CORE_FRAME_DUMP", "invalid");
    CHECK(!core::make_graphics_backend()->renders());
    _putenv_s("CORE_PACING_HZ", "0");
    const auto null_report=capture_output([&] {
        headless->create(1280,720); headless->present();
        headless->freeze_statistics(); headless->present(); headless->report();
    });
    CHECK(null_report=="HEADLESS pacing_hz=0 frames=1 shaders=0 draws=0 resolves=1 textures=0 frame_samples=0 cpu_thread=0\n");
    _putenv_s("CORE_PACING_HZ", "");
    _putenv_s("CORE_LIVE_CLEAR_FRAMES", "120"); _putenv_s("CORE_FRAME_DUMP", "");
    _putenv_s("CORE_RENDER_BACKEND", "d3d12"); CHECK(core::make_graphics_backend()->renders());
    CHECK(!core::make_graphics_backend("null")->renders());
    CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_RESOLUTION_SCALE","invalid");
    const auto invalid_percent=capture_output([]{CHECK(core::make_graphics_backend("warp")->renders());});
    CHECK(invalid_percent=="LIVE warning: invalid CORE_RESOLUTION_SCALE / resolution_scale; using Original (0)\n");
    for(const auto* percent:{"0","25","75","100","150","300"}) {
        _putenv_s("CORE_RESOLUTION_SCALE",percent);CHECK(core::make_graphics_backend("warp")->renders());
    }
    _putenv_s("CORE_RESOLUTION_SCALE","");
    const auto rejects = [](auto action) {
        bool rejected = false;
        try { action(); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    };
    rejects([] { core::make_graphics_backend("typo"); });
    for (const char* value : {"0", "1", "120", "10000"}) {
        _putenv_s("CORE_LIVE_CLEAR_FRAMES", value); CHECK(core::make_graphics_backend("warp")->renders());
    }
    for (const char* value : {"-1", "10001", "1x", " 1", "4294967296"}) {
        _putenv_s("CORE_LIVE_CLEAR_FRAMES", value); rejects([] { core::make_graphics_backend("warp"); });
    }
    _putenv_s("CORE_LIVE_CLEAR_FRAMES", "120");
    for (const char* selection : {"frames,1", "frames,1;2;10-12", "frames,1,2,3"}) {
        _putenv_s("CORE_FRAME_DUMP", selection); CHECK(core::make_graphics_backend("warp")->renders());
    }
    for (const char* selection : {"frames", "frames,", "frames,0", "frames,-1", "frames,1;", "frames,2-1", "frames,1-10001", "frames,x"}) {
        _putenv_s("CORE_FRAME_DUMP", selection); rejects([] { core::make_graphics_backend("warp"); });
    }
    _putenv_s("CORE_FRAME_DUMP", ""); _putenv_s("CORE_RENDER_SCALE", "4x2");
    _putenv_s("CORE_LIVE_TAP","tap,1;4-5");CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_LIVE_TAP","tap,0");rejects([]{core::make_graphics_backend("warp");});_putenv_s("CORE_LIVE_TAP","");
    _putenv_s("CORE_LIVE_DIAGNOSTIC","1");CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_LIVE_DIAGNOSTIC","typo");rejects([]{core::make_graphics_backend("warp");});_putenv_s("CORE_LIVE_DIAGNOSTIC","");
    CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_RENDER_SCALE", "3x1"); CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_RENDER_SCALE", "0x1"); rejects([] { core::make_graphics_backend("warp"); });
    _putenv_s("CORE_RENDER_SCALE", "2x1"); _putenv_s("CORE_WINDOW_MODE", "typo");
    rejects([] { core::make_graphics_backend("warp"); });
    _putenv_s("CORE_WINDOW_MODE", "borderless"); _putenv_s("CORE_VSYNC", "0");
    CHECK(core::make_graphics_backend("warp")->renders());
    _putenv_s("CORE_VSYNC", "typo"); rejects([] { core::make_graphics_backend("warp"); });
    _putenv_s("CORE_VSYNC", "0");
    // W1 widescreen settings: window_size, aspect_ratio, aspect_override, ui_align.
    _putenv_s("CORE_WINDOW_MODE", "windowed");
    const auto width = [] { return core::make_graphics_backend("warp")->logical_width(); };
    // A window's frame is at least as wide as its display's shape (live crop: it may go full screen there).
    const auto with_display = [](uint32_t window) {
        MONITORINFO monitor{sizeof(monitor)};
        CHECK(GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor));
        return std::max(window, core::live::wide_width(monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top));
    };
    CHECK(width() == with_display(2560));  // default windowed 5120x1440, aspect_ratio=auto
    _putenv_s("CORE_WINDOW_SIZE", "3440x1440"); CHECK(width() == with_display(1720));
    _putenv_s("CORE_WINDOW_SIZE", "1920x1080"); CHECK(width() == with_display(1280));
    _putenv_s("CORE_WINDOW_SIZE", "2560x720"); CHECK(width() == with_display(2560));
    _putenv_s("CORE_ASPECT_RATIO", "16:9"); CHECK(width() == 1280);
    _putenv_s("CORE_ASPECT_RATIO", "auto"); _putenv_s("CORE_ASPECT_OVERRIDE", "21:9"); CHECK(width() == 1680);
    _putenv_s("CORE_ASPECT_OVERRIDE", "21x9");
    CHECK(capture_output([&] { CHECK(width() == with_display(2560)); }) ==
          "LIVE warning: invalid CORE_ASPECT_OVERRIDE / aspect_override (<w>:<h>); using the window shape\n");
    _putenv_s("CORE_ASPECT_OVERRIDE", ""); _putenv_s("CORE_ASPECT_RATIO", "wide");
    CHECK(capture_output([&] { CHECK(width() == with_display(2560)); }) ==
          "LIVE warning: invalid CORE_ASPECT_RATIO / aspect_ratio (auto or 16:9); using auto\n");
    _putenv_s("CORE_ASPECT_RATIO", ""); _putenv_s("CORE_UI_ALIGN", "middle");
    CHECK(capture_output([&] { CHECK(width() == with_display(2560)); }) ==
          "LIVE warning: invalid CORE_UI_ALIGN / ui_align (edge or center); using edge\n");
    _putenv_s("CORE_UI_ALIGN", "center"); CHECK(capture_output([&] { CHECK(width() == with_display(2560)); }).empty());
    _putenv_s("CORE_UI_ALIGN", ""); _putenv_s("CORE_WINDOW_SIZE", "2560x"); rejects([] { core::make_graphics_backend("warp"); });
    _putenv_s("CORE_WINDOW_SIZE", ""); _putenv_s("CORE_WINDOW_MODE", "");
}
