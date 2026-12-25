#include "ppc_recomp_shared.h"
#include "diagnostic_hooks.h"
#include "avatar_state.h"
#include "avatar_transform.h"
#include "guest_graphics.h"
#include "aspect_settings.h"
#include "plain_race_loading.h"
#include "native_input.h"
#include "touch_controls.h"
#include "native_graphics.h"
#include "native_presentation.h"
#include "native_raster_state.h"
#include "native_shaders.h"
#include "native_render_state.h"
#include "render_state_entries.h"
#include "native_renderer.h"
#include "native_formats.h"
#include "native_vertex_layout.h"
#include "guest_execution.h"
#include "wait_trace.h"
#include "race_frame_clock.h"
#include "race_hud_owners.h"
#include "control_prompts.h"
#include "camera_input.h"
#include "title_stats.h"
#include "screen_overlay.h"
#include "achievement_overlay.h"
#include "frame_pairing.h"
#include "pacing_probe.h"
#include "screenshot.h"
#include "photo_mode.h"
#include "input_bindings.h"
#include <mutex>
#include <unordered_map>
#include <map>
#include <plume_render_interface.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <set>
#include <unordered_set>
#include <span>
#include <utility>
#include <cstdio>
#include <string>
#include <sstream>
#include <thread>
#include "performance_hint.h"
#include "host_core_plan.h"
#include "host_thread_stats.h"
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// SFR_INTERP_PAIRING=1 (frame_pairing.h): the draws are recorded on the
// guest's render thread, which also presents.
static sfr::interp::FramePairing& frame_pairing() {
    static sfr::interp::FramePairing pairing;
    return pairing;
}
// An indexed draw is keyed by what the game asked for, its index count and
// where its indices start (his key), not by the block of vertices native_draw
// is given, which depends on the indices and on the path taken. Other draws
// have no source in the key: the ring effects (DrawVertices called from
// 0x8280F2A8) write their vertices to a new place every frame. Set by the
// indexed draw for the native_draw calls it makes.
struct IndexedDrawSite { uint32_t count=0; uint64_t indices=0; bool set=false; };
static thread_local IndexedDrawSite indexed_draw_site;
struct IndexedDrawScope {
    IndexedDrawScope(uint32_t count,uint64_t indices) { indexed_draw_site={count,indices,true}; }
    ~IndexedDrawScope() { indexed_draw_site={}; }
};

// Generated original bodies; the public sub_* names are overridden below.
PPC_FUNC_IMPL(__imp__sub_824ED770);
PPC_FUNC_IMPL(__imp__sub_824ED588);
PPC_FUNC_IMPL(__imp__sub_82500B38);

namespace sfr {
std::string graphics_lock_report(uint64_t present, unsigned frames);  // diagnostic_main.cpp
bool graphics_trace() {
    static const bool on=[]{ const char* t=std::getenv("SFR_TRACE_GRAPHICS"); return !t || *t!='0'; }();
    return on;
}
}

namespace {
sfr::GuestGraphics& graphics() {
    if (!sfr::active_guest_graphics)
        throw sfr::RuntimeStop("native-graphics",0,"native guest graphics owner is unavailable");
    return *sfr::active_guest_graphics;
}

// Writes what the window shows as a BMP (BGRA rows, top first): the
// framebuffer, with the presented area stretched over it as present() does.
void write_framebuffer(const char* path) {
    auto& presentation=graphics().presentation();
    const auto pixels=presentation.readback_color();
    const uint32_t width=presentation.render_width(), height=presentation.render_height(), size=width*height*4;
    const auto logical_area=presentation.presented_area();
    const auto rectangle=presentation.render_rectangle(plume::RenderRect(0,0,int32_t(logical_area.first),int32_t(logical_area.second)));
    const std::pair<uint32_t,uint32_t> area{uint32_t(rectangle.right),uint32_t(rectangle.bottom)};
    std::vector<uint8_t> stretched;
    const uint8_t* rows=pixels.data();
    // A part shown with a shape of its own (a 16:9 picture on a wider frame)
    // is written as the window shows it: that shape, black at the sides.
    const float shape=presentation.presented_aspect();
    const uint32_t shown=shape>0.0f ? (std::min)(width,uint32_t(float(height)*shape+0.5f)) : width;
    const uint32_t left=(width-shown)/2;
    if(pixels.size()>=size && area.first && area.second && (area.first!=width || area.second!=height || shown!=width)) {
        stretched.assign(size,0);
        for(uint32_t y=0;y<height;++y) {
            const uint64_t source=uint64_t(y)*area.second/height*width;
            for(uint32_t x=0;x<shown;++x)
                std::memcpy(stretched.data()+(uint64_t(y)*width+left+x)*4,
                            pixels.data()+(source+uint64_t(x)*area.first/shown)*4,4);
        }
        rows=stretched.data();
    }
    // The achievement notification or page over it (screen_overlay.h).
    if(pixels.size()>=size && sfr::screen_layers_shown()) {
        if(rows!=stretched.data()) stretched.assign(pixels.begin(),pixels.begin()+size);
        sfr::blend_screen_layers(stretched,width,height,left,shown);
        rows=stretched.data();
    }
    std::ofstream out(path,std::ios::binary);
    const auto u16=[&](uint16_t v){ out.put(char(v)); out.put(char(v>>8)); };
    const auto u32=[&](uint32_t v){ u16(uint16_t(v)); u16(uint16_t(v>>16)); };
    out.put('B'); out.put('M'); u32(54+size); u32(0); u32(54);
    u32(40); u32(width); u32(uint32_t(-int32_t(height))); u16(1); u16(32); u32(0); u32(size); u32(2835); u32(2835); u32(0); u32(0);
    out.write(reinterpret_cast<const char*>(rows),std::streamsize(size));
}

// SFR_FLAT_FRAME_TRACE=<file%d.bmp>: read every presented frame back and,
// when it is nearly one colour (the spread of a sample of pixels' brightness
// under 8, any colour: white, beige, black) right after a frame that was not
// (spread over 25), write it and say so with its colour and the frames
// around it. Diagnostic only: the readback each frame costs a few ms.
// What each draw of the last two frames was, for SFR_FLAT_FRAME_TRACE to
// print when a frame comes out one colour.
struct FlatDraw {
    uint32_t lr, vs, ps, t0, t1, t2, t3, target, count; bool blend; uint8_t mask;
    // The first texture as the title fetches it, the first vertex's words and
    // the first pixel constant (draws only).
    uint32_t base=0, width=0, height=0, format=0;
    std::array<uint32_t,6> vertex{};
    std::array<float,4> constant{};
};
std::vector<FlatDraw> flat_current, flat_previous;
bool flat_trace_enabled() {
    static const bool on=[]{ const char* t=std::getenv("SFR_FLAT_FRAME_TRACE"); return t && *t; }();
    return on;
}
void print_flat_draws(const char* which, const std::vector<FlatDraw>& draws) {
    const size_t first=0;
    for(size_t i=first;i<draws.size();++i) {
        const auto& d=draws[i];
        std::cerr << "FLAT_DRAW " << which << " index=" << i << " of=" << draws.size() << std::hex << " lr=0x" << d.lr
                  << " vs=0x" << d.vs << " ps=0x" << d.ps << " target=0x" << d.target << std::dec
                  << " t=" << d.t0 << ',' << d.t1 << ',' << d.t2 << ',' << d.t3 << " count=" << d.count
                  << " blend=" << d.blend << " mask=0x" << std::hex << int(d.mask)
                  << " base=0x" << d.base << std::dec << " size=" << d.width << 'x' << d.height << " format=" << d.format
                  << std::hex << " vertex=" << d.vertex[0] << ',' << d.vertex[1] << ',' << d.vertex[2] << ',' << d.vertex[3]
                  << ',' << d.vertex[4] << ',' << d.vertex[5] << std::dec << " c0=" << d.constant[0] << ',' << d.constant[1]
                  << ',' << d.constant[2] << ',' << d.constant[3] << char(10);
    }
}

void trace_flat_frames() {
    static const char* path=std::getenv("SFR_FLAT_FRAME_TRACE");
    if(!path || !*path) return;
    static uint32_t presents=0, written=0;
    static double previous_spread=-1;
    static bool report_next=false;
    ++presents;
    const auto pixels=graphics().presentation().readback_color();
    if(pixels.empty()) return;
    double sum=0, square=0, channel[3]{};
    uint64_t count=0;
    for(size_t i=0;i+2<pixels.size();i+=4*97) {
        const double luma=0.114*pixels[i]+0.587*pixels[i+1]+0.299*pixels[i+2];  // B, G, R
        sum+=luma; square+=luma*luma;
        for(int c=0;c<3;++c) channel[c]+=pixels[i+c];
        ++count;
    }
    if(!count) return;
    const double mean=sum/double(count);
    const double spread=std::sqrt((std::max)(0.0,square/double(count)-mean*mean));
    if(report_next) {
        std::cerr << "FLAT_FRAME_AFTER present=" << presents << " mean=" << mean << " spread=" << spread << char(10);
        report_next=false;
    }
    if(spread<8 && previous_spread>25 && written<40) {
        char numbered[1024];
        std::snprintf(numbered,sizeof numbered,path,int(presents));
        write_framebuffer(numbered);
        ++written;
        report_next=true;
        print_flat_draws("previous",flat_previous);
        print_flat_draws("flat",flat_current);
        std::cerr << "FLAT_FRAME present=" << presents << " frame=" << sfr::present_count.load() << " mean=" << mean
                  << " spread=" << spread << " previous_spread=" << previous_spread << " rgb="
                  << int(channel[2]/double(count)) << ',' << int(channel[1]/double(count)) << ',' << int(channel[0]/double(count))
                  << " racing=" << (sfr::active_memory && sfr::active_memory->load<uint32_t>(0x83E52F8C) ? 1 : 0) << char(10);
    }
    previous_spread=spread;
    flat_previous.swap(flat_current);
    flat_current.clear();
}

// SFR_SCREENSHOT=<file.bmp>: write every 60th presented frame (a GPU readback
// each frame would dominate the frame time); the last one written remains.
static uint32_t screenshot_presents=0;
// SFR_SCREENSHOT_EVERY=N changes the interval (default 60 presents).
static uint32_t screenshot_every() {
    static const uint32_t every=[]{ const char* t=std::getenv("SFR_SCREENSHOT_EVERY"); const long n=t?std::strtol(t,nullptr,10):60; return uint32_t(n>0?n:60); }();
    return every;
}
static uint32_t screenshot_skip() {
    static const uint32_t skip=[]{ const char* t=std::getenv("SFR_SCREENSHOT_SKIP"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
    return skip;
}
// The number save_screenshot will give the frame being drawn, or 0 when it
// writes none (SFR_ASPECT_TRACE_SHOTS).
static uint32_t screenshot_due() {
    static const bool on=std::getenv("SFR_SCREENSHOT")!=nullptr;
    if(!on) return 0;
    const uint32_t next=screenshot_presents+1;
    return screenshot_presents>=screenshot_skip() && next%screenshot_every()==0 ? next : 0;
}
void save_screenshot() {
    // Read once (it runs every present).
    static const std::string setting=[]{ const char* t=std::getenv("SFR_SCREENSHOT"); return std::string(t?t:""); }();
    static const bool on=std::getenv("SFR_SCREENSHOT")!=nullptr;
    if(!on) return;
    const char* path=setting.c_str();
    uint32_t& presents=screenshot_presents;
    const uint32_t every=screenshot_every(), skip=screenshot_skip();
    if(presents++<skip || presents%every) return;
    // A "%d" in the path numbers the files by present index.
    char numbered[1024];
    if(std::string_view(path).find("%d")!=std::string_view::npos) {
        std::snprintf(numbered,sizeof numbered,path,int(presents));
        path=numbered;
    }
    write_framebuffer(path);
}

// Photo mode (photo_mode.h, docs/photo-mode.md; knuckleslee's, PR #467). Once
// a present on the game's thread: the photo key (F9) enters while a
// one-player race is paused by its menu; the free camera then follows the
// pad (through the input hold) and its own keys, and the draws below move
// with it (photo_draw). The game reads no input while it is up.
namespace photo_live {
std::mutex mutex;
bool active=false;            // these two under the mutex
sfr::photo::Offset offset;
std::atomic<bool> on{false};  // active, for a quick look
std::atomic<bool> shot{false};
sfr::photo::Scene scene;      // the frame's projection (photo_draw), cleared each present
struct Counts { uint32_t moved=0, hidden=0, kept_2d=0, unknown=0, offscreen=0, no_table=0; } counts;
uint32_t traced=0;             // frames in photo mode so far (SFR_PHOTO_TRACE)
constexpr int key_photo=0x78;  // F9
// The controls, a line at a time on entering (and on X or H): the notice's
// font has capitals, digits, % and . only, about fifty to a line.
constexpr const char* hints[]={
    "PHOTO MODE   X OR H SHOWS THESE AGAIN",
    "MOVE  LEFT STICK OR WASD",
    "LOOK  RIGHT STICK OR IJKL",
    "DOWN UP  LT RT OR Q E    ROLL  LB RB OR Z C",
    "SPEED  R3 OR SHIFT    RESET  BACK OR BACKSPACE",
    "SHOT  START OR ENTER    LEAVE  B OR ESC",
};
constexpr double hint_seconds=2.5;
}

static void photo_present() {
    using namespace ::sfr;
    if(!photo::enabled() || !active_memory) return;
    static photo::Mode mode;
    // SFR_TEST_PHOTO_AT=<present>[,<present>...]: the photo key at those
    // presents (counted from the first), for scripted runs.
    static const std::vector<uint32_t> test_at=[]{
        std::vector<uint32_t> presents;
        const char* t=std::getenv("SFR_TEST_PHOTO_AT");
        for(const char* p=t; p && *p; ) {
            char* end=nullptr;
            const unsigned long n=std::strtoul(p,&end,10);
            if(end==p) break;
            presents.push_back(uint32_t(n));
            p=*end==',' ? end+1 : end;
        }
        return presents;
    }();
    static uint32_t presents=0;
    ++presents;
    static auto previous=std::chrono::steady_clock::now();
    const auto now=std::chrono::steady_clock::now();
    const double seconds=std::chrono::duration<double>(now-previous).count();
    previous=now;
    const GamepadState pad=host_pads_through_hold();
    const auto key=[](int k) { return host_key_down(k); };
    const auto held=[&](uint16_t button) { return (pad.buttons&button)!=0; };
    const auto axis=[](double a, bool plus, bool minus) { return std::clamp(a+(plus?1.0:0.0)-(minus?1.0:0.0),-1.0,1.0); };
    namespace button=gamepad_button;
    photo::Input in;
    in.enter=key(photo_live::key_photo) || std::find(test_at.begin(),test_at.end(),presents)!=test_at.end();
    in.exit=held(button::b) || key(0x1B);
    in.reset=held(button::back) || key(0x08);
    in.speed=held(button::right_thumb) || key(0x10);
    in.shot=held(button::start) || key(0x0D);
    in.hints=held(button::x) || key('H');
    in.controls.lx=axis(photo::stick(pad.thumb_lx),key('D') || key(0x27),key('A') || key(0x25));
    in.controls.ly=axis(photo::stick(pad.thumb_ly),key('W') || key(0x26),key('S') || key(0x28));
    in.controls.rx=axis(photo::stick(pad.thumb_rx),key('L'),key('J'));
    in.controls.ry=axis(photo::stick(pad.thumb_ry),key('I'),key('K'));
    in.controls.down=(std::min)(1.0,pad.left_trigger/255.0+(key('Q')?1.0:0.0));
    in.controls.up=(std::min)(1.0,pad.right_trigger/255.0+(key('E')?1.0:0.0));
    in.controls.roll=int(held(button::right_shoulder) || key('C'))-int(held(button::left_shoulder) || key('Z'));
    in.anything=pad.buttons || pad.left_trigger>30 || pad.right_trigger>30 || in.enter || in.exit || in.reset ||
        in.speed || in.shot || in.hints || in.controls.lx || in.controls.ly || in.controls.rx || in.controls.ry ||
        in.controls.down || in.controls.up || in.controls.roll;
    auto& memory=*active_memory;
    const bool paused=photo::race_paused([&](uint64_t address,uint32_t width)->std::optional<uint32_t> {
        if(!memory.readable(address,width)) return std::nullopt;
        return width==1?uint32_t(memory.load<uint8_t>(address)):memory.load<uint32_t>(address);
    });
    // One view: a two-player race draws two cameras (his entry gate reads
    // the view count; ours, the split frame the renderer already knows).
    const bool single=!graphics().split_frame();
    const photo::Step step=mode.step(in,paused && single,seconds);
    const auto& camera=mode.camera();
    if(step.refused)
        std::cerr << "PHOTO_MODE refused present=" << present_count.load() << " paused=" << paused << " single=" << single << '\n';
    if(step.entered) {
        std::cerr << "PHOTO_MODE enter present=" << present_count.load() << " speed=" << photo::speed_names[camera.speed] << '\n';
        photo_live::counts={};
    }
    // The controls' lines, one after another.
    static double hints_since=-1.0;
    static int hint_shown=-1;
    const double clock=std::chrono::duration<double>(now.time_since_epoch()).count();
    if(step.entered || step.hints) hints_since=clock, hint_shown=-1;
    if(hints_since>=0.0 && mode.active()) {
        const int page=int((clock-hints_since)/photo_live::hint_seconds);
        if(page>=int(std::size(photo_live::hints))) hints_since=-1.0;
        else if(page!=hint_shown) {
            screenshot::say(photo_live::hints[page],photo_live::hint_seconds);
            hint_shown=page;
        }
    }
    if(step.speed) {
        std::cerr << "PHOTO_MODE speed=" << photo::speed_names[camera.speed] << '\n';
        screenshot::say(std::string("PHOTO MODE   SPEED ")+(camera.speed==0?"SLOW":camera.speed==1?"MEDIUM":"FAST"),1.5);
        hints_since=-1.0;
    }
    if(step.reset) std::cerr << "PHOTO_MODE reset\n";
    if(step.exited) {
        std::cerr << "PHOTO_MODE exit present=" << present_count.load() << " paused=" << paused << '\n';
        screenshot::say("",0.0);
        hints_since=-1.0;
    }
    if(step.shot) {
        photo_live::shot.store(true,std::memory_order_relaxed);
        hints_since=-1.0;  // "SCREENSHOT SAVED" stays
    }
    set_photo_input_held(mode.holding());
    {
        std::lock_guard lock(photo_live::mutex);
        photo_live::active=mode.active();
        photo_live::offset=photo::offset(camera.v);
    }
    photo_live::on.store(mode.active(),std::memory_order_relaxed);
    photo_live::scene={};
    photo_live::traced=mode.active() ? photo_live::traced+1 : 0;
    // Once a second in photo mode: what the last frame's draws did.
    if(mode.active() && presents%60==0) {
        const auto& c=photo_live::counts;
        std::cerr << "PHOTO_MODE frame present=" << present_count.load() << " moved=" << c.moved << " hidden=" << c.hidden
                  << " kept_2d=" << c.kept_2d << " unknown=" << c.unknown << " offscreen=" << c.offscreen
                  << " no_table=" << c.no_table << " camera=" << camera.v[0] << ',' << camera.v[1] << ',' << camera.v[2]
                  << ',' << camera.v[3] << ',' << camera.v[4] << ',' << camera.v[5] << '\n';
    }
    photo_live::counts={};
}

// Screenshots a player takes (screenshot.h: the key, the pad's Share button,
// the folder and the format are the launcher's). The copy and the read back
// are the presentation's, the encoding and the file the capture thread's:
// the frame goes on as if nothing happened.
// SFR_TEST_SCREENSHOT_AT=<present>[,<present>...] takes them at those
// presents (counted from the first), and logs the time between presents
// around each (SCREENSHOT_FRAMES); SFR_TEST_SCREENSHOT_SYNC=1 takes them the
// old way instead (readback_color, waiting for the GPU) to compare.
void take_screenshots() {
    using namespace sfr::screenshot;
    static const int key=[]{ const char* t=std::getenv("SFR_SCREENSHOT_KEY"); return t&&*t ? sfr::key_from_name(t) : 0x7B; }();
    static const bool pad=[]{ const char* t=std::getenv("SFR_SCREENSHOT_PAD"); return t&&*t=='1'; }();
    static const Format format=[]{ const char* t=std::getenv("SFR_SCREENSHOT_FORMAT"); return format_from_name(t?t:"png"); }();
    static const std::string directory=[]{ const char* t=std::getenv("SFR_SCREENSHOT_DIR"); return t&&*t ? std::string(t) : default_directory(); }();
    static const std::vector<uint32_t> at=[]{
        std::vector<uint32_t> presents;
        const char* t=std::getenv("SFR_TEST_SCREENSHOT_AT");
        for(const char* p=t; p && *p; ) {
            char* end=nullptr;
            const unsigned long n=std::strtoul(p,&end,10);
            if(end==p) break;
            presents.push_back(uint32_t(n));
            p=*end==',' ? end+1 : end;
        }
        return presents;
    }();
    static const bool sync=[]{ const char* t=std::getenv("SFR_TEST_SCREENSHOT_SYNC"); return t&&*t=='1'; }();
    static Trigger key_trigger, pad_trigger;
    static uint32_t presents=0;
    ++presents;
    // The time between presents, the ten before a test shot and the ten after.
    static std::chrono::steady_clock::time_point previous{};
    static std::array<double,10> before{};
    static uint32_t after_left=0, measured=0;
    static std::string after_line;
    const auto now=std::chrono::steady_clock::now();
    if(!at.empty()) {
        if(previous!=std::chrono::steady_clock::time_point{}) {
            const double ms=std::chrono::duration<double,std::milli>(now-previous).count();
            if(after_left) {
                char text[24]; std::snprintf(text,sizeof text," %.2f",ms);
                after_line+=text;
                if(!--after_left) std::cerr<<"SCREENSHOT_FRAMES after="<<after_line<<'\n';
            }
            before[measured++%before.size()]=ms;
        }
        previous=now;
    }
    bool wanted=false;
    if(key) wanted|=key_trigger.pressed(sfr::host_key_down(key));
    if(pad) wanted|=pad_trigger.pressed(sfr::host_share_down());
    // Photo mode's own shot (Start, Enter).
    if(photo_live::shot.exchange(false,std::memory_order_relaxed)) wanted=true;
    const bool test=std::find(at.begin(),at.end(),presents)!=at.end();
    if(!wanted && !test) return;
    if(test) {
        std::string line;
        for(size_t i=0;i<before.size() && i<measured;++i) {
            char text[24]; std::snprintf(text,sizeof text," %.2f",before[(measured-(std::min)(measured,uint32_t(before.size()))+i)%before.size()]);
            line+=text;
        }
        std::cerr<<"SCREENSHOT_FRAMES present="<<presents<<" sync="<<sync<<" before="<<line<<'\n';
        after_left=uint32_t(before.size());
        after_line.clear();
    }
    if(directory.empty()) {
        std::cerr<<"SCREENSHOT refused=no_folder\n";
        return;
    }
    const auto requested=std::chrono::steady_clock::now();
    const auto finish=[requested](sfr::NativePresentation::CapturedFrame&& frame) {
        const auto read=std::chrono::steady_clock::now();
        const auto shown=shown_picture(frame.bgra,frame.width,frame.height,frame.area_width,frame.area_height,frame.shape);
        std::string error;
        const std::string path=save(format,directory,shown,frame.width,frame.height,&error);
        const auto written=std::chrono::steady_clock::now();
        if(path.empty()) {
            std::cerr<<"SCREENSHOT failed="<<error<<" folder="<<directory<<'\n';
            say("SCREENSHOT FAILED");
            return;
        }
        std::cerr<<"SCREENSHOT saved="<<path<<" size="<<frame.width<<'x'<<frame.height
                 <<" read_ms="<<std::chrono::duration<double,std::milli>(read-requested).count()
                 <<" encode_write_ms="<<std::chrono::duration<double,std::milli>(written-read).count()<<'\n';
        say("SCREENSHOT SAVED");
    };
    auto& presentation=graphics().presentation();
    if(sync) {
        sfr::NativePresentation::CapturedFrame frame;
        frame.bgra=presentation.readback_color();
        frame.width=presentation.render_width();
        frame.height=presentation.render_height();
        const auto logical=presentation.presented_area();
        const auto rectangle=presentation.render_rectangle(plume::RenderRect(0,0,int32_t(logical.first),int32_t(logical.second)));
        frame.area_width=uint32_t(rectangle.right);
        frame.area_height=uint32_t(rectangle.bottom);
        frame.shape=presentation.presented_aspect();
        finish(std::move(frame));
        return;
    }
    presentation.request_capture(finish);
}

// SFR_DRAW_CAPTURE=1 (Test options, Issue #344): for a report of scenery or
// racers missing on one GPU and not on ours, one race frame is read back
// after every draw: the first drawn 3 s after the race scene first fills a
// frame (the race flag rises already on the loading pages, which draw a
// hundred things; a race frame draws several hundred). game.log gets one
// NATIVE_DRAW_CAPTURE line a draw (what it was and how many cells of a
// 192x108 grid it changed) and draw-capture.bmp, next to game.log, the grid
// every 10 draws. The same frame of the same course on a PC then says which
// draws come out empty on that device, and what they have in common. Each
// readback waits for the GPU: that one frame takes seconds.
namespace draw_capture {
constexpr uint32_t grid_width=192, grid_height=108, every=10, columns=8, most=96;
constexpr uint32_t race_draws=400, after_race=180;
// An earlier run's sheet is removed first, on or off, so a diagnostic ZIP
// never pairs one with another run's game.log.
bool enabled() {
    static const bool on=[]{
        std::remove("draw-capture.bmp");
        const char* t=std::getenv("SFR_DRAW_CAPTURE");
        return t && std::strcmp(t,"1")==0;
    }();
    return on;
}
uint32_t race_present=0, frame=0, captured=0;
bool armed=false, finished=false;
std::vector<uint8_t> previous;           // the grid after the draw before (BGR)
std::vector<std::vector<uint8_t>> shots;  // the grid every `every` draws

// Whether the draw being made is one of the captured frame's: the first
// frame drawn once armed (race frameskip leaves some undrawn).
bool capturing() {
    if(!armed || finished) return false;
    const uint32_t present=sfr::present_count.load();
    if(!frame) frame=present;
    return present==frame;
}

std::vector<uint8_t> grid() {
    auto& presentation=graphics().presentation();
    const auto pixels=presentation.readback_color();
    const uint32_t width=presentation.render_width(), height=presentation.render_height();
    std::vector<uint8_t> cells(size_t(grid_width)*grid_height*3,0);
    if(!width || !height || pixels.size()<size_t(width)*height*4) return cells;
    for(uint32_t y=0;y<grid_height;++y)
        for(uint32_t x=0;x<grid_width;++x)
            std::memcpy(cells.data()+(size_t(y)*grid_width+x)*3,
                        pixels.data()+(size_t(y*height/grid_height)*width+x*width/grid_width)*4,3);
    return cells;
}

// After draw `index` of the captured frame; `what` describes it.
void after_draw(uint32_t index,const std::string& what) {
    auto cells=grid();
    if(previous.size()!=cells.size()) previous.assign(cells.size(),0);
    uint32_t changed=0;
    for(size_t i=0;i<cells.size();i+=3)
        for(size_t c=0;c<3;++c)
            if(std::abs(int(cells[i+c])-int(previous[i+c]))>8) { ++changed; break; }
    ++captured;
    std::cerr << "NATIVE_DRAW_CAPTURE draw=" << index << " changed=" << changed << ' ' << what << '\n';
    if(index%every==0 && shots.size()<most) shots.push_back(cells);
    previous=std::move(cells);
}

// At every present, with the draws of the frame it ends: arms the capture,
// and once the captured frame is over writes its grids as one sheet.
void at_present(uint32_t draws,sfr::GuestMemory& memory) {
    if(!enabled() || finished) return;
    const uint32_t present=sfr::present_count.load();
    if(!armed) {
        const bool racing=memory.readable(0x83E52F8C,4) && memory.load<uint32_t>(0x83E52F8C);
        if(!race_present && racing && draws>=race_draws) race_present=present;
        if(race_present && present>=race_present+after_race) armed=true;
        return;
    }
    if(!frame || present<=frame) return;
    finished=true;
    const uint32_t rows=(std::max)(1u,uint32_t((shots.size()+columns-1)/columns));
    const uint32_t width=grid_width*columns, height=grid_height*rows, row_bytes=width*3;
    std::vector<uint8_t> sheet(size_t(row_bytes)*height,0);
    for(size_t s=0;s<shots.size();++s)
        for(uint32_t y=0;y<grid_height;++y)
            std::memcpy(sheet.data()+size_t((s/columns)*grid_height+y)*row_bytes+(s%columns)*grid_width*3,
                        shots[s].data()+size_t(y)*grid_width*3,grid_width*3);
    std::ofstream out("draw-capture.bmp",std::ios::binary);
    const auto u16=[&](uint16_t v){ out.put(char(v)); out.put(char(v>>8)); };
    const auto u32=[&](uint32_t v){ u16(uint16_t(v)); u16(uint16_t(v>>16)); };
    const uint32_t size=uint32_t(sheet.size());
    out.put('B'); out.put('M'); u32(54+size); u32(0); u32(54);
    u32(40); u32(width); u32(uint32_t(-int32_t(height))); u16(1); u16(24); u32(0); u32(size); u32(2835); u32(2835); u32(0); u32(0);
    out.write(reinterpret_cast<const char*>(sheet.data()),std::streamsize(size));
    std::cerr << "NATIVE_DRAW_CAPTURE_DONE frame=" << frame << " race_present=" << race_present << " draws=" << captured
              << " pictures=" << shots.size() << " every=" << every << " path=draw-capture.bmp written=" << bool(out) << '\n';
    shots.clear();
    previous.clear();
}
}

void create_shader(PPCContext& ctx,uint8_t* base,sfr::ShaderStage stage,PPCFunc* original) {
    const uint32_t callback_address=stage==sfr::ShaderStage::vertex?0x82B50A30:0x82B50A2C;
    if(!sfr::active_memory) throw sfr::RuntimeStop("native-shader",0,"guest memory is unavailable");
    // Original optional callbacks precede even container validation. Stop here
    // until a nonzero callback is observed and its forwarding ABI is supported.
    const auto callback=sfr::active_memory->load<uint32_t>(callback_address);
    if(callback) throw sfr::RuntimeStop("native-shader-callback",callback,"optional original shader callback is unsupported");
    const uint32_t container=ctx.r3.u32;
    const auto handle=graphics().create_shader(stage,container);
    const auto& shader=graphics().shaders().get(handle);
    // The original body builds the real guest shader object (header copy at
    // +872, microcode in physical memory) that SetVertexShader/SetPixelShader
    // and the effect library read; the native shader is found through it.
    original(ctx,base);
    const uint32_t object=ctx.r3.u32;
    if(!object) throw sfr::RuntimeStop("native-shader",container,"original shader object creation failed");
    graphics().attach_shader(handle,object);
    std::cerr << "NATIVE_SHADER_CREATE stage=" << (stage==sfr::ShaderStage::vertex?"vertex":"pixel")
              << " handle=0x" << std::hex << handle << " object=0x" << object << std::dec
              << " source_bytes=" << shader.entry->source.size()
              << " dxil_bytes=" << shader.entry->dxil.size()
              << " specialization_mask=" << shader.entry->specialization_mask
              << " state=" << (shader.shader?"native-stage":"retained-library") << '\n';
}
void set_render_state(PPCContext& ctx, const char* name, uint32_t address, sfr::RenderState state) {
    sfr::enter_function(ctx,name,address);
    if(!sfr::is_native_render_state_entry(address))
        throw sfr::RuntimeStop("native-graphics-context",address,"unaudited render-state entry");
    if(state == sfr::RenderState::alpha_reference) ctx.fpscr.disableFlushMode();
    graphics().set_render_state(ctx.r3.u32,state,ctx.r4.u32);
    if(sfr::graphics_trace()) std::cerr << "NATIVE_RENDER_STATE source=0x" << std::hex << address
              << " offset=0x" << static_cast<uint32_t>(state) << " value=0x" << ctx.r4.u32
              << std::dec << " retained=1 lr=0x" << std::hex << ctx.lr << std::dec << '\n';
}
void set_blend_request(PPCContext& ctx, const char* name, uint32_t address, sfr::BlendRequest request) {
    sfr::enter_function(ctx,name,address);
    if (!sfr::is_native_render_state_entry(address) || !sfr::active_memory)
        throw sfr::RuntimeStop("native-graphics-context",address,"unaudited blend request entry or unavailable memory");
    const auto update = graphics().set_blend_request(ctx.r3.u32,request,ctx.r4.u32);
    if (!sfr::graphics_trace()) return;
    std::cerr << "NATIVE_BLEND_REQUEST source=0x" << std::hex << address
              << " value=0x" << ctx.r4.u32
              << " requested=0x" << update.requested << " flags=0x" << update.flags;
    if (update.effective_updated) std::cerr << " effective=0x" << update.effective;
    else std::cerr << " effective=unchanged";
    std::cerr << " lr=0x" << ctx.lr << std::dec << " state=retained-for-pipeline\n";
}
void set_sampler_filter(PPCContext& ctx, const char* name, uint32_t address, sfr::SamplerFilter filter) {
    sfr::enter_function(ctx,name,address);
    if (!sfr::is_native_render_state_entry(address))
        throw sfr::RuntimeStop("native-graphics-context",address,"unaudited sampler filter entry");
    const auto state = graphics().set_sampler_filter(ctx.r3.u32,ctx.r4.u32,filter,ctx.r5.u32);
    if(sfr::graphics_trace()) std::cerr << "NATIVE_SAMPLER_FILTER source=0x" << std::hex << address << std::dec
              << " slot=" << ctx.r4.u32 << " value=0x" << std::hex << ctx.r5.u32
              << " word3=0x" << state.word3 << " word4=0x" << state.word4
              << " lr=0x" << ctx.lr << std::dec << " state=retained-fetch-fields\n";
}
}

// Strong public definitions replace only the verified weak generated aliases.
// The original game caller, entry point and all other generated code remain.
SFR_GRAPHICS_HOST_HOOK(sub_824F4CF0) {
    sfr::enter_function(ctx,"sub_824F4CF0",0x824F4CF0);
    ctx.r3.u64=graphics().create_device(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32);
    // The original CreateDevice finishes with 82500B38: every render and
    // sampler state setter with its table default (native setters where
    // hooked), null textures, and SetShaderGPRAllocation(0,0,0). Run it so the
    // device shadow holds the D3D defaults the game relies on.
    const uint64_t lr=ctx.lr;
    ctx.r3.u64=sfr::GuestGraphics::device_address;
    __imp__sub_82500B38(ctx,base);
    ctx.lr=lr;
    ctx.r3.u64=0;
    std::cerr << "NATIVE_CREATE_DEVICE device=0x" << std::hex << sfr::GuestGraphics::device_address
              << std::dec << " width=" << graphics().presentation().width()
              << " height=" << graphics().presentation().height() << " result=0\n";
}

// Device::Reset(device, presentation parameters): the original tears the
// device down (824F8BC0) and creates it again (82500DA0). The native device
// stays; a reset to the parameters it was created with (stored at +0x35BC)
// only restores the default state, as creation does with 82500B38.
SFR_GRAPHICS_HOST_HOOK(sub_824F4858) {
    sfr::enter_function(ctx,"sub_824F4858",0x824F4858);
    auto& memory=*sfr::active_memory;
    const uint32_t device=ctx.r3.u32, parameters=ctx.r4.u32;
    if(device!=sfr::GuestGraphics::device_address || !graphics().created())
        throw sfr::RuntimeStop("native-graphics-reset",device,"reset of a device that is not the native device");
    memory.check(parameters,31*4);
    // A race resets to its own back buffer size (words 0 and 1), multi-sample
    // type (word 4) and presentation interval (word 13). The native device
    // keeps its own swap chain, sample count and presentation; only the
    // parameters the title reads back change.
    // A frame wider than 16:9 widens the race layout by the same ratio
    // (aspect_settings.h, race_layout_width), so the two-player halves fill it.
    const uint32_t frame_width=graphics().presentation().width();
    const bool widen=sfr::aspect::two_player_wide() &&
        sfr::aspect::wider_than_16x9(frame_width,graphics().presentation().height()) &&
        memory.load<uint32_t>(uint64_t(parameters))==sfr::aspect::title_calibration_width &&
        memory.load<uint32_t>(uint64_t(parameters)+4)==sfr::aspect::title_layout_height;
    for(uint32_t i=0;i<31;++i) {
        uint32_t wanted=memory.load<uint32_t>(uint64_t(parameters)+i*4);
        if(i==0 && widen) wanted=sfr::aspect::race_layout_width(frame_width);
        const uint32_t current=memory.load<uint32_t>(uint64_t(device)+0x35BC+i*4);
        if(wanted==current) continue;
        if(i!=0 && i!=1 && i!=4 && i!=13) {
            std::cerr << "NATIVE_DEVICE_RESET_UNSUPPORTED word=" << i << " wanted=0x" << std::hex << wanted
                      << " current=0x" << current << std::dec << '\n';
            throw sfr::RuntimeStop("native-graphics-reset",parameters+i*4,"reset changes an unsupported parameter");
        }
        if((i==0 || i==1) && (!wanted || wanted>8192))
            throw sfr::RuntimeStop("native-graphics-reset",parameters+i*4,"reset to unsupported dimensions");
        memory.store<uint32_t>(uint64_t(device)+0x35BC+i*4,wanted);
        std::cerr << "NATIVE_DEVICE_RESET_PARAMETER word=" << i << " value=0x" << std::hex << wanted
                  << " previous=0x" << current << std::dec << '\n';
    }
    const uint64_t lr=ctx.lr;
    ctx.r3.u64=device;
    __imp__sub_82500B38(ctx,base);
    ctx.lr=lr;
    ctx.r3.u64=0;
    std::cerr << "NATIVE_DEVICE_RESET parameters=0x" << std::hex << parameters << std::dec << " result=0\n";
}

// The original makes room by submitting the current command segment to the
// GPU ring. Natively nothing consumes Xenos packets: discard them and return
// the reset write pointer, as the original returns device+48.
SFR_GRAPHICS_HOOK(sub_824F8720) {
    sfr::enter_function(ctx,"sub_824F8720",0x824F8720);
    uint32_t discarded=0;
    ctx.r3.u64=graphics().discard_commands(ctx.r3.u32,discarded);
    std::cerr << "NATIVE_COMMAND_DISCARD source=0x824f8720 bytes=" << discarded
              << " lr=0x" << std::hex << ctx.lr << std::dec << '\n';
}

// Draws since the last present, reported with each present.
static uint32_t frame_draws=0, frame_textured_draws=0, foreign_draws=0;
// How much vertex data one frame gathers, and its largest single draw: the
// gather is the renderer's main cost, so the present line carries both.
static uint64_t frame_vertex_bytes=0;
// Separate cached source bytes from conversion work. Repack bytes describe
// expanded output, so they are not added to the source-byte total.
static uint64_t frame_vertex_cached_bytes=0, frame_vertex_swap_bytes=0, frame_vertex_repack_bytes=0;
static double frame_vertex_swap_ms=0, frame_vertex_repack_ms=0;
static uint32_t frame_cached_draws=0;  // drawn from vertex_cache buffers
// Indexed draws whose vertices are gathered (sub_824F56E8), and the bytes
// gathered: with SFR_STREAM_CACHE only those of streams that are not kept.
static uint64_t frame_gathered_draws=0, frame_gathered_bytes=0;
static uint32_t frame_kept_index_draws=0, frame_indexed_draws=0;  // indexed draws, and those with kept indices
static uint32_t frame_biggest_draw=0;
// The distinct stream 0 buffers a frame draws from, and their total size: what
// uploading each stream once a frame would cost instead of gathering every
// draw's vertices (docs/performance.md).
static std::set<std::pair<uint32_t,uint32_t>> frame_streams;
static uint64_t frame_stream_bytes=0;
// Where the indexed draw's time goes, timed rather than sampled: reading the
// index buffer, turning a cut strip into triangles, and gathering vertices.
static uint64_t frame_indices=0;
static double frame_index_ms=0, frame_cut_ms=0, frame_gather_ms=0;
// The rest of a draw: its two constant blocks, and recording it.
static double frame_constants_ms=0, frame_record_ms=0, frame_draw_ms=0;

// Detailed per-draw timings and stream sets are useful for a benchmark, but
// are observation only. Normal launcher play has graphics tracing disabled;
// capture tools explicitly opt in to consecutive frame metrics.
static const bool frame_metrics=[] {
    const char* setting=std::getenv("SFR_FRAME_METRICS");
    return setting ? *setting!='0' : sfr::graphics_trace();
}();
// The main thread's drawing for HOST_THREADS (host_thread_stats.h): all of
// native_draw, and the renderer's part of it (the upload ring's writes and
// queueing the draw for the render thread).
[[maybe_unused]] static std::atomic<uint64_t> quiet_draw_ns{0}, quiet_record_ns{0};
// Drawing is on the main thread only; these are its sampling state.
[[maybe_unused]] static constexpr uint32_t quiet_draw_sampling=8;
[[maybe_unused]] static uint32_t quiet_draw_index=0;
[[maybe_unused]] static bool quiet_draw_sampled=false;
// The per-draw timers' start (0 with the frame metrics off), and the
// milliseconds since one: on the counter host_counter_ns reads, as a race
// frame takes some ten of these a draw.
static uint64_t metrics_clock() {
    return frame_metrics ? sfr::host_counter_ns() : 0;
}
static double metrics_ms_since(uint64_t start) {
    return double(sfr::host_counter_ns()-start)*1e-6;
}

// SFR_SKIP_DRAWS=1 drops every draw before any work, including gathering its
// vertices: what a frame costs with no renderer at all.
// Scratch that keeps its capacity between draws. Allocating a vector for
// every draw's vertices and indices puts the frame in the C runtime's heap
// lock, which all twenty-odd guest threads share.
static std::span<uint8_t> byte_scratch(size_t bytes,int which=0) {
    static thread_local std::vector<uint8_t> buffers[4];
    auto& buffer=buffers[which];
    if(buffer.size()<bytes) buffer.resize(bytes);
    return {buffer.data(),bytes};
}

// The guests that held the execution permit longest since the last frame,
// as id:milliseconds.
static std::string permit_holders(const std::array<uint64_t, 64>& counters) {
    std::vector<std::pair<uint64_t, int>> held;
    for (int id = 0; id < 64; ++id)
        if (const uint64_t ns = counters[id])
            held.push_back({ns, id});
    std::sort(held.rbegin(), held.rend());
    std::string text;
    char item[32];
    for (size_t i = 0; i < held.size() && i < 5; ++i) {
        std::snprintf(item, sizeof item, "%s%d:%.2f", i ? "," : "", held[i].second, double(held[i].first) / 1e6);
        text += item;
    }
    return text;
}

static bool skip_draws() {
    static const bool skip=[]{ const char* t=std::getenv("SFR_SKIP_DRAWS"); return t && *t!='0'; }();
    return skip;
}

// SFR_RENDER_EVERY=N (testing): during a race, draw and present only every
// Nth frame. A race steps its game a sixtieth of a second per frame whatever
// the frame rate, so at 22 fps it runs at a third of its speed; skipping the
// rendering of the frames in between lets it advance faster while the screen
// updates less often. Clears, draws, resolves and the present are skipped on
// those frames -- none of them writes guest memory -- and the frame's GPU
// callbacks still run. Menus render every frame: they already run at 60,
// and parts of them keep real time, which frames run twice as fast would
// break (the title ignored its START). 1, the default, renders every frame.
// Frame skipping (race_frame_clock.h, SFR_RACE_FRAMESKIP): decided at the end
// of each frame for the next one, so a frame is drawn or skipped whole.
static std::atomic<bool> draw_this_race_frame{true};
static bool rendering_this_frame() {
    if(sfr::race_frameskip_enabled()) {
        constexpr uint32_t race_flag=0x83E52F8C;
        if(sfr::active_memory->load<uint32_t>(race_flag)) return draw_this_race_frame.load(std::memory_order_relaxed);
    }
    static const uint32_t every=[]{
        const char* t=std::getenv("SFR_RENDER_EVERY");
        const long n=t?std::strtol(t,nullptr,10):1;
        return uint32_t(n>1?n:1);
    }();
    if(every==1) return true;
    constexpr uint32_t race_flag=0x83E52F8C;  // nonzero during a race (nui_race_hooks.cpp)
    if(!sfr::active_memory->load<uint32_t>(race_flag)) return true;
    return sfr::present_count%every==0;
}
// Whether this race frame is drawn, for the task manager (race_task_hooks.cpp).
namespace sfr { bool race_frame_drawn() { return rendering_this_frame(); } }
// SFR_TEST_TASK_TIMES (race_task_hooks.cpp): the host's part of the draw
// calls (index decoding, gathering, native_draw), all of them timed, so a
// task's drawing splits into the title's code and ours.
namespace sfr {
std::atomic<uint64_t> draw_call_host_ns{0}, draw_call_count{0};
}
namespace {
bool draw_call_timing() {
    static const bool on=[]{ const char* t=std::getenv("SFR_TEST_TASK_TIMES"); return t && *t!='0'; }();
    return on;
}
struct DrawCallClock {
    uint64_t start=draw_call_timing() ? sfr::host_monotonic_ns() : 0;
    ~DrawCallClock() {
        if(!start) return;
        sfr::draw_call_host_ns.fetch_add(sfr::host_monotonic_ns()-start,std::memory_order_relaxed);
        sfr::draw_call_count.fetch_add(1,std::memory_order_relaxed);
    }
};
}

namespace sfr {
std::optional<AvatarMatrix> avatar_hand_transform(const AvatarPose& pose, uint32_t bone) {
    if (!active_guest_graphics || !active_guest_graphics->created()) return std::nullopt;
    return active_guest_graphics->presentation().avatar_hand_transform(pose, bone);
}
void draw_avatar_model(const AvatarFrameTransform& frame) {
    if (!skip_draws() && rendering_this_frame()) {
        graphics().presentation().draw_player_model(frame);
        if (std::getenv("SFR_TRACE_AVATAR") && frame.present % 120 == 0) {
            const auto& v = graphics().presentation().raster_state().viewport();
            const auto& s = graphics().presentation().raster_state().scissor();
            std::cerr << "AVATAR_PASS present=" << frame.present << " draws=" << frame_draws << " viewport="
                      << v.x << ',' << v.y << ',' << v.width << ',' << v.height << ',' << v.minDepth << ',' << v.maxDepth
                      << " scissor=" << s.left << ',' << s.top << ',' << s.right << ',' << s.bottom << '\n';
        }
    }
}
}

// SFR_FRAME_LIMIT=<fps>: at most that many presents a second. The title
// steps a race a sixtieth of a second per frame and does not wait for the
// display there, so a race that runs faster than 60 fps (drawing every
// second frame, SFR_RENDER_EVERY) runs faster than real time. The wait
// releases the execution permit. Off by default: tests want speed.
static double limit_frame_rate() {
    static const double fps=[]{ const char* t=std::getenv("SFR_FRAME_LIMIT"); return t?std::strtod(t,nullptr):0.0; }();
    if(fps<=0) return 0;
    using clock=std::chrono::steady_clock;
    static const auto period=std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0/fps));
    static clock::time_point next{};
    const auto now=clock::now();
    if(next==clock::time_point{} || now>next+4*period) next=now;  // start, or far behind: no catching up
    const bool waited=now<next;
    if(waited) {
        struct Until { clock::time_point at; } until{next};
        sfr::frame_cap_wait([](void* argument) {
            const auto at=static_cast<Until*>(argument)->at;
            // Sleep to within about a millisecond (the sleep granularity), then yield.
            while(clock::now()+std::chrono::milliseconds(2)<at) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            while(clock::now()<at) std::this_thread::yield();
        },&until,std::chrono::duration_cast<std::chrono::nanoseconds>(next-now).count());
    }
    next+=period;
    return waited?std::chrono::duration<double,std::milli>(clock::now()-now).count():0.0;
}

// The original saves viewport/scissor, binds the back buffer as RT0, resolves
// it into the front buffer, restores the saved state and swaps the front buffer
// (VdSwap/VdPersistDisplay). Viewport, scissor and RT0 end unchanged.
namespace sfr { std::atomic<uint32_t> present_count{0}; std::atomic<uint32_t> say_done_present{0}; }
namespace sfr { bool photo_mode_active() { return photo_live::on.load(std::memory_order_relaxed); } }
// Time base for the present log (seconds since the runtime started).
static const auto process_start=std::chrono::steady_clock::now();
// GPU completion callbacks (InsertCallback) waiting for the frame's end.
static std::vector<std::pair<uint32_t,uint32_t>> frame_callbacks;

// The plain race loading screen (Issue #365, game_patches.cpp): whether it is
// up, and whether a draw made now is left out (all but Now Loading).
namespace sfr { bool plain_race_loading_screen(); bool plain_race_loading_hides_draw(); bool plain_race_loading_take_now_loading(); }

SFR_GRAPHICS_HOST_HOOK(sub_824E65A0) {
    sfr::enter_function(ctx,"sub_824E65A0",0x824E65A0);
    // Preload in the menu; actual geometry is drawn in the Avatar's pass.
    graphics().presentation().prepare_player_model();
    save_screenshot();
    photo_present();
    take_screenshots();
    trace_flat_frames();
    // Submitting the frame and waiting for it: what the CPU spends beyond
    // recording, which is where a GPU-bound frame shows up.
    const auto present_start=std::chrono::steady_clock::now();
    {
        // A frame of more than a quarter of a second, always: a player who
        // saw the game stall has where and when in game.log without having
        // turned detailed metrics on (SFR_FRAME_METRICS). At most 200 lines.
        static std::chrono::steady_clock::time_point previous{};
        static uint32_t told=0;
        if(previous!=std::chrono::steady_clock::time_point{} && told<200) {
            const double ms=std::chrono::duration<double,std::milli>(present_start-previous).count();
            if(ms>250.0) {
                ++told;
                const bool racing=sfr::active_memory && sfr::active_memory->readable(0x83E52F8C,4) &&
                                  sfr::active_memory->load<uint32_t>(0x83E52F8C)!=0;
                std::cerr << "NATIVE_SLOW_FRAME present=" << sfr::present_count.load() << " ms=" << ms
                          << " racing=" << racing << '\n';
            }
        }
        previous=present_start;
    }
    sfr::note_frame_presented();  // for the window's title
    // The achievement notification and page (Issue #288): input, timing.
    sfr::AchievementOverlay::instance().poll(
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), sfr::present_count.load());
    // The World Grand Prix pages (Issue #479).
    sfr::grand_prix_present(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    const bool frame_drawn=rendering_this_frame();
    // SFR_RACE_PACING=1 (testing): how evenly a race's drawn frames were
    // presented, every 1200 of them.
    static const bool race_pacing=std::getenv("SFR_RACE_PACING")!=nullptr;
    if(race_pacing && frame_drawn && sfr::active_memory->load<uint32_t>(0x83E52F8C)) {
        static std::vector<float> intervals;
        static std::chrono::steady_clock::time_point previous{};
        if(previous!=std::chrono::steady_clock::time_point{})
            intervals.push_back(std::chrono::duration_cast<std::chrono::duration<float,std::milli>>(present_start-previous).count());
        previous=present_start;
        if(intervals.size()>=1200) {
            std::sort(intervals.begin(),intervals.end());
            const auto at=[&](double share){ return intervals[size_t(share*double(intervals.size()-1))]; };
            std::cerr << "RACE_PACING p50=" << at(.5) << " p95=" << at(.95) << " p99=" << at(.99) << " max=" << intervals.back() << "\n";
            intervals.clear();
        }
    }
    // The plain race loading screen (Issue #365, plain_race_loading.h). The
    // player's controller, keyboard and touch controls read as at rest while
    // it is up: nothing of the practice they would move is shown.
    const bool plain_screen=sfr::plain_race_loading_screen();
    sfr::set_loading_input_held(plain_screen);
    if(frame_drawn) {
        // A frame showing Now Loading goes to the window's corner; the black
        // frames of the screen fill a wider window.
        const bool now_loading=sfr::plain_race_loading_take_now_loading();
        graphics().presentation().set_corner_anchor(sfr::plain_loading::corner_anchored(plain_screen,now_loading));
        graphics().set_plain_loading_screen(plain_screen,now_loading);
        if(sfr::NativePresentation::wants_race_frames() && sfr::active_memory) {
            auto& memory=*sfr::active_memory;
            graphics().presentation().note_race_frame(sfr::interp::race_running([&](uint64_t address,uint32_t width)->std::optional<uint32_t> {
                if(!memory.readable(address,width)) return std::nullopt;
                return width==1?uint32_t(memory.load<uint8_t>(address)):memory.load<uint32_t>(address);
            }));
        }
        graphics().present_front_buffer(ctx.r3.u32);
        // SFR_TEST_RACE_DRAW_MS=<ms> (testing): each drawn race frame takes that
        // much longer, as on a device whose GPU cannot keep 60 fps.
        static const int draw_delay=[]{ const char* t=std::getenv("SFR_TEST_RACE_DRAW_MS"); return t?std::atoi(t):0; }();
        if(draw_delay>0 && sfr::active_memory->load<uint32_t>(0x83E52F8C))
            std::this_thread::sleep_for(std::chrono::milliseconds(draw_delay));
    }
    const double present_ms=
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-present_start).count();
    // The window belongs to this thread (CreateDevice ran here): handle its
    // messages every frame so Windows does not mark it unresponsive, and end
    // the run when the player closes it.
    graphics().presentation().pump_events();
    // A race with frame skipping paces itself (RaceFrameSkip): the cap would
    // also hold its undrawn frames to a sixtieth of a second, and the race
    // could then never catch up.
    double pacing_ms=0;
    bool race_paced=false;
    {
        // Once, for a bug report: which frame skipping the run uses.
        static const bool told=[]{
            std::cerr << "RACE_FRAMESKIP mode=" << sfr::race_frameskip_name(sfr::race_frameskip_mode()) << '\n';
            if(sfr::race_step_rate()!=60) std::cerr << "RACE_STEP_RATE rate=" << sfr::race_step_rate() << char(10);
            return true;
        }();
        (void)told;
    }
    if(sfr::race_frameskip_enabled()) {
        // SFR_RACE_FRAMESKIP=2 (Always when behind): race_frame_clock.h skip_slow.
        static sfr::RaceFrameSkip skip(4,sfr::race_frameskip_mode()==sfr::RaceFrameskipMode::always,1'000'000'000/sfr::race_step_rate());
        // SFR_TEST_RACE_FRAME_MS=<ms> (testing): every race frame, drawn or
        // not, takes that much longer, as on a phone whose cores run the
        // game's own work slower (with SFR_TEST_RACE_DRAW_MS, a Pixel 10a's
        // undrawn ~17 ms and drawn ~35 ms race frames on an AYN Thor).
        static const int frame_delay=[]{ const char* t=std::getenv("SFR_TEST_RACE_FRAME_MS"); return t?std::atoi(t):0; }();
        if(frame_delay>0 && sfr::active_memory->load<uint32_t>(0x83E52F8C))
            std::this_thread::sleep_for(std::chrono::milliseconds(frame_delay));
        static uint64_t skipped=0,frames=0,race_start=0;
        const bool racing=sfr::active_memory->load<uint32_t>(0x83E52F8C)!=0;
        const uint64_t now=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto decision=skip.next(now,racing);
        const bool draw=decision.draw;
        draw_this_race_frame.store(draw,std::memory_order_relaxed);
        race_paced=racing;
        if(racing && decision.wait_ns) {
            const auto until=std::chrono::steady_clock::now()+std::chrono::nanoseconds(decision.wait_ns);
            struct Until { std::chrono::steady_clock::time_point at; } wait{until};
            sfr::frame_cap_wait([](void* argument) {
                const auto at=static_cast<Until*>(argument)->at;
                while(std::chrono::steady_clock::now()+std::chrono::milliseconds(2)<at)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                while(std::chrono::steady_clock::now()<at) std::this_thread::yield();
            },&wait,int64_t(decision.wait_ns));
            pacing_ms=double(decision.wait_ns)/1e6;
        }
        if(!racing) race_start=0;
        if(racing) {
            if(!race_start) { race_start=now; frames=skipped=0; }
            ++frames;
            skipped+=draw?0:1;
            // Every 600 race frames: how many were run without being drawn, and
            // the race's frames against real time (1 keeps the console's speed).
            if(frames%600==0) {
                const double seconds=double(now-race_start)*1e-9;
                std::cerr << "RACE_FRAMESKIP frames=" << frames << " skipped=" << skipped
                          << " speed=" << (seconds>0 ? double(frames)/sfr::race_step_rate()/seconds : 0.0) << " resyncs=" << skip.resyncs()
                          << " blocked=" << skip.blocked() << " undrawn_ms=" << skip.undrawn_ns()/1e6
                          << " drawn_ms=" << skip.drawn_ns()/1e6 << '\n';
            }
        }
    }
    if(!race_paced) pacing_ms=limit_frame_rate();
    sfr::flush_main_wait_trace(sfr::present_count.load());
    if(graphics().presentation().close_requested())
        throw sfr::RuntimeStop("window-closed",0,"the game window was closed");
    // The frame's commands have completed: run its callbacks here, as the
    // GPU interrupt would before the next frame. (The movie player keeps at
    // most three frames in flight and otherwise waits for these callbacks.)
    const auto callbacks=std::exchange(frame_callbacks,{});
    for(const auto& [routine,argument]:callbacks) {
        PPCContext saved=ctx;
        ctx.r3.u64=argument;
        sfr::call_indirect(ctx,base,routine);
        ctx=saved;
    }
    const auto frame_end=std::chrono::steady_clock::now();
    static auto previous_frame_end=frame_end;
    const double frame_ms=std::chrono::duration<double,std::milli>(frame_end-previous_frame_end).count();
    previous_frame_end=frame_end;
    sfr::report_frame_work(frame_ms-pacing_ms);  // performance_hint.h (SFR_PERF_HINT)
#if defined(__ANDROID__) || defined(_WIN32)
    {   // host_thread_stats.h: the main and render threads' time and cores
        static sfr::HostThreadWindow threads;
#ifdef __ANDROID__
        const auto& speed=sfr::core_plan_detail::system_speeds().speed;
#else
        static const long speed[64]={};  // Windows: cores are not told apart
#endif
        const std::string line=threads.frame(sfr::present_count.load(),frame_ms-pacing_ms,frame_drawn,
                                             double(quiet_draw_ns.exchange(0,std::memory_order_relaxed))/1e6,
                                             double(quiet_record_ns.exchange(0,std::memory_order_relaxed))/1e6,
                                             speed);
        if(!line.empty()) std::cerr << line;
    }
#endif
    {   // host_core_plan.h: placement the system reset (a trip out of the app), about once a second
        static unsigned placement_frames=0;
        if(++placement_frames>=60) {
            placement_frames=0;
            const std::string line=sfr::restore_placement();
            if(!line.empty()) std::cerr << line << " frame=" << sfr::present_count.load() << '\n';
        }
    }
    {   // SFR_GRAPHICS_LOCK_STATS (diagnostic_main.cpp)
        static unsigned lock_frames=0;
        if(++lock_frames==120) {
            const std::string line=sfr::graphics_lock_report(sfr::present_count.load(),lock_frames);
            if(!line.empty()) std::cerr << line;
            lock_frames=0;
        }
    }
    // Consume counters even in quiet mode so observation never changes their
    // frame boundaries. Only detailed mode formats the large diagnostic line.
    sfr::NativePresentation::pass_trace_frame(sfr::present_count.load()+1);
    const auto pipeline_work=graphics().renderer().take_pipeline_work();
    const auto execution_work=sfr::take_guest_execution_timings();
    const auto queued_ns=sfr::GuestExecution::main_thread_ready_wait_ns.exchange(0,std::memory_order_relaxed);
    const auto blocked_ns=sfr::GuestExecution::main_thread_blocked_ns.exchange(0,std::memory_order_relaxed);
    const auto gpu_ns=sfr::main_gpu_wait_ns.exchange(0,std::memory_order_relaxed);
#ifdef __ANDROID__
    // Quiet Android runs still provide useful phone-export evidence. Reuse
    // measurements already collected above; never enable per-draw profiling.
    // These are guest frame intervals and CPU wall times, not GPU timestamps.
    if(!frame_metrics && frame_ms>0.0) {
        struct Summary {
            unsigned frames=0, rendered=0;
            double elapsed=0, maximum=0, present=0, pacing=0, queued=0, blocked=0, gpu_wait=0;
            double pipelines=0, textures=0, draws=0;
        };
        static Summary summary;
        ++summary.frames;
        summary.rendered+=rendering_this_frame()?1:0;
        summary.elapsed+=frame_ms;
        summary.maximum=std::max(summary.maximum,frame_ms);
        summary.present+=present_ms;
        summary.pacing+=pacing_ms;
        summary.queued+=double(queued_ns)/1e6;
        summary.blocked+=double(blocked_ns)/1e6;
        summary.gpu_wait+=double(gpu_ns)/1e6;
        summary.pipelines+=pipeline_work.milliseconds;
        summary.textures+=pipeline_work.texture_milliseconds;
        summary.draws+=frame_draws;
        if(summary.frames>=120) {
            const double count=summary.frames;
            std::ostringstream log;
            log << "NATIVE_FRAME_SUMMARY frame=" << sfr::present_count.load()
                << " seconds=" << std::chrono::duration<double>(frame_end-process_start).count()
                << " frames=" << summary.frames << " rendered=" << summary.rendered
                << " interval_ms=" << summary.elapsed << " guest_fps=" << count*1000.0/summary.elapsed
                << " avg_ms=" << summary.elapsed/count << " max_ms=" << summary.maximum
                << " present_avg_ms=" << summary.present/count << " pacing_avg_ms=" << summary.pacing/count
                << " main_queued_avg_ms=" << summary.queued/count << " main_blocked_avg_ms=" << summary.blocked/count
                << " gpu_wait_avg_ms=" << summary.gpu_wait/count << " pipeline_total_ms=" << summary.pipelines
                << " texture_total_ms=" << summary.textures << " draws_avg=" << summary.draws/count << '\n';
            std::cerr << log.str();
            summary={};
        }
    }
#endif
    // SFR_WATCH_TRACE=1: every 600 presents, the guest pages behind the
    // latest page-protection faults (GuestMemory::direct_guest_access).
    static const bool watch_trace=[]{ const char* t=std::getenv("SFR_WATCH_TRACE"); return t && *t=='1'; }();
    if(watch_trace && sfr::present_count%600==0) {
        std::map<uint32_t,uint32_t> pages;
        for(const auto& page:sfr::GuestMemory::fault_pages) if(const uint32_t p=page.load(std::memory_order_relaxed)) ++pages[p];
        std::cerr << "WATCH_FAULT_PAGES" << std::hex;
        for(const auto& [page,count]:pages) std::cerr << " 0x" << page << ':' << std::dec << count << std::hex;
        std::cerr << std::dec << '\n';
    }
    if(frame_metrics) {
    uint64_t main_ready_ns=execution_work[0].main_ready_unowned_ns;
    for(const auto ns:execution_work[0].main_ready_by_owner_ns) main_ready_ns+=ns;
    std::ostringstream present_log;
    present_log << "NATIVE_PRESENT source=0x824e65a0 device=0x" << std::hex << ctx.r3.u32
              << " lr=0x" << ctx.lr << std::dec << " frame=" << sfr::present_count.load() << " draws=" << frame_draws
              << " textured=" << frame_textured_draws << " foreign=" << foreign_draws
              << " vertex_bytes=" << frame_vertex_bytes << " cached_draws=" << frame_cached_draws
              << " indexed_draws=" << frame_indexed_draws << " kept_index_draws=" << frame_kept_index_draws
              << " vertex_cached_bytes=" << frame_vertex_cached_bytes << " vertex_swap_bytes=" << frame_vertex_swap_bytes
              << " vertex_repack_bytes=" << frame_vertex_repack_bytes
              << " vertex_swap_ms=" << frame_vertex_swap_ms << " vertex_repack_ms=" << frame_vertex_repack_ms
              << " gathered_draws=" << frame_gathered_draws << " gathered_bytes=" << frame_gathered_bytes
              << " biggest=" << frame_biggest_draw
              << " streams=" << frame_streams.size() << " stream_bytes=" << frame_stream_bytes
              << " indices=" << frame_indices << " index_ms=" << frame_index_ms << " cut_ms=" << frame_cut_ms
              << " gather_ms=" << frame_gather_ms << " constants_ms=" << frame_constants_ms
              << " record_ms=" << frame_record_ms << " draw_ms=" << frame_draw_ms
              << " pipelines=" << pipeline_work.created << " pipeline_ms=" << pipeline_work.milliseconds
              << " ring_flushes=" << pipeline_work.ring_flushes
              << " resolve_copies=" << pipeline_work.resolve_copies
              << " resolve_swaps=" << pipeline_work.resolve_swaps
              << " texture_rewrites_same=" << pipeline_work.texture_rewrites_same
              << " descriptor_sets=" << pipeline_work.descriptor_sets
              << " descriptor_writes=" << pipeline_work.descriptor_writes
              << " descriptor_binds=" << pipeline_work.descriptor_binds
              << " descriptor_ms=" << pipeline_work.descriptor_milliseconds
              << " watch_faults=" << sfr::GuestMemory::watch_faults.exchange(0, std::memory_order_relaxed)
              << " constant_upload_bytes=" << pipeline_work.constant_upload_bytes
              << " constant_reusable_bytes=" << pipeline_work.constant_reusable_bytes
              << " constant_saved_bytes=" << pipeline_work.constant_saved_bytes
              << " upload_submissions=" << pipeline_work.upload_submissions
              << " upload_wait_ms=" << pipeline_work.upload_wait_ms
              << " upload_peak_bytes=" << pipeline_work.upload_peak_bytes
              << " upload_budget_drains=" << pipeline_work.upload_budget_drains
              << " textures=" << pipeline_work.textures << " texture_ms=" << pipeline_work.texture_milliseconds
              << " texture_mb=" << double(pipeline_work.texture_bytes) / (1024.0 * 1024.0)
              << " frame_ms=" << frame_ms << " pacing_ms=" << pacing_ms
              << " present_ms=" << present_ms << " main_queued_ms="
              << double(queued_ns)/1e6
              << " main_blocked_ms="
              << double(blocked_ns)/1e6
              << " gpu_wait_ms=" << double(gpu_ns)/1e6
              << " holders=" << permit_holders(execution_work[0].held_ns)
              << " main_ready_ms=" << double(main_ready_ns)/1e6
              << " main_ready_unowned_ms=" << double(execution_work[0].main_ready_unowned_ns)/1e6
              << " main_blockers=" << permit_holders(execution_work[0].main_ready_by_owner_ns);
#ifdef _WIN32
    present_log << " host_cpu=" << GetCurrentProcessorNumber();
#endif
    for(size_t core=0;core<6;++core)
        present_log << " core" << core << "_holders=" << permit_holders(execution_work[core+1].held_ns);
    // [83E52F8C] is the title's race flag (docs/pad-menus.md): a benchmark
    // (scripts/benchmark.ps1) measures only the frames of a race.
    const bool racing=sfr::active_memory && sfr::active_memory->readable(0x83E52F8C,4) &&
                      sfr::active_memory->load<uint32_t>(0x83E52F8C)!=0;
    // Seconds to a tenth of a millisecond, however long the run.
    present_log << " racing=" << racing << " presented=1 seconds=" << std::fixed << std::setprecision(4)
              << std::chrono::duration<double>(frame_end-process_start).count() << '\n';
    std::cerr << present_log.str();
    } else if(sfr::present_count.load()%300==0) {
        // A bounded liveness record, not a consecutive-frame benchmark sample;
        // its seconds give the frame rate of normal play, which the detailed
        // metrics' own timers slow down (about 1 ms a race frame on a Thor).
        const bool racing=sfr::active_memory && sfr::active_memory->readable(0x83E52F8C,4) &&
                          sfr::active_memory->load<uint32_t>(0x83E52F8C)!=0;
        std::cerr << "NATIVE_FRAME_HEARTBEAT frame=" << sfr::present_count.load()
                  << " draws=" << frame_draws << " detailed_metrics=0 racing=" << racing << " seconds="
                  << std::fixed << std::setprecision(4)
                  << std::chrono::duration<double>(std::chrono::steady_clock::now()-process_start).count()
                  << std::defaultfloat << '\n';
    }
    if(sfr::interp::pairing_enabled() && sfr::active_memory) {
        auto& memory=*sfr::active_memory;
        const bool racing=sfr::interp::race_running([&](uint64_t address,uint32_t width)->std::optional<uint32_t> {
            if(!memory.readable(address,width)) return std::nullopt;
            return width==1?uint32_t(memory.load<uint8_t>(address)):memory.load<uint32_t>(address);
        });
        frame_pairing().present(racing,std::cerr);
    }
    if(sfr::active_memory) draw_capture::at_present(frame_draws,*sfr::active_memory);
    frame_draws=frame_textured_draws=foreign_draws=0;
    frame_vertex_bytes=0;
    frame_vertex_cached_bytes=frame_vertex_swap_bytes=frame_vertex_repack_bytes=0;
    frame_vertex_swap_ms=frame_vertex_repack_ms=0;
    frame_cached_draws=0;
    frame_kept_index_draws=frame_indexed_draws=0;
    frame_gathered_draws=frame_gathered_bytes=0;
    sfr::active_memory->advance_write_epoch();  // vertex_cache's frames
    frame_biggest_draw=0;
    frame_streams.clear();
    frame_stream_bytes=0;
    frame_indices=0;
    frame_index_ms=frame_cut_ms=frame_gather_ms=0;
    frame_constants_ms=frame_record_ms=frame_draw_ms=0;
    ++sfr::present_count;
    // SFR_MEMORY_DUMP=P1,P2,... (investigation): at those presents, every
    // readable guest page from 0x40000000 up (heaps, stacks, the image's data,
    // physical allocations) goes to out/memdump-P.bin as (big-endian u32
    // address, 4096 bytes) records, for finding game state by comparing dumps.
    static const std::vector<uint32_t> dumps=[]{
        std::vector<uint32_t> at;
        if(const char* t=std::getenv("SFR_MEMORY_DUMP"))
            for(const char* p=t; *p; ) { char* end; at.push_back(uint32_t(std::strtoul(p,&end,10))); p=*end?end+1:end; }
        return at;
    }();
    if(!dumps.empty() && std::find(dumps.begin(),dumps.end(),sfr::present_count.load())!=dumps.end()) {
        const auto& memory=*sfr::active_memory;
        std::ofstream out("out/memdump-"+std::to_string(sfr::present_count.load())+".bin",std::ios::binary);
        for(uint64_t page=0x40000000; page<0x100000000ull; page+=4096) {
            if(!memory.readable(page,4096)) continue;
            const uint8_t address[4]={uint8_t(page>>24),uint8_t(page>>16),uint8_t(page>>8),uint8_t(page)};
            out.write(reinterpret_cast<const char*>(address),4);
            out.write(reinterpret_cast<const char*>(memory.base()+page),4096);
        }
        std::cerr<<"MEMORY_DUMP present="<<sfr::present_count.load()<<'\n';
    }
    // SFR_POKE=addr=value@present,... (testing): stores the big-endian word at
    // the hex guest address when that present is reached, e.g. to fill a
    // mission's ring counter so a scripted Grand Prix can go on.
    struct Poke { uint32_t address, value, present; };
    static const std::vector<Poke> pokes=[]{
        std::vector<Poke> list;
        if(const char* t=std::getenv("SFR_POKE"))
            for(const char* p=t; *p; ) {
                char* end;
                Poke poke{};
                poke.address=uint32_t(std::strtoul(p,&end,16)); if(*end!='=') break;
                poke.value=uint32_t(std::strtoul(end+1,&end,10)); if(*end!='@') break;
                poke.present=uint32_t(std::strtoul(end+1,&end,10));
                list.push_back(poke);
                p=*end?end+1:end;
            }
        return list;
    }();
    for(const auto& poke:pokes)
        if(poke.present==sfr::present_count.load() && sfr::active_memory->readable(poke.address,4)) {
            sfr::active_memory->store<uint32_t>(poke.address,poke.value);
            std::cerr<<"POKE address=0x"<<std::hex<<poke.address<<std::dec<<" value="<<poke.value<<'\n';
        }
    // SFR_PRESENT_LIMIT=N ends the run after N presents (debugging aid).
    static const uint32_t limit=[]{ const char* t=std::getenv("SFR_PRESENT_LIMIT"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
    if(limit && sfr::present_count>=limit)
        throw sfr::RuntimeStop("present-limit",limit,"SFR_PRESENT_LIMIT reached");
    // SFR_PRESENT_LIMIT_AFTER_SAY=N ends the run N presents after the last
    // SFR_SAY word: with the script stretched to the wall clock the race starts
    // at a present that depends on the PC's speed, so a fixed limit can't be set.
    static const uint32_t after_say=[]{ const char* t=std::getenv("SFR_PRESENT_LIMIT_AFTER_SAY"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
    const uint32_t said_at=sfr::say_done_present.load();
    if(after_say && said_at && uint32_t(sfr::present_count.load()-said_at)>=after_say)
        throw sfr::RuntimeStop("present-limit",after_say,"SFR_PRESENT_LIMIT_AFTER_SAY reached");
    // SFR_PRESENT_LIMIT_RACING=N ends the run at the Nth present of a race (the
    // title's race flag, as racing= above): unlike a limit after the last word,
    // the loading screen is not counted, so every run races as many frames.
    static sfr::RacePresentLimit racing_limit([]{ const char* t=std::getenv("SFR_PRESENT_LIMIT_RACING"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }());
    if(racing_limit.reached(sfr::active_memory && sfr::active_memory->readable(0x83E52F8C,4) &&
                            sfr::active_memory->load<uint32_t>(0x83E52F8C)!=0))
        throw sfr::RuntimeStop("present-limit",racing_limit.counted(),"SFR_PRESENT_LIMIT_RACING reached");
}

// DrawVerticesUP(device, primitive, vertex count, data, stride). The original
// flushes dirty state as Xenos packets, copies the vertices inline into the
// command buffer and appends a draw. The device shadow mirrors those GPU
// registers, so the native draw reads its state from the same fields.
// Shared native draw: count vertices of stride bytes (guest byte order).
// The x/y bounds of a draw's positions (the first two floats of each
// vertex), read from the title's own big-endian vertices. The host copy the
// draw keeps (NativeDraw::vertices) is in the renderer's upload ring or a
// kept vertex buffer, write-combined memory that is fast to write and very
// slow to read: on a frame wider than 16:9 every draw onto the back buffer
// was scanned there to find a full-screen quad, and a Vulkan race at 21:9
// spent about 14 ms a frame on it (D3D12 about 1.4 ms).
struct VertexBounds { float lo[2]={1e30f,1e30f}, hi[2]={-1e30f,-1e30f}; };
static VertexBounds vertex_bounds(std::span<const uint8_t> vertices, uint32_t stride, uint32_t count) {
    VertexBounds bounds;
    for(uint32_t v=0;v<count;++v) {
        uint32_t words[2];
        std::memcpy(words,vertices.data()+size_t(v)*stride,8);
        for(int a=0;a<2;++a) {
            const float value=std::bit_cast<float>(__builtin_bswap32(words[a]));
            bounds.lo[a]=(std::min)(bounds.lo[a],value);
            bounds.hi[a]=(std::max)(bounds.hi[a],value);
        }
    }
    return bounds;
}

// The race HUD's corner pieces, by the title function that draws them
// (race_hud_owners.h). -1 left edge, +1 right edge, race_hud_by_half, or 0:
// stays in the middle.
constexpr int race_hud_by_half=sfr::race_hud::by_half;
static int race_hud_side(const sfr::GuestMemory& memory, uint32_t sp, bool two_players) {
    // Each frame keeps its caller's link register 8 below the caller's stack pointer.
    uint32_t frame=sp;
    for(int depth=0;depth<12 && frame && memory.readable(frame,4);++depth) {
        const uint32_t caller=memory.load<uint32_t>(frame);
        if(!caller || caller<=frame || !memory.readable(caller-8,4)) return 0;
        const uint32_t site=memory.load<uint32_t>(caller-8);
        frame=caller;
        if(!sfr::race_hud::generic(site)) return sfr::race_hud::owner_side(site,two_players);
    }
    return 0;
}

// Photo mode's part of a draw (photo_mode.h), while it is up: the draw's
// constants moved to the free camera, or true to leave the draw out (the
// HUD and the pause menu). His rules (photo_probe.h, raw_draw.cpp): only
// draws onto targets of the frame's own size move (a shadow map's light
// camera stays). Left out, on the back buffer or a surface of its size (the
// pause menu's top bar is drawn into one): 2D (pixel-space, with no viewport
// transform, or an orthographic projection) and the pause ring (3D, but
// through a camera of its own, photo::Result::own_camera), unless it is a
// quad over the whole screen (a fade, a flash) or samples a resolved frame
// (the scene's composite).
static bool photo_draw(sfr::NativeDraw& draw, const sfr::NativeShader& vs, const sfr::NativeShader& ps,
                       uint32_t device, std::span<const uint8_t> vertices, uint32_t stride, uint32_t caller) {
    using namespace ::sfr;
    photo::Offset offset;
    {
        std::lock_guard lock(photo_live::mutex);
        if(!photo_live::active) return false;
        offset=photo_live::offset;
    }
    auto& memory=*active_memory;
    auto& counts=photo_live::counts;
    const auto& presentation=graphics().presentation();
    // Plain copies: clang 15 (the Linux build) can't use a structured binding in a lambda.
    const auto [logical_width,logical_height]=presentation.target_logical_size();
    const auto target_width=logical_width;
    const auto target_height=logical_height;
    const bool frame_size=!presentation.target_is_surface() ||
        (target_width==presentation.width() && target_height==presentation.height());
    const uint32_t primary=draw.shared.texture_2d[0];
    const bool samples_resolve=primary && graphics().renderer().is_resolved_texture(primary);
    bool fullscreen=false;
    if(draw.vertex_count>=3 && draw.stride>=8 && draw.stride<=32 && stride>=8 &&
       vertices.size()>=size_t(draw.vertex_count)*stride) {
        const auto [low,high]=vertex_bounds(vertices,stride,draw.vertex_count);
        const auto lo=low;
        const auto hi=high;
        const auto covers=[&](float w,float h) { return lo[0]<=40.0f && hi[0]>=w-40.0f && lo[1]<=40.0f && hi[1]>=h-40.0f; };
        fullscreen=covers(float(aspect::title_layout_width),float(aspect::title_layout_height)) ||
                   covers(float(target_width),float(target_height));
    }
    const bool hide_overlay=frame_size && !fullscreen && !samples_resolve;
    // SFR_PHOTO_TRACE=1: each draw of the first frame in photo mode.
    static const bool trace=[]{ const char* t=std::getenv("SFR_PHOTO_TRACE"); return t && *t=='1'; }();
    const auto note=[&](const char* what) {
        if(!trace || photo_live::traced!=1) return;
        std::cerr << "PHOTO_DRAW " << what << " caller=0x" << std::hex << caller << " target=0x"
                  << memory.load<uint32_t>(uint64_t(device)+0x3148) << std::dec << " vte="
                  << (memory.load<uint32_t>(uint64_t(device)+10572)&0x3F) << " size=" << target_width << 'x' << target_height
                  << " surface=" << presentation.target_is_surface() << " full=" << fullscreen << " resolve=" << samples_resolve
                  << " count=" << draw.vertex_count << '\n';
    };
    // PA_CL_VTE_CNTL (+10572) without the viewport transform: pixel-space 2D.
    if(!(memory.load<uint32_t>(uint64_t(device)+10572)&0x3F)) {
        if(hide_overlay) { ++counts.hidden; note("hidden"); return true; }
        ++counts.kept_2d;
        note("kept_2d");
        return false;
    }
    if(!frame_size) { ++counts.offscreen; note("offscreen"); return false; }
    if(!vs.interp_constants) { ++counts.no_table; note("no_table"); return false; }
    // A shader's slots, once: the hash for his verified shadow projectors,
    // and only the registers its translation reads.
    static std::unordered_map<const ShaderCacheEntry*,photo::Slots> known;
    const auto slots_of=[](const NativeShader& shader) -> const photo::Slots& {
        auto found=known.find(shader.entry);
        if(found!=known.end()) return found->second;
        const uint64_t hash=photo::xxh64(shader.entry->source);
        photo::Slots s=shader.interp_constants ? photo::slots(*shader.interp_constants,hash) : photo::Slots{};
        if(shader.constant_runs) {
            std::vector<photo::Slot> used;
            for(const auto& run:*shader.constant_runs) used.push_back({run.first,run.count});
            photo::keep_used(s,used);
        }
        if(s.shadow_projector.count)
            std::cerr << "PHOTO_MODE shadow_projector hash=" << std::hex << hash << std::dec << " first="
                      << s.shadow_projector.first << '\n';
        return known.emplace(shader.entry,s).first->second;
    };
    const auto to_host=[](std::span<const uint8_t> from, float* bank) {
        for(size_t i=0;i<1024;++i) {
            uint32_t word;
            std::memcpy(&word,from.data()+4*i,4);
            bank[i]=std::bit_cast<float>(__builtin_bswap32(word));
        }
    };
    const auto to_guest=[](const float* bank, std::array<uint8_t,4096>& out) {
        for(size_t i=0;i<1024;++i) {
            const uint32_t word=__builtin_bswap32(std::bit_cast<uint32_t>(bank[i]));
            std::memcpy(out.data()+4*i,&word,4);
        }
    };
    if(draw.vertex_constants_source.size()!=4096 || draw.pixel_constants_source.size()!=4096) { ++counts.unknown; return false; }
    float bank[1024];
    to_host(draw.vertex_constants_source,bank);
    switch(photo::patch(slots_of(vs),offset,bank,photo_live::scene)) {
    case photo::Result::screen_space:
    case photo::Result::own_camera:  // the pause ring: a 3D menu with its own camera
        if(hide_overlay) { ++counts.hidden; note("hidden"); return true; }
        ++counts.kept_2d;
        note("kept_2d");
        return false;
    case photo::Result::unknown:
        ++counts.unknown;
        note("unknown");
        if(trace && photo_live::traced==1) {
            const auto& s=slots_of(vs);
            std::cerr << "PHOTO_UNKNOWN mv=" << s.mv.first << '+' << s.mv.count << " mvp=" << s.mvp.first << '+' << s.mvp.count
                      << " bones=" << s.bones.count << " proj=" << s.projection.count << " scene=" << photo_live::scene.valid;
            if(s.mvp.count==4) {
                std::cerr << " mvp=";
                for(int i=0;i<16;++i) std::cerr << bank[4*s.mvp.first+i] << (i<15?",":"");
            }
            std::cerr << " names=";
            for(const auto& c:*vs.interp_constants) std::cerr << c.name << ':' << c.first << '+' << c.count << ';';
            std::cerr << '\n';
        }
        return false;
    case photo::Result::moved:
        break;
    }
    ++counts.moved;
    note("moved");
    // The renderer swaps the constants from where the source says.
    static thread_local std::array<uint8_t,4096> vertex_out, pixel_out;
    to_guest(bank,vertex_out);
    draw.vertex_constants_source=std::span<const uint8_t>(vertex_out);
    if(ps.interp_constants) {
        const auto& pixel=slots_of(ps);
        if(pixel.dirs[0].count || pixel.dirs[1].count || pixel.dirs[2].count) {
            float pixel_bank[1024];
            to_host(draw.pixel_constants_source,pixel_bank);
            if(photo::patch_dirs(pixel,offset,pixel_bank)) {
                to_guest(pixel_bank,pixel_out);
                draw.pixel_constants_source=std::span<const uint8_t>(pixel_out);
            }
        }
    }
    return false;
}

static bool native_draw(PPCContext& ctx, uint32_t source, uint32_t device, uint32_t primitive,
                        uint32_t count, std::span<const uint8_t> vertices, uint32_t stride,
                        std::span<const uint32_t> indices={}, int32_t base_vertex_location=0,
                        uint32_t source_physical=0, const plume::RenderBuffer* index_buffer=nullptr,
                        uint32_t index_count=0, bool cached_only=false) {
    auto& memory=*sfr::active_memory;
    if(skip_draws() || !rendering_this_frame()) return true;
    // The plain race loading screen (Issue #365, game_patches.cpp) shows only Now Loading.
    if(sfr::plain_race_loading_hides_draw()) return true;
    // Everything a draw costs beside reading its indices and vertices.
    const auto draw_start=metrics_clock();
    struct DrawTimer {
        uint64_t start;
#if defined(__ANDROID__) || defined(_WIN32)
        // HOST_THREADS draw_ms, on in quiet runs too: one draw in
        // quiet_draw_sampling is timed and counted that many times
        // (quiet_draw_sampled), as four clock reads a draw cost the main
        // thread of an AYN Thor race about 0.5 ms a frame.
        uint64_t quiet_start=(quiet_draw_sampled=++quiet_draw_index%quiet_draw_sampling==0) ? sfr::host_monotonic_ns() : 0;
#endif
        ~DrawTimer() {
            if(frame_metrics) frame_draw_ms+=metrics_ms_since(start);
#if defined(__ANDROID__) || defined(_WIN32)
            if(quiet_start)
                quiet_draw_ns.fetch_add((sfr::host_monotonic_ns()-quiet_start)*quiet_draw_sampling,std::memory_order_relaxed);
#endif
        }
    } draw_timer{draw_start};
    if(device!=sfr::GuestGraphics::device_address) throw sfr::RuntimeStop("native-draw",device,"draw on a non-native device");
    // Reused: its two constant arrays are four kilobytes each, and zeroing
    // them and rebuilding the element list for every draw is a frame's worth
    // of work at eight hundred draws. Everything below assigns what it needs;
    // these three are the only fields a draw may leave alone.
    static thread_local sfr::NativeDraw draw;
    draw.elements.clear();
    draw.palette={};
    draw.palette_source={};
    draw.palette_size=0;
    draw.shared={};
    draw.cull=plume::RenderCullMode::NONE;
    switch(primitive) {
    case 1: draw.topology=plume::RenderPrimitiveTopology::POINT_LIST; break;
    case 2: draw.topology=plume::RenderPrimitiveTopology::LINE_LIST; break;
    case 3: draw.topology=plume::RenderPrimitiveTopology::LINE_STRIP; break;
    case 4: draw.topology=plume::RenderPrimitiveTopology::TRIANGLE_LIST; break;
    case 5: draw.topology=plume::RenderPrimitiveTopology::TRIANGLE_FAN; break;
    case 6: draw.topology=plume::RenderPrimitiveTopology::TRIANGLE_STRIP; break;
    // A primitive this renderer has no topology for. The avatar's own
    // drawing asks for one (type 13, a polygon) when it has no parts to draw,
    // and stopping the game over a draw that describes nothing is worse than
    // leaving it out. Counted, so a run says how many it left out rather than
    // hiding them; anything that matters will show up as something missing.
    default: {
        static std::atomic<uint64_t> unsupported{0};
        const uint64_t count=unsupported.fetch_add(1,std::memory_order_relaxed)+1;
        if((count&(count-1))==0)
            std::cerr << "NATIVE_DRAW_PRIMITIVE_SKIPPED type=" << primitive << " count=" << count << char(10);
        return true;
    }
    }
    // Draws aimed at one of the title's own surfaces share the one native
    // framebuffer: each pass draws there and the resolve that follows copies
    // the result into the texture the next pass samples, so the chain works
    // without real offscreen targets. SFR_SKIP_FOREIGN_TARGETS=1 drops them
    // instead, which shows the scene pass on its own.
    if(sfr::GuestGraphics::foreign_render_targets &&
       memory.load<uint32_t>(uint64_t(device)+0x3148)!=sfr::GuestGraphics::color_handle) {
        static const bool skip=[]{ const char* t=std::getenv("SFR_SKIP_FOREIGN_TARGETS"); return t && *t!='0'; }();
        if(skip) { ++foreign_draws; return true; }
    }
    graphics().select_target(device);
    // A sanity cap on one gathered blob, not a hardware limit: the race draws
    // 56913 vertices of 20 bytes in one go, which is already past a megabyte.
    if(!count || !stride || stride>256 || uint64_t(count)*stride>0x800000)
        throw sfr::RuntimeStop("native-draw",count,"unsupported vertex count or stride");
    if(vertices.size()!=size_t(count)*stride) throw sfr::RuntimeStop("native-draw",count,"vertex data size mismatch");
    frame_vertex_bytes+=vertices.size();
    frame_biggest_draw=(std::max)(frame_biggest_draw,count);
    draw.vertex_count=count;
    draw.stride=stride;
    draw.indices=indices;
    draw.index_buffer=index_buffer;
    draw.index_count=index_count;
    draw.base_vertex_location=base_vertex_location;

    // Declaration elements (+11992: object with count at +24, 12-byte elements at +52).
    const uint32_t declaration=memory.load<uint32_t>(uint64_t(device)+11992);
    if(!declaration) throw sfr::RuntimeStop("native-draw",device,"draw without a vertex declaration");
    const uint32_t elements=memory.load<uint32_t>(uint64_t(declaration)+24);
    if(elements>16) throw sfr::RuntimeStop("native-draw",elements,"vertex declaration is too large");
    // Locations must match XenosRecomp (as in Marathon Recompiled).
    struct Location { uint32_t usage, index; };
    constexpr Location locations[]={{0,0},{0,1},{0,2},{0,3},{3,0},{3,1},{3,2},{3,3},{6,0},{6,1},{6,2},{6,3},
                                    {7,0},{5,0},{5,1},{5,2},{5,3},{10,0},{2,0},{1,0}};
    uint32_t* swapped[8]={};
    swapped[5]=&draw.shared.swapped_texcoords; swapped[3]=&draw.shared.swapped_normals;
    swapped[7]=&draw.shared.swapped_binormals; swapped[6]=&draw.shared.swapped_tangents;
    swapped[1]=&draw.shared.swapped_blend_weights;
    // DEC3N (signed normalized 10:10:10) has no D3D12 format: each such
    // element is converted to four SNORM16 components appended to its vertex.
    // Declarations have at most 16 elements. Reuse the small offset list
    // instead of allocating/freeing it for each skinned draw.
    static thread_local std::vector<uint32_t> dec3n_offsets;
    dec3n_offsets.clear();
    static thread_local sfr::NativeVertexLayoutCache layout_cache;
    static const bool cache_layout=[] { const char* t=std::getenv("SFR_VERTEX_LAYOUT_CACHE"); return !t || *t!='0'; }();
    static const bool verify_layout=[] { const char* t=std::getenv("SFR_VERTEX_LAYOUT_VERIFY"); return t && *t=='1'; }();
    const sfr::NativeVertexLayout* layout=nullptr;
    if(cache_layout) {
        // A cached pointer alone is insufficient: the title may rewrite or
        // reuse the same declaration. Compare fresh ordinary-memory bytes.
        // Special words, short mappings and page crossings keep the original
        // scalar decoder below, including its exact read/exception order.
        const auto* bytes=elements?memory.fast_read(uint64_t(declaration)+52,12*elements):nullptr;
        if(bytes || !elements) {
            try { layout=&layout_cache.get(declaration,stride,{bytes,size_t(12*elements)}); }
            catch(const sfr::NativeVertexLayoutError& error) {
                throw sfr::RuntimeStop("native-draw",error.value,error.what());
            }
        }
    }
    if(layout && !verify_layout) {
        draw.elements=layout->elements;
        dec3n_offsets=layout->dec3n_offsets;
        for(uint32_t usage=0;usage<8;++usage)
            if(swapped[usage]) *swapped[usage]=layout->swapped[usage];
    } else
    for(uint32_t i=0;i<elements;++i) {
        const uint64_t e=uint64_t(declaration)+52+12*i;
        const uint32_t stream=memory.load<uint16_t>(e), offset=memory.load<uint16_t>(e+2);
        const uint32_t type=memory.load<uint32_t>(e+4), usage=memory.load<uint8_t>(e+9), index=memory.load<uint8_t>(e+10);
        constexpr uint32_t dec3n=0x2A2187;
        const auto format=type==dec3n
            ? std::optional<sfr::DeclarationFormat>(sfr::DeclarationFormat{plume::RenderFormat::R16G16B16A16_SNORM,false})
            : sfr::declaration_format(type);
        const auto input=sfr::shader_input_usage(usage,index);
        const char* semantic=sfr::declaration_semantic(input.usage);
        if(stream!=0 || !format || !semantic)
            throw sfr::RuntimeStop("native-draw",type,"unsupported vertex element for an up draw");
        uint32_t location=~0u;
        for(uint32_t l=0;l<std::size(locations);++l)
            if(locations[l].usage==input.usage && locations[l].index==input.index) location=l;
        if(location==~0u) continue;  // bound but read by no XenosRecomp shader
        uint32_t element_offset=offset;
        if(type==dec3n) {
            if(offset+4>stride) throw sfr::RuntimeStop("native-draw",offset,"vertex element exceeds the stride");
            element_offset=stride+8*uint32_t(dec3n_offsets.size());
            dec3n_offsets.push_back(offset);
        }
        // Vulkan wants an attribute's offset aligned to its component size.
        // Desktop drivers fetch an under-aligned one anyway; an Adreno need
        // not, which would draw some meshes as scattered triangles. Reported
        // once per (type, offset) so a device's log says whether that is it.
        if(const uint32_t component=sfr::format_component_bytes(format->format);
           component>1 && element_offset%component) {
            static std::set<std::pair<uint32_t,uint32_t>> misaligned;
            static std::mutex misaligned_lock;
            std::lock_guard guard(misaligned_lock);
            if(misaligned.size()<32 && misaligned.insert({type,element_offset}).second)
                std::cerr << "NATIVE_VERTEX_MISALIGNED type=0x" << std::hex << type << " offset=" << std::dec
                          << element_offset << " component=" << component << " stride=" << stride
                          << " semantic=" << semantic << input.index << '\n';
        }
        draw.elements.emplace_back(semantic,input.index,location,format->format,0,element_offset);
        if(format->swapped_pairs && input.usage<8 && swapped[input.usage]) *swapped[input.usage]|=1u<<input.index;
    }
    // SFR_VERTEX_CACHE=1: vertices read in place from a GPU buffer (the
    // physical address is known) are kept from frame to frame while nothing
    // stores to them (NativeRenderer::vertex_cache).
    static const bool vertex_cache=[]{ const char* t=std::getenv("SFR_VERTEX_CACHE"); return t && *t!='0'; }();
    const uint32_t wide=stride+8*uint32_t(dec3n_offsets.size());
    sfr::NativeRenderer::CachedVertices cached;
    if(vertex_cache && source_physical) {
        uint64_t layout=stride;
        for(const uint32_t offset:dec3n_offsets) layout=layout*1000003u+offset+1;
        cached=graphics().renderer().vertex_cache(memory,source_physical,vertices.size(),uint64_t(count)*wide,layout);
    }
    // A whole stream (sub_824F56E8) is drawn only from its kept buffer: the
    // caller gathers the draw's vertices instead when there is none.
    if(cached_only && !cached.buffer) return false;
    draw.vertex_buffer=cached.buffer;
    if(cached.buffer && cached.fill.empty()) {
        // Already in its buffer, in host form.
        if(frame_metrics) frame_vertex_cached_bytes+=vertices.size();
        draw.vertices={};
        draw.stride=wide;
        ++frame_cached_draws;
    } else {
    // The vertices in host byte order. Unless an element needs repacking they
    // are swapped straight into the renderer's upload ring (or the cached
    // buffer being filled): copying them into scratch, swapping them there and
    // copying them into the ring passed over a race frame's twenty-odd
    // megabytes three times.
    {
        std::span<uint8_t> host;
        if(dec3n_offsets.empty())
            host=cached.fill.empty()?graphics().renderer().vertex_space(vertices.size(),indices.size()*4):cached.fill;
        if(host.size()!=vertices.size()) host=byte_scratch(vertices.size(),3);
        const auto swap_start=metrics_clock();
        sfr::swap_words_into(host,vertices);
        if(frame_metrics) {
            frame_vertex_swap_bytes+=vertices.size();
            frame_vertex_swap_ms+=metrics_ms_since(swap_start);
        }
        draw.vertices=host;
    }
    if(!dec3n_offsets.empty()) {
        // Repacked straight into the upload ring (or the cached buffer) when
        // it has room (write only: both are write-combined, and the loop
        // below only writes them).
        std::span<uint8_t> repacked=cached.fill.empty()
            ? graphics().renderer().vertex_space(uint64_t(count)*wide,indices.size()*4) : cached.fill;
        if(repacked.size()!=size_t(count)*wide) repacked=byte_scratch(size_t(count)*wide,1);
        const auto repack_start=metrics_clock();
        // Each component is one of 1024 values, so its SNORM16 form is looked
        // up: rounding it per vertex was a tenth of a race frame's main
        // thread (docs/performance.md).
        static const std::array<int16_t,1024> snorm16=[] {
            std::array<int16_t,1024> table{};
            for(uint32_t bits=0;bits<1024;++bits) {
                const int32_t value=int32_t(bits<<22)>>22;  // sign-extended 10 bits
                const float unit=(std::max)(float(value)/511.0f,-1.0f);
                table[bits]=int16_t(std::lround(unit*32767.0f));
            }
            return table;
        }();
        for(uint32_t v=0;v<count;++v) {
            const uint8_t* from=draw.vertices.data()+size_t(v)*stride;
            uint8_t* to=repacked.data()+size_t(v)*wide;
            std::memcpy(to,from,stride);
            for(size_t j=0;j<dec3n_offsets.size();++j) {
                uint32_t word;
                std::memcpy(&word,from+dec3n_offsets[j],4);  // host order after swap_words
                const int16_t out[4]={snorm16[word&1023],snorm16[(word>>10)&1023],snorm16[(word>>20)&1023],32767};
                std::memcpy(to+stride+8*j,out,8);
            }
        }
        draw.vertices=repacked;
        draw.stride=wide;
        if(frame_metrics) {
            frame_vertex_repack_bytes+=repacked.size();
            frame_vertex_repack_ms+=metrics_ms_since(repack_start);
        }
    }
    }
    if(!layout || verify_layout)
    for(uint32_t l=0;l<std::size(locations);++l) {
        if(std::any_of(draw.elements.begin(),draw.elements.end(),[&](const auto& e){ return e.location==l; })) continue;
        const uint32_t usage=locations[l].usage;
        const bool vector3=usage==3 || usage==6 || usage==7 || usage==2;
        draw.elements.emplace_back(sfr::declaration_semantic(usage),locations[l].index,l,
            vector3?plume::RenderFormat::R32G32B32_FLOAT:plume::RenderFormat::R32_FLOAT,15,0);
    }

    if(layout && verify_layout) {
        bool same=draw.elements.size()==layout->elements.size() && dec3n_offsets==layout->dec3n_offsets;
        for(size_t i=0;same && i<draw.elements.size();++i) {
            const auto& a=draw.elements[i]; const auto& b=layout->elements[i];
            same=std::strcmp(a.semanticName,b.semanticName)==0 && a.semanticIndex==b.semanticIndex &&
                 a.location==b.location && a.format==b.format && a.slotIndex==b.slotIndex && a.alignedByteOffset==b.alignedByteOffset;
        }
        for(uint32_t usage=0;usage<8;++usage)
            if(swapped[usage] && *swapped[usage]!=layout->swapped[usage]) same=false;
        if(!same) throw sfr::RuntimeStop("native-draw",declaration,"cached vertex layout differs from original decoder");
        static thread_local uint64_t verified=0;
        if(++verified==1 || verified%100000==0)
            std::cerr<<"NATIVE_VERTEX_LAYOUT verified="<<verified<<" hits="<<layout_cache.hits()<<" misses="<<layout_cache.misses()<<'\n';
    }

    // Shaders: objects at +12872 (VS) and +12868 (PS) map to native shaders.
    const auto& shaders=graphics().shaders();
    const uint32_t vs_object=memory.load<uint32_t>(uint64_t(device)+12872), ps_object=memory.load<uint32_t>(uint64_t(device)+12868);
    if(!shaders.owns_object(vs_object) || !shaders.owns_object(ps_object))
        throw sfr::RuntimeStop("native-draw",vs_object,"draw shaders are not native-backed");
    const auto& vs=shaders.get(shaders.handle_of(vs_object));
    const auto& ps=shaders.get(shaders.handle_of(ps_object));
    // What pairs this draw with the same one of the next frame (frame_pairing.h).
    static thread_local sfr::interp::DrawKey interp_key;
    interp_key={source,uint32_t(ctx.lr),vs_object,ps_object,primitive,
                indexed_draw_site.set?indexed_draw_site.count:count,
                indexed_draw_site.set?indexed_draw_site.indices:0};
    if(sfr::interp::pairing_enabled())
        frame_pairing().draw(interp_key,vs.interp_rules,
                             sfr::interp::draw_matrices(vs.interp_matrices,[&] {
                                 // VS float4 c0..c255 at +1920, big-endian (as below).
                                 memory.check(uint64_t(device)+1920,4096);
                                 return std::span<const uint8_t>(memory.base()+uint64_t(device)+1920,4096);
                             }()));
    const bool vulkan=sfr::selected_graphics_backend()==sfr::GraphicsBackend::vulkan;
    const bool per_pipeline=sfr::specializes_per_pipeline(sfr::selected_graphics_backend());
    if(vs.entry->code(vulkan).empty() || ps.entry->code(vulkan).empty()) {
        // The pinned translator rejected one of the shaders (see RUNTIME_SHADER).
        static std::set<std::array<uint32_t,3>> reported;
        if(reported.insert({vs_object,ps_object,uint32_t(ctx.lr)}).second)
            std::cerr << "NATIVE_DRAW_SKIPPED source=0x" << std::hex << source << " vs=0x" << vs_object
                      << " ps=0x" << ps_object << " lr=0x" << ctx.lr << " vs_code=" << !vs.entry->code(vulkan).empty()
                      << " ps_code=" << !ps.entry->code(vulkan).empty() << " stream1=0x"
                      << memory.load<uint32_t>(uint64_t(device)+0x770) << "/0x"
                      << memory.load<uint32_t>(uint64_t(device)+0x774) << std::dec
                      << " stride1=" << uint32_t(memory.load<uint8_t>(uint64_t(device)+12705))*4
                      << " reason=untranslatable-shader\n";
        return true;
    }
    if(!vs.shader) throw sfr::RuntimeStop("native-draw",vs_object,"specialized vertex shaders are unsupported");
    const auto& state=graphics().render_state();
    const bool alpha_test=state.alpha_test_enabled.value_or(false);
    draw.vertex_shader=vs.shader.get();
    // Vulkan creates every pixel shader and specializes its pipeline; D3D12
    // links a specialized shader per constant value.
    draw.pixel_shader=ps.shader?ps.shader.get():graphics().renderer().specialized(*ps.entry,alpha_test?2u:0u);
    draw.pixel_spec_constants=per_pipeline?(alpha_test?2u:0u)&ps.entry->specialization_mask:0u;
    draw.vertex_entry=vs.entry;
    draw.pixel_entry=ps.entry;
    draw.vertex_constant_runs=vs.constant_runs?&*vs.constant_runs:nullptr;
    draw.pixel_constant_runs=ps.constant_runs?&*ps.constant_runs:nullptr;
    draw.pixel_link_constants=per_pipeline?0u:(alpha_test?2u:0u)&ps.entry->specialization_mask;
    draw.interp_key=&interp_key;
    draw.interp_vertex=&vs.interp_constants;
    draw.interp_pixel=&ps.interp_constants;
    draw.interp_matrices=&vs.interp_matrices;

    // Skinning palette: a vertex shader that fetches bone matrices reads them
    // from the buffer SetStreamSource bound to stream 1 (vertex fetch constant
    // 94 at +0x770, the same layout as stream 0). Whole entries only, and at
    // least one zero entry so the shader never reads an unbound constant buffer.
    if(vs.entry->vertex_palette_float4s) {
        const uint32_t entry=vs.entry->vertex_palette_float4s*16;
        const uint32_t fetch0=memory.load<uint32_t>(uint64_t(device)+0x770);
        const uint32_t fetch1=memory.load<uint32_t>(uint64_t(device)+0x774);
        uint32_t bytes=(fetch0&3)==3 && (fetch1&3)==2 ? (std::min)(fetch1&0x03FFFFFCu,16384u) : 0;
        bytes-=bytes%entry;
        const uint32_t data=bytes?sfr::NativeRenderer::guest_address(memory,fetch0&0x1FFFFFFCu,bytes):0;
        if(bytes) memory.check(data,bytes);
        if(sfr::constant_runs_enabled()) {
            // The renderer swaps the rows straight into its upload ring and
            // zeroes the rest (the entry past them is the zero one the shader
            // may read), instead of a copy here, a swap and a copy there.
            if(bytes) draw.palette_source={memory.base()+data,bytes};
            draw.palette_size=(std::max)(bytes,entry);
        } else {
            const std::span<uint8_t> palette=byte_scratch((std::max)(bytes,entry),2);
            if(bytes) std::memcpy(palette.data(),memory.base()+data,bytes);
            // The entry past the copied rows is the zero one the shader may read.
            std::fill(palette.begin()+bytes,palette.end(),uint8_t{0});
            sfr::swap_words(palette);
            draw.palette=palette;
        }
        // Keyed on whether a stream was bound as well: a shader's first draw
        // may be a pass that binds none while a later one does.
        static std::set<uint64_t> palettes;
        if(palettes.insert(uint64_t(bytes!=0)<<32 | vs_object).second) {
            std::cerr << "NATIVE_PALETTE vs=0x" << std::hex << vs_object << " stream=0x" << (fetch0&0x1FFFFFFCu)
                      << std::dec << " bytes=" << bytes << " entry=" << entry;
            // Without a stream 1, name the vertex fetch constants that do hold
            // a buffer (the fetch constant array is device +0x480, 8 bytes each).
            if(!bytes)
                for(uint32_t slot=48;slot<96;++slot) {
                    const uint32_t word=memory.load<uint32_t>(uint64_t(device)+0x480+slot*8);
                    if(word) std::cerr << " slot" << slot << "=0x" << std::hex << word << std::dec;
                }
            std::cerr << '\n';
        }
    }

    // Constants: VS float4 c0..c255 at +1920, PS at +6016, big-endian words.
    // Copied in one block each: a thousand checked loads per draw was a
    // quarter of the time a draw took.
    // The renderer swaps them into its upload ring from where they are; the
    // arrays are filled only for the dumps and traces that print them.
    const auto constants=[&](uint32_t offset) {
        memory.check(uint64_t(device)+offset,4096);
        return std::span<const uint8_t>(memory.base()+uint64_t(device)+offset,4096);
    };
    const auto constants_start=metrics_clock();
    draw.vertex_constants_source=constants(1920);
    draw.pixel_constants_source=constants(6016);
    static const bool constant_arrays=[]{
        const char* dump=std::getenv("SFR_DRAW_DUMP");
        return (dump && std::strtol(dump,nullptr,10)>0) || flat_trace_enabled();
    }();
    if(constant_arrays) {
        sfr::swap_words_into({reinterpret_cast<uint8_t*>(draw.vertex_constants.data()),4096},draw.vertex_constants_source);
        sfr::swap_words_into({reinterpret_cast<uint8_t*>(draw.pixel_constants.data()),4096},draw.pixel_constants_source);
    }
    if(frame_metrics) frame_constants_ms+=metrics_ms_since(constants_start);
    // Loop constants i0..i15 (+10140, one packed register each: count, start
    // and step as signed bytes) for a shader whose loops count with them.
    for(uint32_t i=0;i<16;++i) {
        const uint32_t packed=memory.load<uint32_t>(uint64_t(device)+10140+i*4);
        for(uint32_t c=0;c<4;++c) draw.loop_constants[i*4+c]=int8_t(packed>>(8*c));
    }
    // Samplers s0..s15 read fetch constants 0..15 as the GPU does, not the
    // binding table: SetTexture(NULL) only clears the fetch type to 0
    // ("invalid texture") and leaves the rest of the constant. Xenos still
    // samples such a constant (Xenia's gpu_allow_invalid_fetch_constants), and
    // the effect framework commits NULL for samplers the game binds directly.
    // The same fetch words get the same texture and sampler until the
    // renderer's texture state moves: a race frame's draws bind mostly the
    // same textures, and looking each slot up again was a millisecond a frame.
    // Remembered by the words, not by the slot: draws in turn bind different
    // textures to one slot, and remembering only each slot's last words still
    // left hundreds of lookups a race frame (Issue #164).
    struct TextureMemo { std::array<uint32_t,6> words{}; uint64_t generation=~uint64_t(0); uint32_t texture=0, sampler=0; };
    static thread_local std::array<TextureMemo,512> memo;
    // A pass that resolves its surface and draws back into it (the race's
    // 110x90, 112x92 and 55x45 surfaces) samples what it resolved: that is
    // copied out of the surface now, before the lookups below, or they would
    // hand the draw the surface itself while it is the attachment being written.
    graphics().presentation().prepare_surface_write();
    const uint64_t generation=graphics().renderer().texture_generation();
    // The sixteen fetch constants (24 bytes each at +0x480) read as one block
    // where it lies in one ordinary page, instead of sixteen texture_fetch
    // calls of six checked loads each (texture_fetch reads them otherwise).
    const uint8_t* const fetch_block=memory.fast_read(uint64_t(device)+0x480,16*24);
    for(uint32_t slot=0;slot<16;++slot) {
        sfr::FetchWords words;
        if(fetch_block)
            for(uint32_t i=0;i<6;++i) {
                uint32_t word;
                std::memcpy(&word,fetch_block+24*slot+4*i,4);
                words[i]=__builtin_bswap32(word);
            }
        else
            words=graphics().texture_fetch(slot);
        draw.shared.texture_2d_array[slot]=1;
        draw.shared.texture_cube[slot]=2;
        uint64_t hash=0;
        for(const uint32_t word:words) hash=(hash^word)*0x9E3779B97F4A7C15ull;
        auto& remembered=memo[hash>>(64-9)];
        if(remembered.generation==generation && std::equal(words.begin(),words.end(),remembered.words.begin())) {
            draw.shared.texture_2d[slot]=remembered.texture;
            draw.shared.sampler[slot]=remembered.sampler;
            continue;
        }
        const uint32_t type=words[0]&3;
        const bool sampled=(type==2 || type==0) && (words[1]&~0xFFFu);
        // A slot the draw reads as unbound although a constant is there: the
        // first few are reported so a missing render-target texture shows up.
        if(!sampled && (words[0]||words[1])) {
            static std::set<std::array<uint32_t,2>> unbound;
            if(unbound.size()<32 && unbound.insert({words[0],words[1]}).second)
                std::cerr << "NATIVE_TEXTURE_UNBOUND slot=" << slot << " type=" << type
                          << std::hex << " word0=0x" << words[0] << " word1=0x" << words[1]
                          << " base=0x" << (words[1]&~0xFFFu) << std::dec << '\n';
        }
        draw.shared.texture_2d[slot]=sampled?graphics().renderer().texture(memory,words):0;
        draw.shared.sampler[slot]=sampled?graphics().renderer().sampler(words):0;
        // Taken after the lookups, which may themselves move the state.
        remembered={words,graphics().renderer().texture_generation(),draw.shared.texture_2d[slot],draw.shared.sampler[slot]};
    }
    // Bool constants (register 0x4900 at +10112): VS b0.. in word 0, PS b128.. in word 4.
    draw.shared.booleans=(memory.load<uint32_t>(uint64_t(device)+10112)&0xFFFF) |
                         ((memory.load<uint32_t>(uint64_t(device)+10112+16)&0xFFFF)<<16);
    const auto& presentation=graphics().presentation();
    // In the space the viewport is in: the framebuffer's, or a render
    // surface's when the pass names it by its own pixels.
    const auto [logical_width,logical_height]=presentation.target_logical_size();
    draw.shared.half_pixel_offset[0]=1.0f/float(logical_width);
    draw.shared.half_pixel_offset[1]=-1.0f/float(logical_height);
    draw.shared.alpha_threshold=state.alpha_reference.value_or(0.0f);
    // Wider than 16:9 (aspect_settings.h): the frame's centered 16:9 area is
    // center_width wide (1280 at a 720 height, whatever the frame's width).
    const bool wide_frame=sfr::aspect::wider_than_16x9(logical_width,logical_height);
    const float center_width=float(sfr::aspect::center_width(logical_height));
    // The title lays its 2D out in a 1280x720 space (aspect_settings.h).
    const float layout_width=float(sfr::aspect::title_layout_width);
    const float layout_height=float(sfr::aspect::title_layout_height);
    // PA_CL_VTE_CNTL shadow (+10572, set by SetRenderState(VIEWPORTENABLE)):
    // without the viewport scale/offset bits the shader output is in pixels.
    if(!(memory.load<uint32_t>(uint64_t(device)+10572)&0x3F)) {
        draw.shared.screen_space_scale[0]=2.0f/float(logical_width);
        draw.shared.screen_space_scale[1]=-2.0f/float(logical_height);
        // Ultrawide: pixel-space draws (movies, loading screens) laid out for a
        // 1280-wide view were squeezed into the left part of that view, since
        // the view sits in a wider framebuffer. A console maps pixels onto the
        // viewport itself, so follow the viewport's width, as it does.
        if(!presentation.target_is_surface() && wide_frame) {
            const auto& viewport=presentation.raster_state().viewport();
            if(viewport.x==0.0f && viewport.y==0.0f && viewport.width>=1.0f &&
               viewport.width<float(logical_width) && viewport.height==float(logical_height))
                draw.shared.screen_space_scale[0]=2.0f/viewport.width;
        }
    } else if(!presentation.target_is_surface() && wide_frame) {
        // Orthographic (w == 1) 2D drawn through the viewport transform: keep
        // its 16:9 shape instead of stretching it over the wide frame (a race's
        // HUD). Perspective draws fill the view. Only the final pass onto the
        // back buffer: the title's offscreen passes cover whole targets.
        const bool ui_center=sfr::aspect::ui_center();
        const uint32_t target=memory.load<uint32_t>(uint64_t(device)+0x3148);
        // Only a view that fills the wide frame (a race): the 1280/880 views
        // are presented as centered 16:9 already. A pass that samples a
        // resolved framebuffer (the scene's composite) must stay full width.
        const auto& view=presentation.raster_state().viewport();
        // Slot 0 is the title's primary texture; the other slots keep the
        // fetch constants of earlier draws, so they do not say what is sampled.
        const uint32_t primary=draw.shared.texture_2d[0];
        const bool samples_resolve=primary && graphics().renderer().is_resolved_texture(primary);
        const bool full_view=view.x==0.0f && view.y==0.0f && view.width>=float(logical_width);
        // A quad that covers the whole 1280x720 layout (a fade to black, a flash)
        // must keep covering the whole wide frame.
        // (Read from the title's vertices, vertex_bounds: the same values.)
        bool fullscreen_quad=false;
        if(draw.vertex_count>=3 && draw.stride>=8 && draw.stride<=32 && stride>=8 &&
           draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride) {
            const auto [lo,hi]=vertex_bounds(vertices,stride,draw.vertex_count);
            fullscreen_quad=lo[0]<=40.0f && hi[0]>=layout_width-40.0f && lo[1]<=40.0f && hi[1]>=layout_height-40.0f;
        }
        // A widened two-player race (aspect::race_layout_width) is stretched
        // across the frame like the console's scaler stretches 880 to 16:9:
        // its 2D layout keeps its shape in the middle of that view.
        // Its HUD goes to the edges by the same zones as a one-player race's.
        const uint32_t race_width=memory.load<uint32_t>(uint64_t(device)+0x35BC);
        const bool two_player_race=graphics().split_frame() && race_width>sfr::aspect::title_calibration_width &&
            view.x==0.0f && uint32_t(view.width)==race_width;
        // The share of the view the 16:9 layout keeps (center/width).
        const float layout_share=two_player_race ? float(sfr::aspect::title_calibration_width)/float(race_width)
                                                 : center_width/float(logical_width);
        if(!fullscreen_quad && !samples_resolve && target==sfr::GuestGraphics::color_handle &&
           ((ui_center && full_view) || two_player_race)) {
            // Clip x scaled by center/width: the layout fills the centered 16:9 area.
            draw.shared.screen_space_offset[1]=layout_share;
            // HUD anchoring (SFR_UI_ALIGN=edge, or SFR_HUD_ANCHOR=1): the race HUD's
            // corner pieces go to the left or right edge of the wide frame instead
            // of staying in the centered 16:9 area, each by which of the title's
            // HUD functions draws it (race_hud_side), never by where it is: text,
            // the results, the pause ring and anything not listed stay together
            // in the middle. The shift is the margin beside the centered area,
            // (width - center) / 2 pixels, i.e. 1 - center/width in clip space, so
            // a sprite keeps its distance to its own edge at any width (vertical
            // position is left as the title has it). A window narrower than the
            // frame shows its middle (aspect_settings.h visible_width): the
            // pieces go to the edges of that part instead, so a window made
            // narrower while racing keeps the whole HUD (edge_shift).
            constexpr uint32_t race_flag=0x83E52F8C;
            if(sfr::aspect::hud_anchor() && memory.load<uint32_t>(race_flag)!=0 && uint32_t(ctx.lr)==0x824C08A4) {
                int side=race_hud_side(memory,ctx.r1.u32,two_player_race);
                if(side==race_hud_by_half && draw.vertex_count>=3 && draw.stride>=8 && draw.stride<=32 && stride>=8 &&
                   draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride) {
                    // One function drawing a piece at each edge (the speed gauge's
                    // effects; in a two-player race each player's gauge; a Grand
                    // Prix mission's counters): its own half of the title's
                    // 1280-wide layout says which.
                    const auto [lo,hi]=vertex_bounds(vertices,stride,draw.vertex_count);
                    side=sfr::race_hud::half_side(lo[0],hi[0],float(layout_width));
                }
                if(side==-1 || side==+1)
                    draw.shared.screen_space_offset[0]=float(side)*
                        sfr::aspect::edge_shift(layout_share,presentation.shown_width(),logical_width);
            }
        }
    }

    // Ultrawide: the title's 3D cameras are built for the wide frame at boot
    // (the race needs that). While a 1280/880-wide view is on screen (menus,
    // calibration), the scene they draw is the wide one squeezed into 16:9:
    // widen x back by the ratio, which is the 16:9 crop of the same view.
    if(wide_frame) {
        const uint32_t view=graphics().last_view_width();
        if(sfr::aspect::title_16x9_view(view) && !graphics().split_frame())
            draw.shared.projection_x_scale=float(logical_width)/center_width;
    }

    draw.blend=graphics().blend_control(0);
    // D3DRS_COLORWRITEENABLE shadow (+12036). The original SetRenderTarget copies
    // it into RB_COLOR_MASK (+10460) for a bound RT0; the native device binds RT0
    // without running it, so read the render state directly.
    draw.write_mask=uint8_t(memory.load<uint32_t>(uint64_t(device)+12036)&0xF);
    // The native depth, or (drawing into one of the title's own surfaces)
    // that surface's depth, which stands for the depth surface it binds.
    const uint32_t depth_binding=memory.load<uint32_t>(uint64_t(device)+0x3158);
    const bool depth_bound=depth_binding==sfr::GuestGraphics::depth_handle ||
                           (depth_binding && presentation.target_is_surface());
    draw.depth_enabled=state.depth_enable_requested.value_or(false) && depth_bound;
    draw.depth_write=draw.depth_enabled && state.depth_write_enabled.value_or(false);
    draw.depth_function=state.depth_function.value_or(plume::RenderComparisonFunction::LESS_EQUAL);
    // Stencil: the setters are not bridged, so it is read from the device's
    // register shadows, RB_DEPTHCONTROL (+10548) and RB_STENCILREFMASK
    // (+10496). The title writes a HUD gauge's shape into the stencil and
    // draws the fill where it is set; without the test the gauge was full.
    {
        const uint32_t control=memory.load<uint32_t>(uint64_t(device)+10548);
        const uint32_t refmask=memory.load<uint32_t>(uint64_t(device)+10496);
        draw.stencil_enabled=depth_bound && (control&1);
        if(draw.stencil_enabled) {
            using Compare=plume::RenderComparisonFunction;
            using Op=plume::RenderStencilOp;
            static constexpr Compare compare[8]={Compare::NEVER,Compare::LESS,Compare::EQUAL,Compare::LESS_EQUAL,
                                                 Compare::GREATER,Compare::NOT_EQUAL,Compare::GREATER_EQUAL,Compare::ALWAYS};
            static constexpr Op op[8]={Op::KEEP,Op::ZERO,Op::REPLACE,Op::INCREMENT_AND_CLAMP,Op::DECREMENT_AND_CLAMP,
                                       Op::INVERT,Op::INCREMENT_AND_WRAP,Op::DECREMENT_AND_WRAP};
            const auto face=[&](uint32_t shift) {
                return plume::RenderStencilFaceDesc{op[(control>>(shift+6))&7],op[(control>>(shift+3))&7],
                                                    op[(control>>(shift+9))&7],compare[(control>>shift)&7]};
            };
            draw.stencil_front=face(8);                        // function, fail, z pass, z fail
            draw.stencil_back=(control&0x80)?face(20):draw.stencil_front;  // BACKFACE_ENABLE
            draw.stencil_reference=uint8_t(refmask);
            draw.stencil_read_mask=uint8_t(refmask>>8);
            draw.stencil_write_mask=uint8_t(refmask>>16);
        }
    }
    if(state.cull) {
        auto mode=state.cull->mode;
        // Plume pipelines treat clockwise as front.
        if(state.cull->front_counter_clockwise && mode!=plume::RenderCullMode::NONE)
            mode=mode==plume::RenderCullMode::BACK?plume::RenderCullMode::FRONT:plume::RenderCullMode::BACK;
        draw.cull=mode;
    }
    // Menu backdrop (aspect_settings.h, SFR_MENU_BG): in the 1280/880-wide views
    // (menus, calibration) the backdrop (the sky gradient, the light ribbons and
    // the shade) and full-layout quads (fades) are drawn over the whole wide
    // frame; everything else is drawn in the centered 16:9 area. The frame is then presented whole (present_front_buffer).
    bool raster_swapped=false, raster_backdrop=false;
    plume::RenderViewport saved_viewport{};
    plume::RenderRect saved_scissor{};
    const bool menu_bg=sfr::aspect::menu_backdrop();
    {
        const uint32_t view=graphics().last_view_width();
        // A two-player split is left as the title draws it (split_frame).
        if(menu_bg && sfr::aspect::title_16x9_view(view) && wide_frame && !graphics().split_frame() &&
           memory.load<uint32_t>(uint64_t(device)+0x3148)==sfr::GuestGraphics::color_handle &&
           !presentation.target_is_surface()) {
            const uint32_t lr=uint32_t(ctx.lr);
            // The title's 3D scene draws (call site 0x828097d8: the backdrop, and in
            // the calibration also the cones and the player) use the whole frame; the
            // cameras were built for it, so nothing is cut at the 16:9 edges.
            bool backdrop=lr==0x828097d8u;
            if(!backdrop && draw.vertex_count>=3 && draw.stride>=8 && draw.stride<=32 && stride>=8 &&
               draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride) {
                const auto [lo,hi]=vertex_bounds(vertices,stride,draw.vertex_count);
                backdrop=lo[0]<=40.0f && hi[0]>=float(view)-40.0f && lo[1]<=40.0f && hi[1]>=layout_height-40.0f;
                // The drifting light chips are small projected sprites of the same
                // call site as the menu's ring and icons (which are 32 or 160 wide).
                if(!backdrop && lr==0x824c1558u && hi[0]-lo[0]<=12.0f && hi[1]-lo[1]<=12.0f) backdrop=true;
            }
            saved_viewport=presentation.raster_state().viewport();
            saved_scissor=presentation.raster_state().scissor();
            auto viewport=saved_viewport;
            auto scissor=saved_scissor;
            raster_backdrop=backdrop;
            // Every draw uses the whole wide frame, so what slides in from beyond the
            // 16:9 layout (transitions) is not cut at its edge; the 2D layout is
            // mapped into the centered area by the vertex shader instead, and
            // perspective draws need no correction (the cameras suit the wide frame).
            viewport.x=0.0f; viewport.width=float(logical_width);
            draw.shared.projection_x_scale=0.0f;
            if(saved_scissor.left<=0 && saved_scissor.right>=int32_t(view)) {
                scissor.left=0; scissor.right=int32_t(logical_width);
            } else {
                const float k=center_width/float(view);
                const float start=float((logical_width-uint32_t(center_width))/2);
                scissor.left=int32_t(start+float(saved_scissor.left)*k);
                scissor.right=int32_t(start+float(saved_scissor.right)*k);
            }
            const bool vte_off=(memory.load<uint32_t>(uint64_t(device)+10572)&0x3F)==0;
            if(vte_off) {
                // Pixel-space 2D: layout pixels (view wide) onto the centered 16:9 area.
                draw.shared.screen_space_scale[0]=2.0f*center_width/(float(view)*float(logical_width));
                draw.shared.screen_space_offset[0]=(float(logical_width)-center_width)/float(logical_width);
            } else if(!backdrop) {
                // Orthographic 2D through the viewport transform (w == 1 in the shader).
                draw.shared.screen_space_offset[1]=center_width/float(logical_width);
            }
            try { const_cast<sfr::NativePresentation&>(presentation).set_raster_state(viewport,scissor); raster_swapped=true; }
            catch(const std::exception&) { raster_swapped=false; }
        }
    }
    {
        const uint32_t note_view=graphics().last_view_width();
        if(menu_bg && sfr::aspect::title_16x9_view(note_view) && wide_frame)
            graphics().note_menu_bg_draw(raster_swapped,raster_swapped && raster_backdrop);
    }
    // The title's pose figure (Issue #284): a sprite from one of its pose
    // flip-books (1024x1024, format 20; recognised by content,
    // control_prompts.h), wherever it is drawn (the tutorial's guide,
    // drawn from 0x82403D58, and any other). Which pose the frame shows,
    // and where it is, for the button prompt drawn under it at present.
    const bool guide_candidate=uint32_t(ctx.lr)==0x824C08A4 && sfr::prompts::enabled() && !presentation.target_is_surface() &&
        draw.vertex_count>=3 && draw.stride>=16 && draw.stride<=32 && draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride;
    const auto guide_words=guide_candidate ? graphics().texture_fetch(0) : sfr::FetchWords{};
    const auto guide_fetch=guide_candidate ? sfr::decode_texture_fetch(guide_words) : sfr::TextureFetch{};
    if(guide_candidate && guide_fetch.width==1024 && guide_fetch.height==1024 && guide_fetch.format==20) {
        const auto& words=guide_words;
        const uint32_t texture=words[1]&~0xFFFu;
        // The texture's content, read through one of the physical views (as
        // the renderer reads textures). Hashed again when the texture
        // changes, and once a second while it stays, in case the title loaded
        // another one where it was.
        const auto picture=[&](uint32_t physical) -> uint64_t {
            for(const uint64_t view:{uint64_t(physical)+0xE0000000u-0x1000u,uint64_t(physical)|0xA0000000u,uint64_t(physical)|0xC0000000u})
                if(view+sfr::prompts::picture_bytes<=0x100000000ull && memory.fast_read(view,sfr::prompts::picture_sample))
                    return sfr::prompts::picture_hash([&](uint32_t offset) {
                        return memory.fast_read(view+offset,sfr::prompts::picture_sample);
                    });
            return 0;
        };
        struct Hashed { uint32_t texture=0, at=0; uint64_t hash=0; };
        static std::array<Hashed,32> hashes{};  // more than the HUD's atlases of this size, so none is hashed twice a second
        static size_t next_hash=0;
        const uint32_t present_now=sfr::present_count;
        auto known=std::find_if(hashes.begin(),hashes.end(),[&](const Hashed& h){ return h.texture==texture; });
        if(known==hashes.end()) { known=hashes.begin()+next_hash; next_hash=(next_hash+1)%hashes.size(); known->texture=texture; known->at=present_now-60; }
        if(present_now-known->at>=60) {
            known->at=present_now;
            known->hash=picture(texture);
        }
        const uint64_t hashed=known->hash;
        // Position, then texture coordinates last in each vertex.
        float lo[2]={1e30f,1e30f},hi[2]={-1e30f,-1e30f},uv_lo[2]={1e30f,1e30f},uv_hi[2]={-1e30f,-1e30f};
        for(uint32_t v=0;v<draw.vertex_count;++v) {
            float xy[2],uv[2];
            std::memcpy(xy,draw.vertices.data()+size_t(v)*draw.stride,8);
            std::memcpy(uv,draw.vertices.data()+size_t(v)*draw.stride+draw.stride-8,8);
            for(int a=0;a<2;++a) {
                lo[a]=(std::min)(lo[a],xy[a]); hi[a]=(std::max)(hi[a],xy[a]);
                uv_lo[a]=(std::min)(uv_lo[a],uv[a]); uv_hi[a]=(std::max)(uv_hi[a],uv[a]);
            }
        }
        // The layout's x as the shader places it (screen_space_offset above:
        // [1] the share of the view the 16:9 layout keeps, [0] its shift),
        // then the view's place in the frame.
        const auto& view=presentation.raster_state().viewport();
        const float share=draw.shared.screen_space_offset[1]>0.0f ? draw.shared.screen_space_offset[1] : 1.0f;
        // Copies: a lambda can't capture structured bindings before C++20
        // (Linux's Clang refuses it).
        const float frame_width=float(logical_width), frame_height=float(logical_height);
        const auto frame_x=[&](float x) {
            const float clip=(x/(layout_width*0.5f)-1.0f)*share+draw.shared.screen_space_offset[0];
            return (view.x+(clip+1.0f)*0.5f*view.width)/frame_width;
        };
        const auto frame_y=[&](float y) { return (view.y+y/layout_height*view.height)/frame_height; };
        const float centre=(frame_x(lo[0])+frame_x(hi[0]))*0.5f;
        // A two-player split: the figure of the half it is in.
        const uint32_t player=graphics().split_frame() && centre>=0.5f ? 1 : 0;
        const float u=(uv_lo[0]+uv_hi[0])*0.5f, v=(uv_lo[1]+uv_hi[1])*0.5f;
        // A frame between poses (standing, turning) keeps the pose the
        // figure showed last while it stays on screen, so the prompt does
        // not blink as the move loops.
        static std::optional<sfr::prompts::Action> last_action[2];
        static uint32_t last_seen[2]={0,0};
        auto action=sfr::prompts::guide_action(hashed,u,v);
        const bool pose_picture=sfr::prompts::pose_picture(hashed);
        if(pose_picture) {
            if(present_now-last_seen[player]>30) last_action[player].reset();
            last_seen[player]=present_now;
            if(action) last_action[player]=action;
            else action=last_action[player];
        }
        // Not for a player a Kinect or a camera drives: they do the pose.
        const bool shown=action && *action!=sfr::prompts::Action::count && !sfr::nui_body_from_sensor() && !sfr::camera_controls_player(player,sfr::camera_motion_active());
        if(shown) sfr::prompts::note_sighting({frame_x(lo[0]),frame_y(lo[1]),frame_x(hi[0]),frame_y(hi[1]),player,*action});
        // SFR_GUIDE_TRACE=1: each frame of a pose figure the title shows; =2 also
        // sprites from other textures of that size and format.
        static const int trace=[]{ const char* t=std::getenv("SFR_GUIDE_TRACE"); return t ? std::atoi(t) : 0; }();
        static uint64_t traced_hash=0;
        static float traced_u=-1,traced_v=-1;
        if((trace>=2 || (trace==1 && pose_picture)) && (hashed!=traced_hash || u!=traced_u || v!=traced_v)) {
            traced_hash=hashed; traced_u=u; traced_v=v;
            std::cerr << "GUIDE_PICTURE present=" << present_now << " texture=0x" << std::hex << texture
                      << " hash=0x" << hashed << std::dec << " uv=" << u << ',' << v << " action=" << (action ? int(*action) : -1)
                      << " shown=" << shown << " player=" << player
                      << " box=" << frame_x(lo[0]) << ',' << frame_y(lo[1]) << ',' << frame_x(hi[0]) << ',' << frame_y(hi[1]) << '\n';
        }
    }
    // SFR_ASPECT_TRACE=<present>[,<present>...]: every back-buffer draw of
    // those frames on a frame wider than 16:9, with its view, its 2D extent and
    // the placement chosen above (aspect_settings.h).
    static const std::vector<uint32_t> aspect_trace=[]{
        std::vector<uint32_t> presents;
        if(const char* t=std::getenv("SFR_ASPECT_TRACE"))
            for(char* p=const_cast<char*>(t);*p;) { presents.push_back(uint32_t(std::strtoul(p,&p,10))); if(*p) ++p; }
        return presents;
    }();
    // SFR_ASPECT_TRACE_EVERY=<n>: every n-th frame instead (with SFR_SCREENSHOT_EVERY).
    static const uint32_t aspect_every=[]{ const char* t=std::getenv("SFR_ASPECT_TRACE_EVERY"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
    const uint32_t present_now=sfr::present_count;
    // SFR_ASPECT_TRACE_SHOTS=1: the frames SFR_SCREENSHOT writes (shot= is the file's number).
    static const bool aspect_shots=[]{ const char* t=std::getenv("SFR_ASPECT_TRACE_SHOTS"); return t && *t=='1'; }();
    const uint32_t shot=aspect_shots ? screenshot_due() : 0;
    const bool traced=(aspect_every && present_now%aspect_every==0) || shot ||
        std::find(aspect_trace.begin(),aspect_trace.end(),present_now)!=aspect_trace.end();
    if(traced && wide_frame && !presentation.target_is_surface()) {
        float lo[2]={0,0},hi[2]={0,0};
        if(draw.vertex_count>=1 && draw.stride>=8 && draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride) {
            lo[0]=lo[1]=1e30f; hi[0]=hi[1]=-1e30f;
            for(uint32_t v=0;v<draw.vertex_count;++v) {
                float xy[2];
                std::memcpy(xy,draw.vertices.data()+size_t(v)*draw.stride,8);
                for(int a=0;a<2;++a) { lo[a]=(std::min)(lo[a],xy[a]); hi[a]=(std::max)(hi[a],xy[a]); }
            }
        }
        const auto& v=presentation.raster_state().viewport();
        const auto& s=presentation.raster_state().scissor();
        std::cerr << "ASPECT_TRACE present=" << present_now << " shot=" << shot << " racing=" << memory.load<uint32_t>(0x83E52F8C) << " draw=" << frame_draws << " lr=0x" << std::hex << uint32_t(ctx.lr) << std::dec
                  << " vte=" << (memory.load<uint32_t>(uint64_t(device)+10572)&0x3F)
                  << " view=" << v.x << ',' << v.y << ',' << v.width << ',' << v.height
                  << " scissor=" << s.left << ',' << s.top << ',' << s.right << ',' << s.bottom
                  << " last_view=" << graphics().last_view_width()
                  << " box=" << lo[0] << ',' << lo[1] << ',' << hi[0] << ',' << hi[1]
                  << " n=" << draw.vertex_count
                  << " scale=" << draw.shared.screen_space_scale[0] << ',' << draw.shared.screen_space_scale[1]
                  << " offset=" << draw.shared.screen_space_offset[0] << ',' << draw.shared.screen_space_offset[1]
                  << " proj_x=" << draw.shared.projection_x_scale << " swapped=" << raster_swapped
                  << " tex0=0x" << std::hex << (graphics().texture_fetch(0)[1]&~0xFFFu) << std::dec;
        // The first and third vertex as floats (a sprite's position and texture coordinates).
        if(draw.vertex_count>=3 && draw.stride>=8 && draw.stride<=32 &&
           draw.vertices.size()>=size_t(draw.vertex_count)*draw.stride) {
            for(const uint32_t v:{0u,2u}) {
                std::cerr << " v" << v << '=';
                for(uint32_t k=0;k<draw.stride/4;++k) {
                    float f;
                    std::memcpy(&f,draw.vertices.data()+size_t(v)*draw.stride+4*k,4);
                    std::cerr << f << (k+1<draw.stride/4?",":"");
                }
            }
        }
        {
            std::cerr << " chain=" << std::hex;
            uint32_t frame=ctx.r1.u32;
            for(int depth=0;depth<12 && frame && memory.readable(frame,4);++depth) {
                const uint32_t caller=memory.load<uint32_t>(frame);
                if(!caller || caller<=frame || !memory.readable(caller-8,4)) break;
                std::cerr << memory.load<uint32_t>(caller-8) << ',';
                frame=caller;
            }
            std::cerr << std::dec;
        }
        std::cerr << '\n';
    }
    // Photo mode (photo_draw above): moved, or left out.
    if(photo_live::on.load(std::memory_order_relaxed) && photo_draw(draw,vs,ps,device,vertices,stride,uint32_t(ctx.lr))) {
        if(raster_swapped) {
            try { const_cast<sfr::NativePresentation&>(presentation).set_raster_state(saved_viewport,saved_scissor); } catch(const std::exception&) {}
        }
        return true;
    }
    const auto record_start=metrics_clock();
#if defined(__ANDROID__) || defined(_WIN32)
    const uint64_t quiet_record_start=quiet_draw_sampled ? sfr::host_monotonic_ns() : 0;
    graphics().renderer().draw(draw);
    if(quiet_record_start)
        quiet_record_ns.fetch_add((sfr::host_monotonic_ns()-quiet_record_start)*quiet_draw_sampling,std::memory_order_relaxed);
#else
    graphics().renderer().draw(draw);
#endif
    if(raster_swapped) {
        try { const_cast<sfr::NativePresentation&>(presentation).set_raster_state(saved_viewport,saved_scissor); } catch(const std::exception&) {}
    }
    if(frame_metrics) frame_record_ms+=metrics_ms_since(record_start);
    ++frame_draws;
    // SFR_FRAME_DUMP=<present>: write the framebuffer every SFR_FRAME_DUMP_EVERY
    // draws of that one frame, to see which draw changes what is on screen.
    static const uint32_t dump_present=[]{ const char* t=std::getenv("SFR_FRAME_DUMP"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
    if(dump_present && sfr::present_count==dump_present) {
        static const uint32_t every=[]{ const char* t=std::getenv("SFR_FRAME_DUMP_EVERY"); const long n=t?std::strtol(t,nullptr,10):10; return uint32_t(n>0?n:10); }();
        if(frame_draws%every==0) {
            char path[256];
            std::snprintf(path,sizeof path,"out/frame-%03u.bmp",frame_draws);
            write_framebuffer(path);
            std::cerr << "NATIVE_FRAME_DUMP draw=" << frame_draws << " path=" << path
                      << " vs=0x" << std::hex << vs_object << " ps=0x" << ps_object
                      << " target=0x" << memory.load<uint32_t>(uint64_t(device)+0x3148) << std::dec
                      << " vertices=" << draw.vertex_count << " topology=" << uint32_t(draw.topology)
                      << " blend=" << draw.blend.blendEnabled << " mask=0x" << std::hex
                      << uint32_t(draw.write_mask) << std::dec << " depth=" << draw.depth_enabled
                      << " textures=" << std::hex;
            for(uint32_t slot=0;slot<4;++slot)
                std::cerr << (slot?",":"") << "0x" << (graphics().texture_fetch(slot)[1]&0xFFFFF000u);
            std::cerr << std::dec << '\n';
        }
    }
    if(draw_capture::capturing()) {
        std::ostringstream what;
        what << "lr=0x" << std::hex << ctx.lr << " vs=0x" << vs_object << " ps=0x" << ps_object
             << " target=0x" << memory.load<uint32_t>(uint64_t(device)+0x3148) << std::dec
             << " vertices=" << draw.vertex_count << " indices=" << draw.index_count << " stride=" << draw.stride
             << " topology=" << uint32_t(draw.topology) << " blend=" << draw.blend.blendEnabled
             << " mask=0x" << std::hex << uint32_t(draw.write_mask) << std::dec << " depth=" << draw.depth_enabled
             << " elements=";
        for(const auto& e:draw.elements)
            what << e.semanticName << e.semanticIndex << ':' << uint32_t(e.format) << '@' << e.slotIndex << '+'
                 << e.alignedByteOffset << ';';
        draw_capture::after_draw(frame_draws,what.str());
    }
    // SFR_DRAW_DUMP=N prints the vertices (as floats) of the first N draws.
    static const long draw_dump=[]{ const char* t=std::getenv("SFR_DRAW_DUMP"); return t?std::strtol(t,nullptr,10):0L; }();
    static long dumped=0;
    // SFR_DRAW_DUMP_SOURCE=<hex> limits the dump to one draw entry point.
    static const uint32_t dump_source=[]{ const char* t=std::getenv("SFR_DRAW_DUMP_SOURCE"); return t?uint32_t(std::strtoul(t,nullptr,16)):0u; }();
    if(dumped<draw_dump && (!dump_source || dump_source==source)) {
        ++dumped;
        std::cerr << "NATIVE_DRAW_DUMP index=" << dumped << " lr=0x" << std::hex << ctx.lr << std::dec << " floats=";
        for(size_t i=0;i+4<=draw.vertices.size();i+=4)
            std::cerr << (i?",":"") << std::bit_cast<float>(uint32_t(draw.vertices[i]|draw.vertices[i+1]<<8|draw.vertices[i+2]<<16|draw.vertices[i+3]<<24));
        std::cerr << " vs_c0..c7=";
        for(uint32_t i=0;i<32;++i) std::cerr << (i?",":"") << std::bit_cast<float>(draw.vertex_constants[i]);
        std::cerr << " ps_c0..c3=";
        for(uint32_t i=0;i<16;++i) std::cerr << (i?",":"") << std::bit_cast<float>(draw.pixel_constants[i]);
        std::cerr << " elements=";
        for(const auto& e:draw.elements) if(e.slotIndex==0) std::cerr << e.semanticName << e.semanticIndex << "@" << e.location << "/s" << e.slotIndex << "+" << e.alignedByteOffset << ";";
        std::cerr << '\n';
    }
    static const bool frame_trace=std::getenv("SFR_FRAME_TRACE")!=nullptr;
    if(frame_trace)
        std::cerr << "FRAME_DRAW lr=0x" << std::hex << ctx.lr << " ps=0x" << ps_object << std::dec
                  << " t0=" << draw.shared.texture_2d[0] << " count=" << count << " blend=" << draw.blend.blendEnabled
                  << " mask=" << int(draw.write_mask) << '\n';
    if(draw.shared.texture_2d[0]) ++frame_textured_draws;
    if(flat_trace_enabled()) {
        FlatDraw record{uint32_t(ctx.lr),vs_object,ps_object,draw.shared.texture_2d[0],draw.shared.texture_2d[1],
                        draw.shared.texture_2d[2],draw.shared.texture_2d[3],memory.load<uint32_t>(uint64_t(device)+0x3148),
                        count,bool(draw.blend.blendEnabled),uint8_t(draw.write_mask)};
        try {
            const auto fetch=sfr::decode_texture_fetch(graphics().texture_fetch(0));
            record.base=fetch.base_address; record.width=fetch.width; record.height=fetch.height; record.format=fetch.format;
        } catch(...) {}
        for(size_t i=0;i<record.vertex.size() && i*4+4<=draw.vertices.size();++i)
            record.vertex[i]=uint32_t(draw.vertices[i*4])|draw.vertices[i*4+1]<<8|draw.vertices[i*4+2]<<16|uint32_t(draw.vertices[i*4+3])<<24;
        for(size_t i=0;i<4;++i) record.constant[i]=std::bit_cast<float>(draw.pixel_constants[i]);
        flat_current.push_back(record);
    }
    // Each combination is logged once. Every draw asks, so a hashed set:
    // the ordered set's tree walk and node allocations cost about 0.06 ms of
    // an i5-3470 race frame (Issue #65).
    // In front of it, the combination last seen in each of 1024 slots: the
    // set's insert was still 1.2% of the main thread of an AYN Thor race.
    static std::unordered_set<uint64_t> seen=[]{ std::unordered_set<uint64_t> s; s.reserve(8192); return s; }();
    // Eight thousand slots, by the high bits of one more multiply: a race
    // frame draws some hundreds of combinations, and with a thousand slots
    // enough of them shared one to keep the set's insert at about 1.4% of
    // an AYN Thor race's main thread (Issue #176).
    // (A Windows race: 30% of the draws went on to the set; now 0.9%.)
    static std::array<uint64_t,8192> recent{};
    const uint64_t combination=(uint64_t(vs_object)*0x9E3779B97F4A7C15ull)^(uint64_t(ps_object)*0xC2B2AE3D27D4EB4Full)^
                               (uint64_t(draw.shared.texture_2d[0])<<20)^primitive;
    uint64_t& recent_slot=recent[size_t(((combination^(combination>>31))*0x9E3779B97F4A7C15ull)>>51)];
    if(recent_slot==combination) return true;
    recent_slot=combination;
    if(seen.insert(combination).second)
        std::cerr << "NATIVE_DRAW source=0x" << std::hex << source << std::dec << " primitive=" << primitive
                  << " count=" << count << " stride=" << stride
                  << " vs=0x" << std::hex << vs_object << " ps=0x" << ps_object << " texture0=" << std::dec
                  << draw.shared.texture_2d[0] << " textures1..3=" << draw.shared.texture_2d[1] << ','
                  << draw.shared.texture_2d[2] << ',' << draw.shared.texture_2d[3] << " write_mask=0x" << std::hex << int(draw.write_mask)
                  << " booleans=0x" << draw.shared.booleans << std::dec << " depth=" << draw.depth_enabled
                  << " blend=" << draw.blend.blendEnabled << " alpha_test=" << alpha_test
                  << " lr=0x" << std::hex << ctx.lr << std::dec << '\n';
    return true;
}

// Guest vertex data, read in place: native_draw only reads it.
static std::span<const uint8_t> guest_bytes(uint32_t address, uint64_t size) {
    auto& memory=*sfr::active_memory;
    if(size>0x100000) throw sfr::RuntimeStop("native-draw",address,"vertex data is too large");
    memory.check(address,size);
    return {memory.base()+address,size_t(size)};
}

// DrawVerticesUP(device, primitive, vertex count, data, stride).
// Whether a few vertices drawn from the CPU put a position out of all reach:
// not finite, or beyond 1e15 in any component. A HUD sprite of the race
// (texture 0x1393D000, drawn through 824C08A4) parks itself out of sight that
// way, at about 1e9 most frames and about 1e25 now and then, both x and y
// alike. The console's GPU drops such a primitive. Here a frame now and then
// rasterized it across the whole screen, a frame of flat grey with only the
// Kinect icon drawn after it.
static bool position_out_of_reach(uint32_t device, std::span<const uint8_t> vertices, uint32_t count, uint32_t stride) {
    if(count>64) return false;
    auto& memory=*sfr::active_memory;
    const uint32_t declaration=memory.load<uint32_t>(uint64_t(device)+11992);
    if(!declaration) return false;
    const uint32_t elements=memory.load<uint32_t>(uint64_t(declaration)+24);
    for(uint32_t i=0;i<elements && i<16;++i) {
        const uint64_t e=uint64_t(declaration)+52+12*i;
        if(memory.load<uint16_t>(e)!=0 || memory.load<uint8_t>(e+9)!=0 || memory.load<uint8_t>(e+10)!=0) continue;  // stream 0 POSITION0
        const uint32_t offset=memory.load<uint16_t>(e+2);
        const auto format=sfr::declaration_format(memory.load<uint32_t>(e+4));
        if(!format) return false;
        const uint32_t components=format->format==plume::RenderFormat::R32G32_FLOAT ? 2
            : format->format==plume::RenderFormat::R32G32B32_FLOAT ? 3
            : format->format==plume::RenderFormat::R32G32B32A32_FLOAT ? 4 : 0;
        if(!components || offset+components*4>stride) return false;
        for(uint32_t v=0;v<count;++v)
            for(uint32_t c=0;c<components;++c) {
                const uint8_t* at=vertices.data()+size_t(v)*stride+offset+c*4;
                const float value=std::bit_cast<float>(uint32_t(at[0])<<24|uint32_t(at[1])<<16|uint32_t(at[2])<<8|at[3]);
                if(!std::isfinite(value) || std::fabs(value)>1e15f) return true;
            }
        return false;
    }
    return false;
}

SFR_GRAPHICS_HOOK(sub_824F5288) {
    sfr::enter_function(ctx,"sub_824F5288",0x824F5288);
    const DrawCallClock draw_call_clock;
    const uint32_t count=ctx.r5.u32, stride=ctx.r7.u32;
    const auto vertices=guest_bytes(ctx.r6.u32,uint64_t(count)*stride);
    if(position_out_of_reach(ctx.r3.u32,vertices,count,stride)) {
        static std::atomic<uint64_t> dropped{0};
        const uint64_t n=dropped.fetch_add(1,std::memory_order_relaxed)+1;
        if((n&(n-1))==0)
            std::cerr << "NATIVE_DRAW_OUT_OF_REACH lr=0x" << std::hex << ctx.lr << std::dec << " count=" << n << char(10);
        return;
    }
    native_draw(ctx,0x824F5288,ctx.r3.u32,ctx.r4.u32,count,vertices,stride);
}

// Stream 0 as SetStreamSource stored it: vertex fetch constant in slot 95
// (device +0x778: physical address | 3, then endian and size in bytes) and
// the stride in dwords at +12704.
struct Stream0 { uint32_t physical, size, stride; };
// Draws with no vertices at all, counted so that a run says how many it left
// out instead of silently drawing nothing.
static void note_empty_stream(uint32_t source) {
    static std::atomic<uint64_t> skipped{0};
    const uint64_t count=skipped.fetch_add(1,std::memory_order_relaxed)+1;
    if((count&(count-1))==0)
        std::cerr << "NATIVE_DRAW_EMPTY source=0x" << std::hex << source << std::dec << " count=" << count << char(10);
}
static Stream0 stream0(uint32_t device) {
    auto& memory=*sfr::active_memory;
    const uint32_t fetch0=memory.load<uint32_t>(uint64_t(device)+0x778), fetch1=memory.load<uint32_t>(uint64_t(device)+0x77C);
    const uint32_t stride=uint32_t(memory.load<uint8_t>(uint64_t(device)+12704))*4;
    if((fetch0&3)!=3) throw sfr::RuntimeStop("native-draw",fetch0,"stream 0 has no vertex fetch constant");
    // Word 1: endian (bits 0..1, 2 = 8-in-32 as swap_words assumes) and the size.
    if((fetch1&3)!=2) throw sfr::RuntimeStop("native-draw",fetch1,"unsupported vertex buffer endianness");
    // A stride of zero reads nothing: the draw has no vertices at all. The
    // avatar asks for one when it has no assets, so it is skipped and counted
    // rather than stopping the game. Everything else about the stream still
    // has to be right.
    if(!stride) return {};
    return {fetch0&0x1FFFFFFCu,fetch1&0x03FFFFFCu,stride};
}

// DrawVertices(device, primitive, start vertex, vertex count) from stream 0.
// SetStreamSource stored stream 0's vertex fetch constant (fetch slot 95,
// device +0x778: physical address | 3, then the byte size) and its stride
// in dwords at +12704; the draw reads the buffer through that constant
// (word 0: byte address | type 3).
SFR_GRAPHICS_HOOK(sub_824F52D0) {
    sfr::enter_function(ctx,"sub_824F52D0",0x824F52D0);
    const DrawCallClock draw_call_clock;
    auto& memory=*sfr::active_memory;
    const uint32_t device=ctx.r3.u32, primitive=ctx.r4.u32, start=ctx.r5.u32, count=ctx.r6.u32;
    const auto stream=stream0(device);
    if(!stream.stride) { note_empty_stream(0x824F52D0); return; }
    if(uint64_t(start)+count>stream.size/stream.stride)
        throw sfr::RuntimeStop("native-draw",start,"draw exceeds the stream 0 vertex buffer");
    const uint64_t bytes=uint64_t(count)*stream.stride;
    const uint32_t data=sfr::NativeRenderer::guest_address(memory,stream.physical+start*stream.stride,bytes);
    native_draw(ctx,0x824F52D0,device,primitive,count,guest_bytes(data,bytes),stream.stride,{},0,
                stream.physical+start*stream.stride);
    static const bool movie_trace=std::getenv("SFR_MOVIE_TRACE")!=nullptr;
    if(movie_trace) {
        static uint32_t traced=0;
        if(traced++%15==0)
            std::cerr << "MOVIE_DRAW y=0x" << std::hex << (graphics().texture_fetch(0)[1]&0xFFFFF000u)
                      << " u=0x" << (graphics().texture_fetch(1)[1]&0xFFFFF000u) << std::dec << '\n';
    }
}

// DrawIndexedVertices(device, primitive, base vertex, start index, index
// count) from stream 0 and the index buffer SetIndices stored at +12612
// (Common bit 31: 32-bit indices; +24: address). The vertices are gathered
// in index order; a strip cut by primitive restart becomes a triangle list.
// Gathering copies one vertex at a time. With the stride known at compile
// time each copy is a couple of moves; with a run-time size it is a call into
// the generic memcpy, and a race frame makes a million of those, which the
// host profile shows as its single largest cost (docs/performance.md).
template<size_t Stride>
static void gather_stride(uint8_t* destination,const uint8_t* source,const uint32_t* order,size_t count) {
    for(size_t i=0;i<count;++i)
        std::memcpy(destination+i*Stride,source+size_t(order[i])*Stride,Stride);
}

static void gather_vertices(uint8_t* destination,const uint8_t* source,const uint32_t* order,size_t count,
                            uint32_t stride) {
    switch(stride) {
    case 8:  gather_stride<8>(destination,source,order,count);  return;
    case 12: gather_stride<12>(destination,source,order,count); return;
    case 16: gather_stride<16>(destination,source,order,count); return;
    case 20: gather_stride<20>(destination,source,order,count); return;
    case 24: gather_stride<24>(destination,source,order,count); return;
    case 28: gather_stride<28>(destination,source,order,count); return;
    case 32: gather_stride<32>(destination,source,order,count); return;
    case 36: gather_stride<36>(destination,source,order,count); return;
    case 40: gather_stride<40>(destination,source,order,count); return;
    case 44: gather_stride<44>(destination,source,order,count); return;
    case 48: gather_stride<48>(destination,source,order,count); return;
    default: break;
    }
    for(size_t i=0;i<count;++i)
        std::memcpy(destination+i*stride,source+size_t(order[i])*stride,stride);
}

// The indices of an index buffer the title leaves unwritten, kept in a GPU
// buffer by the vertex cache's rules (NativeRenderer::vertex_cache): most of a
// race's index buffers never change, and decoding them (byte swap and range
// scan) and copying 3 MB a frame of them into the upload ring cost about
// 0.5 ms of an i5-3470 race frame and flushed its caches (Issue #65). A kept
// buffer is decoded once, straight into the GPU buffer; its range (lowest and
// highest index) is kept here. Not for primitive restart, whose strips are
// rebuilt. A CPU-side copy of the decoded indices was measured and was slower:
// reading it cold cost more than decoding. SFR_INDEX_CACHE=0 turns it off.
struct KeptIndexKey {
    uint32_t physical,count,base; bool wide;
    bool operator==(const KeptIndexKey&) const = default;
};
struct KeptIndexKeyHash {
    size_t operator()(const KeptIndexKey& k) const noexcept {
        return size_t((uint64_t(k.physical)*0x9E3779B97F4A7C15ull)^(uint64_t(k.count)*0xC2B2AE3D27D4EB4Full)^
                      (uint64_t(k.base)<<17)^(k.wide?1:0));
    }
};
struct KeptIndices {
    const plume::RenderBuffer* buffer=nullptr;
    sfr::IndexScan scan;
};
static KeptIndices kept_indices(sfr::GuestMemory& memory,uint32_t physical,const uint8_t* bytes,uint32_t count,
                                bool wide,uint32_t base) {
    static const bool enabled=[]{ const char* t=std::getenv("SFR_INDEX_CACHE"); return !t || *t!='0'; }();
    if(!enabled) return {};
    static std::unordered_map<KeptIndexKey,sfr::IndexScan,KeptIndexKeyHash> scans;
    if(scans.size()>=65536) scans.clear();  // the buffers stay; their next fill records the range again
    const KeptIndexKey key{physical,count,base,wide};
    // A layout no vertex format uses (its top bit), with what makes the
    // decoded words differ for the same guest bytes.
    const uint64_t layout=(1ull<<63)|(uint64_t(base)<<1)|(wide?1u:0u);
    const auto cached=graphics().renderer().vertex_cache(memory,physical,uint64_t(count)*(wide?4:2),
                                                         uint64_t(count)*4,layout,true);
    if(!cached.buffer) return {};
    if(!cached.fill.empty()) {
        const auto scan=sfr::decode_indices(bytes,count,wide,base,false,reinterpret_cast<uint32_t*>(cached.fill.data()));
        scans[key]=scan;
        return {cached.buffer,scan};
    }
    const auto found=scans.find(key);
    if(found==scans.end()) return {};
    return {cached.buffer,found->second};
}

// SFR_STREAM_CACHE (default on; Test options): sub_824F56E8 draws scattered
// indices from a whole kept stream instead of gathering their vertices.
static bool stream_cache_enabled() {
    static const bool on=[]{ const char* t=std::getenv("SFR_STREAM_CACHE"); return !t || *t!='0'; }();
    return on;
}
// The guest view a physical range is readable at (as guest_address finds
// it), or 0 when none is: asked, not thrown, as the caller has another way.
static uint32_t readable_view(sfr::GuestMemory& memory,uint32_t physical,uint64_t size) {
    for(const uint64_t candidate:{uint64_t(physical)+0xE0000000u-0x1000u,uint64_t(physical)|0xA0000000u,
                                  uint64_t(physical)|0xC0000000u})
        if(candidate+size<=0x100000000ull && memory.readable(candidate,size)) return uint32_t(candidate);
    return 0;
}

SFR_GRAPHICS_HOOK(sub_824F56E8) {
    sfr::enter_function(ctx,"sub_824F56E8",0x824F56E8);
    const DrawCallClock draw_call_clock;
    if(skip_draws() || !rendering_this_frame()) return;
    auto& memory=*sfr::active_memory;
    const uint32_t device=ctx.r3.u32, base_vertex=ctx.r5.u32, start=ctx.r6.u32, count=ctx.r7.u32;
    uint32_t primitive=ctx.r4.u32;
    const uint32_t buffer=memory.load<uint32_t>(uint64_t(device)+12612);
    if(!buffer) throw sfr::RuntimeStop("native-draw",device,"indexed draw without an index buffer");
    const bool wide=(memory.load<uint32_t>(buffer)&0x80000000u)!=0;
    const uint32_t address=memory.load<uint32_t>(uint64_t(buffer)+24);
    // Physical address as the original computes it (the 0xE0000000 view is 4 KiB ahead).
    const uint32_t index_physical=(address&0x1FFFFFFFu)+(address>=0xE0000000u?0x1000u:0u);
    const uint32_t index_size=wide?4:2;
    if(!count || count>0x40000) throw sfr::RuntimeStop("native-draw",count,"unsupported index count");
    const IndexedDrawScope indexed_site(count,uint64_t(index_physical)+uint64_t(start)*index_size);
    const uint32_t indices=sfr::NativeRenderer::guest_address(memory,index_physical+start*index_size,uint64_t(count)*index_size);
    const auto stream=stream0(device);
    if(!stream.stride) { note_empty_stream(0x824F5570); return; }
    const uint32_t vertex_count=stream.size/stream.stride;
    if(frame_metrics && frame_streams.emplace(stream.physical,stream.size).second) frame_stream_bytes+=stream.size;
    const uint32_t restart=wide?0xFFFFFFFFu:0xFFFFu;
    const bool restart_enabled=graphics().render_state().primitive_restart_enabled.value_or(false);
    // One range check for the whole index buffer, then plain big-endian reads:
    // a per-access check for each of a million indices a frame costs more than
    // reading them (docs/performance.md).
    memory.check(indices,uint64_t(count)*index_size);
    const uint8_t* index_bytes=memory.base()+indices;
    frame_indices+=count;
    const auto index_start=metrics_clock();
    static thread_local std::vector<uint32_t> order;
    const KeptIndices kept=restart_enabled ? KeptIndices{}
        : kept_indices(memory,index_physical+start*index_size,index_bytes,count,wide,base_vertex);

    bool decoded=false;
    const auto decode=[&] {
        order.resize(count);
        decoded=true;
        return sfr::decode_indices(index_bytes,count,wide,base_vertex,restart_enabled,order.data());
    };
    const sfr::IndexScan scan=kept.buffer ? kept.scan : decode();
    if(frame_metrics) { ++frame_indexed_draws; if(kept.buffer) ++frame_kept_index_draws; }
    const bool cut=scan.restart;
    const uint32_t lowest=scan.lowest, highest=scan.highest;
    if(lowest<=highest && highest>=vertex_count)
        throw sfr::RuntimeStop("native-draw",highest,"index exceeds the stream 0 vertex buffer");
    if(frame_metrics) frame_index_ms+=metrics_ms_since(index_start);
    if(lowest>highest) return;  // restart indices only
    // Only the vertices the indices reach are located and checked: the title
    // binds streams of megabytes and draws small pieces of them, and checking
    // the whole stream for every draw walked hundreds of page flags each time.
    const uint64_t used=uint64_t(highest-lowest+1)*stream.stride;
    const uint32_t used_address=sfr::NativeRenderer::guest_address(memory,stream.physical+lowest*stream.stride,used);
    memory.check(used_address,used);
    const uint8_t* const used_bytes=memory.base()+used_address;
    // Uploading the block of the stream the indices reach, and letting the GPU
    // do the indexing, replaces one small copy per vertex with one large one.
    // A draw whose indices are scattered over far more of the stream than it
    // uses keeps the gather, which copies less.
    if(!cut) {
        const uint64_t block=uint64_t(highest-lowest+1);
        if(block<=4*uint64_t(count) && used<=0x800000) {
            const auto copy_start=metrics_clock();
            // Read in place (native_draw swaps it into the upload ring). The
            // indices keep their stream numbering; the base vertex location
            // moves the block back to the start.
            const std::span<const uint8_t> window(used_bytes,size_t(used));
            if(frame_metrics) frame_gather_ms+=metrics_ms_since(copy_start);
            if(kept.buffer) native_draw(ctx,0x824F56E8,device,primitive,uint32_t(block),window,stream.stride,{},
                                        -int32_t(lowest),stream.physical+lowest*stream.stride,kept.buffer,count);
            else native_draw(ctx,0x824F56E8,device,primitive,uint32_t(block),window,stream.stride,order,
                             -int32_t(lowest),stream.physical+lowest*stream.stride);
            return;
        }
        // Indices scattered over far more of the stream than they use (the
        // race's stage meshes, about a hundred draws a frame): the whole
        // stream, kept in a GPU buffer while the title leaves it unwritten,
        // is drawn with the kept indices, which number its vertices already.
        // Gathering, swapping and repacking those draws' vertices again every
        // frame took about 1 ms of an AYN Thor race frame's main thread
        // (Issue #176). A stream that is not kept (written by the title, or
        // in the frames before it is kept) is gathered below as before.
        // Not for the race HUD's draws (824C08A4), whose placement reads
        // their vertices. SFR_STREAM_CACHE=0 gathers every such draw.
        const uint64_t stream_bytes=uint64_t(vertex_count)*stream.stride;
        if(kept.buffer && stream_cache_enabled() && uint32_t(ctx.lr)!=0x824C08A4 && stream_bytes<=0x800000) {
            if(const uint32_t whole=readable_view(memory,stream.physical,stream_bytes);
               whole && native_draw(ctx,0x824F56E8,device,primitive,vertex_count,
                                    std::span<const uint8_t>(memory.base()+whole,size_t(stream_bytes)),stream.stride,{},0,
                                    stream.physical,kept.buffer,count,true))
                return;
        }
    }
    if(!decoded) decode();  // the paths below rework the indices themselves
    if(cut) {
        const auto cut_start=metrics_clock();
        if(primitive!=6) throw sfr::RuntimeStop("native-draw",primitive,"primitive restart outside a triangle strip");
        // Each strip segment as triangles, alternating winding like the strip.
        std::vector<uint32_t> list;
        for(size_t first=0;first<order.size();) {
            size_t end=first;
            while(end<order.size() && order[end]!=restart) ++end;
            for(size_t k=first;k+2<end;++k) {
                const bool odd=((k-first)&1)!=0;
                list.insert(list.end(),{order[odd?k+1:k],order[odd?k:k+1],order[k+2]});
            }
            first=end+1;
        }
        order=std::move(list);
        primitive=4;
        if(frame_metrics) frame_cut_ms+=metrics_ms_since(cut_start);
    }
    if(order.empty()) return;
    // The vertices are gathered in index order rather than uploaded whole with
    // an index buffer: the title binds one large stream and draws small pieces
    // of it, so uploading the stream for every draw is far more data (measured
    // in docs/performance.md).
    const auto gather_start=metrics_clock();
    for(auto& vertex:order) vertex-=lowest;  // numbered from the checked range
    const std::span<uint8_t> gathered=byte_scratch(order.size()*stream.stride);
    gather_vertices(gathered.data(),used_bytes,order.data(),order.size(),stream.stride);
    if(frame_metrics) { ++frame_gathered_draws; frame_gathered_bytes+=gathered.size(); }
    if(frame_metrics) frame_gather_ms+=metrics_ms_since(gather_start);
    native_draw(ctx,0x824F56E8,device,primitive,uint32_t(order.size()),gathered,stream.stride);
}

// InsertCallback(device, type, callback, context): the original writes a
// packet the GPU turns into an interrupt that runs callback(context) once the
// preceding commands complete. Native draws are recorded (their data copied)
// immediately and complete with the frame, so the callback runs at present.
SFR_GRAPHICS_HOOK(sub_824F8AD8) {
    sfr::enter_function(ctx,"sub_824F8AD8",0x824F8AD8);
    if(ctx.r3.u32!=sfr::GuestGraphics::device_address)
        throw sfr::RuntimeStop("native-callback",ctx.r3.u32,"callback on a non-native device");
    static uint32_t reported=0;
    if(reported++<4)
        std::cerr << "NATIVE_GPU_CALLBACK type=0x" << std::hex << ctx.r4.u32 << " callback=0x" << ctx.r5.u32
                  << " context=0x" << ctx.r6.u32 << " lr=0x" << ctx.lr << std::dec << '\n';
    frame_callbacks.emplace_back(ctx.r5.u32,ctx.r6.u32);
}

SFR_GRAPHICS_HOOK(sub_824F6DC8) {
    sfr::enter_function(ctx,"sub_824F6DC8",0x824F6DC8);
    if(!rendering_this_frame()) return;
    // RT0 as SetRenderTarget left it: the native colour surface, or one of the
    // title's own while SFR_ALLOW_RENDER_TARGETS aliases them to it.
    const uint32_t target=sfr::active_memory->load<uint32_t>(uint64_t(ctx.r3.u32)+0x3148);
    const bool foreign=target!=sfr::GuestGraphics::color_handle;
    // A clear belongs to the pass that follows it (see native_draw).
    static const bool skip_foreign=[]{ const char* t=std::getenv("SFR_SKIP_FOREIGN_TARGETS"); return t && *t!='0'; }();
    const bool submitted=foreign && sfr::GuestGraphics::foreign_render_targets && skip_foreign ? false
        : graphics().clear(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,
                           ctx.r7.u32,float(ctx.f1.f64),ctx.r9.u32);
    // A clear in the flat-frame record: vs 0xC1EA, ps its colour, t0 its flags.
    if(flat_trace_enabled())
        flat_current.push_back({uint32_t(ctx.lr),0xC1EA,ctx.r7.u32,ctx.r6.u32,ctx.r4.u32,0,0,target,0,false,0});
    static const bool clear_log=[] {const char* t=std::getenv("SFR_VIEWPORT_LOG");return t && *t=='1';}();
    if(sfr::graphics_trace() || (clear_log && sfr::present_count%60==0)) std::cerr << "NATIVE_CLEAR source=0x824f6dc8 device=0x" << std::hex << ctx.r3.u32
              << " flags=0x" << ctx.r6.u32 << " argb=0x" << ctx.r7.u32
              << " target=0x" << target << " depth_target=0x" << sfr::active_memory->load<uint32_t>(uint64_t(ctx.r3.u32)+0x3158) << std::dec
              << " depth=" << ctx.f1.f64 << " stencil=" << ctx.r9.u32
              << " submitted=" << submitted << '\n';
}

SFR_GRAPHICS_HOOK(sub_824E96C8) {
    sfr::enter_function(ctx,"sub_824E96C8",0x824E96C8);
    // Sample viewport requests/results without enabling per-draw graphics
    // logging. One presented frame per second retains every pass in it.
    static const bool viewport_log=[] {const char* t=std::getenv("SFR_VIEWPORT_LOG");return t && *t=='1';}();
    const bool trace=sfr::graphics_trace() || (viewport_log && sfr::present_count%60==0);
    if(sfr::active_memory) {
        sfr::active_memory->check(ctx.r4.u32,24);
        if(trace) {
            std::cerr << "NATIVE_VIEWPORT_REQUEST address=0x" << std::hex << ctx.r4.u32 << " words=";
            for(uint32_t offset=0;offset<24;offset+=4)
                std::cerr << (offset?",":"") << sfr::active_memory->load<uint32_t>(uint64_t(ctx.r4.u32)+offset);
            std::cerr << std::dec << '\n';
        }
    }
    // SFR_ASPECT_TRACE_VIEWS=1: each guest caller of a viewport narrower than
    // the frame, once, with what it asked for (two-player layouts).
    static const bool trace_views=[]{ const char* t=std::getenv("SFR_ASPECT_TRACE_VIEWS"); return t && *t=='1'; }();
    if(trace_views && sfr::active_memory) {
        static std::set<std::pair<uint32_t,uint64_t>> seen;
        auto& memory=*sfr::active_memory;
        const uint32_t x=memory.load<uint32_t>(uint64_t(ctx.r4.u32)),w=memory.load<uint32_t>(uint64_t(ctx.r4.u32)+8);
        if(w<graphics().presentation().width() && seen.emplace(uint32_t(ctx.lr),(uint64_t(x)<<32)|w).second)
            std::cerr << "ASPECT_VIEW lr=0x" << std::hex << uint32_t(ctx.lr) << std::dec << " x=" << x << " width=" << w
                      << " height=" << memory.load<uint32_t>(uint64_t(ctx.r4.u32)+12) << '\n';
    }
    // A widened two-player race (aspect::race_layout_width, set at the device
    // reset): the title's per-player view table (8222B6F8) still holds the
    // 880-wide layout, 0..440 and 440..880 for the halves and 0..880 whole.
    // The same places in the widened layout are W/2 and W; the table entry is
    // rewritten in place, once, as the title would have laid it out.
    if(sfr::active_memory && sfr::aspect::two_player_wide()) {
        auto& memory=*sfr::active_memory;
        const uint32_t device=ctx.r3.u32, descriptor=ctx.r4.u32;
        const uint32_t race=memory.load<uint32_t>(uint64_t(device)+0x35BC);
        const uint32_t target=memory.load<uint32_t>(uint64_t(device)+0x3148);
        constexpr uint32_t narrow=sfr::aspect::title_calibration_width, half=narrow/2;
        if(race>narrow && (target==sfr::GuestGraphics::color_handle || target==sfr::GuestGraphics::depth_handle) &&
           memory.load<uint32_t>(uint64_t(descriptor)+4)==0 &&
           memory.load<uint32_t>(uint64_t(descriptor)+12)==sfr::aspect::title_layout_height) {
            const uint32_t x=memory.load<uint32_t>(uint64_t(descriptor)),w=memory.load<uint32_t>(uint64_t(descriptor)+8);
            // An entry rewritten before still holds what was written: at 32:9 a
            // widened half is 880 wide itself and must not be widened again.
            static std::unordered_map<uint32_t,std::pair<uint32_t,uint32_t>> rewritten;
            const auto previous=rewritten.find(descriptor);
            const bool done=previous!=rewritten.end() && previous->second==std::pair{x,w};
            // A half is always the split's; a whole 880 view only while one is
            // on screen (or a Tag Race, whose two hold hands in one view).
            const bool is_half=(x==0 && w==half) || x==half;
            if(!done && (is_half || (x==0 && w==narrow &&
                                     (graphics().split_frame() || memory.load<uint8_t>(0x83E515E7)==2)))) {
                const uint32_t new_x=x==half ? race/2 : x, new_w=w==half ? race/2 : race;
                memory.check_write(uint64_t(descriptor),12);
                memory.store<uint32_t>(uint64_t(descriptor),new_x);
                memory.store<uint32_t>(uint64_t(descriptor)+8,new_w);
                rewritten[descriptor]={new_x,new_w};
            }
        }
    }
    const bool updated=graphics().set_viewport(ctx.r3.u32,ctx.r4.u32);
    if(!trace) return;
    const auto& v=graphics().presentation().raster_state().viewport();
    std::cerr << "NATIVE_VIEWPORT source=0x824e96c8 x=" << v.x << " y=" << v.y
              << " width=" << v.width << " height=" << v.height
              << " min_depth=" << v.minDepth << " max_depth=" << v.maxDepth << " updated=" << updated;
    if(sfr::active_memory) {
        auto& memory=*sfr::active_memory;
        const uint32_t target=memory.load<uint32_t>(uint64_t(ctx.r3.u32)+0x3148);
        std::cerr << " target=0x" << std::hex << target
                  << " depth=0x" << memory.load<uint32_t>(uint64_t(ctx.r3.u32)+0x3158)
                  << std::dec << " back_buffer=" << memory.load<uint32_t>(uint64_t(ctx.r3.u32)+0x35BC)
                  << "x" << memory.load<uint32_t>(uint64_t(ctx.r3.u32)+0x35C0);
        // Render-surface dimensions use the +36 layout read by sub_824E9460,
        // not the texture-fetch layout at the same offset in a texture.
        if(target && target!=sfr::GuestGraphics::color_handle && target!=sfr::GuestGraphics::depth_handle) try {
            const uint32_t size=memory.load<uint32_t>(uint64_t(target)+36);
            std::cerr << " surface=" << (((size>>18)&0x3FFFu)+1)
                      << "x" << (((size>>3)&0x7FFFu)+1);
        } catch(const sfr::RuntimeStop&) {
            std::cerr << " surface=unreadable";
        }
    }
    std::cerr << '\n';
}

SFR_GRAPHICS_HOOK(sub_824E8C70) {
    sfr::enter_function(ctx,"sub_824E8C70",0x824E8C70);
    graphics().set_scissor(ctx.r3.u32,ctx.r4.u32);
    std::cerr << "NATIVE_SCISSOR source=0x824e8c70 rectangle=0x" << std::hex << ctx.r4.u32 << std::dec << '\n';
}

SFR_GRAPHICS_HOOK(sub_824E96B8) {
    sfr::enter_function(ctx,"sub_824E96B8",0x824E96B8);
    graphics().set_scissor_enabled(ctx.r3.u32,ctx.r4.u32);
    std::cerr << "NATIVE_SCISSOR_ENABLE source=0x824e96b8 value=" << ctx.r4.u32 << '\n';
}

SFR_GRAPHICS_HOOK(sub_824E9218) {
    sfr::enter_function(ctx,"sub_824E9218",0x824E9218);
    graphics().set_blend_control(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32);
    // The original void setter has no return value. State is retained for
    // future PSO construction; the original setter submits no GPU commands.
    if(sfr::graphics_trace()) std::cerr << "NATIVE_BLEND_CONTROL source=0x824e9218 target=" << ctx.r4.u32
              << " packed=0x" << std::hex << ctx.r5.u32 << std::dec
              << " state=retained-for-pipeline\n";
}

// SetTexture(device, slot, texture, dirty mask): the native setter performs the
// original fetch-constant merge; host resources are created when a draw uses them.
SFR_GRAPHICS_HOOK(sub_824F4220) {
    sfr::enter_function(ctx,"sub_824F4220",0x824F4220);
    graphics().set_texture(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u64);
    if(!sfr::graphics_trace()) return;
    std::cerr << "NATIVE_TEXTURE_BIND source=0x824f4220 slot=" << ctx.r4.u32
              << " texture=0x" << std::hex << graphics().texture_binding(ctx.r4.u32)
              << " mask=0x" << ctx.r6.u64 << std::dec;
    if(!ctx.r5.u32) {
        std::cerr << " lr=0x" << std::hex << ctx.lr << std::dec << " state=unbound\n";
        return;
    }
    const auto words=graphics().texture_fetch(ctx.r4.u32);
    const auto f=sfr::decode_texture_fetch(words);
    std::cerr << " fetch=" << std::hex;
    for(size_t i=0;i<words.size();++i) std::cerr << (i?",":"") << words[i];
    std::cerr << std::dec << " type=" << f.type << " format=" << f.format << " endian=" << f.endian
              << " dimension=" << static_cast<int>(f.dimension) << " size=" << f.width << 'x' << f.height << 'x' << f.depth
              << " tiled=" << f.tiled << " pitch=" << f.pitch << " base=0x" << std::hex << f.base_address
              << " mips=0x" << f.mip_address << std::dec << " levels=" << f.min_mip << ".." << f.max_mip
              << " packed=" << f.packed_mips << " lr=0x" << std::hex << ctx.lr << std::dec
              << " state=fetch-retained\n";
}

SFR_GRAPHICS_HOOK(sub_824E7F68) {
    sfr::enter_function(ctx,"sub_824E7F68",0x824E7F68);
    graphics().set_primitive_restart(ctx.r3.u32,ctx.r4.u32);
    std::cerr << "NATIVE_PRIMITIVE_RESTART source=0x824e7f68 value=0x" << std::hex << ctx.r4.u32
              << std::dec << " enabled=" << *graphics().render_state().primitive_restart_enabled
              << " retained=1\n";
}

SFR_GRAPHICS_HOOK(sub_824ED770) {
    sfr::enter_function(ctx,"sub_824ED770",0x824ED770);
    create_shader(ctx,base,sfr::ShaderStage::vertex,__imp__sub_824ED770);
}
SFR_GRAPHICS_HOOK(sub_824E6A08) { set_render_state(ctx,"sub_824E6A08",0x824E6A08,sfr::RenderState::alpha_test_enable); }
SFR_GRAPHICS_HOOK(sub_824E6EC8) { set_render_state(ctx,"sub_824E6EC8",0x824E6EC8,sfr::RenderState::alpha_function); }
SFR_GRAPHICS_HOOK(sub_824E6E68) { set_render_state(ctx,"sub_824E6E68",0x824E6E68,sfr::RenderState::alpha_reference); }
SFR_GRAPHICS_HOOK(sub_824E70D0) { set_render_state(ctx,"sub_824E70D0",0x824E70D0,sfr::RenderState::depth_enable); }
SFR_GRAPHICS_HOOK(sub_824E7140) { set_render_state(ctx,"sub_824E7140",0x824E7140,sfr::RenderState::depth_function); }
SFR_GRAPHICS_HOOK(sub_824E7110) { set_render_state(ctx,"sub_824E7110",0x824E7110,sfr::RenderState::depth_write); }
SFR_GRAPHICS_HOOK(sub_824E69A8) { set_render_state(ctx,"sub_824E69A8",0x824E69A8,sfr::RenderState::cull_mode); }
SFR_GRAPHICS_HOOK(sub_824E6A40) { set_blend_request(ctx,"sub_824E6A40",0x824E6A40,sfr::BlendRequest::enable); }
SFR_GRAPHICS_HOOK(sub_824E6B60) { set_blend_request(ctx,"sub_824E6B60",0x824E6B60,sfr::BlendRequest::source); }
SFR_GRAPHICS_HOOK(sub_824E6BF0) { set_blend_request(ctx,"sub_824E6BF0",0x824E6BF0,sfr::BlendRequest::destination); }
SFR_GRAPHICS_HOOK(sub_824E6AD0) { set_blend_request(ctx,"sub_824E6AD0",0x824E6AD0,sfr::BlendRequest::operation); }
SFR_GRAPHICS_HOOK(sub_824E8248) { set_sampler_filter(ctx,"sub_824E8248",0x824E8248,sfr::SamplerFilter::minification); }
SFR_GRAPHICS_HOOK(sub_824E83F0) { set_sampler_filter(ctx,"sub_824E83F0",0x824E83F0,sfr::SamplerFilter::magnification); }
SFR_GRAPHICS_HOOK(sub_824ED588) {
    sfr::enter_function(ctx,"sub_824ED588",0x824ED588);
    create_shader(ctx,base,sfr::ShaderStage::pixel,__imp__sub_824ED588);
}

// D3DDevice_Resolve(device, flags, source rectangle, destination texture, ...):
// the title copies what it rendered (flags bits 0..2 name the source: 0..3 a
// render target, 4 the depth surface) into a texture it samples afterwards.
// The native backend renders into its own framebuffer and has no offscreen
// targets yet, so nothing is copied; with SFR_ALLOW_RENDER_TARGETS=1 this
// reports what a race resolves instead of stopping.
SFR_GRAPHICS_HOOK(sub_824FAB08) {
    sfr::enter_function(ctx,"sub_824FAB08",0x824FAB08);
    if(!rendering_this_frame()) return;
    auto& memory=*sfr::active_memory;
    const uint32_t flags=ctx.r4.u32, destination=ctx.r6.u32;
    uint32_t destination_base=0,width=0,height=0,format=0;
    if(destination) {
        try {
            sfr::FetchWords words{};
            for(size_t i=0;i<words.size();++i) words[i]=memory.load<uint32_t>(uint64_t(destination)+28+i*4);
            const auto fetch=sfr::decode_texture_fetch(words);
            // The destination surface names its memory through one of the
            // mapped views; a draw samples the same memory by its physical
            // address, which is what the resolved copy has to be keyed on.
            destination_base=fetch.base_address;
            if(destination_base>=0xE0000000u) destination_base=destination_base-0xE0000000u+0x1000u;
            else if(destination_base>=0xA0000000u) destination_base&=0x1FFFFFFFu;
            width=fetch.width; height=fetch.height; format=fetch.format;
        } catch(const sfr::RuntimeStop&) {}
    }
    // Sources 0..3 are render targets: the native framebuffer holds what was
    // drawn, so a copy of it becomes the texture at the destination address.
    // Source 4 is the depth surface (shadow maps), which the native backend
    // cannot copy out yet.
    // Source 4 (the depth surface: shadow maps, the scene's depth) is kept as
    // a sampled depth texture; SFR_DEPTH_RESOLVE=0 leaves it uncopied, as
    // before.
    static const bool depth_resolves=[]{ const char* t=std::getenv("SFR_DEPTH_RESOLVE"); return !t || *t!='0'; }();
    const bool depth=(flags&7)==4;
    const bool copied=destination_base!=0 && ((flags&7)<4 || (depth && depth_resolves));
    // SFR_RESOLVE_STATS=1: every resolve of one race frame (present 15000),
    // with its source rectangle and destination size: how much of the
    // framebuffer each resolve really needs.
    static const bool resolve_stats=[]{ const char* t=std::getenv("SFR_RESOLVE_STATS"); return t && *t=='1'; }();
    if(resolve_stats && (sfr::present_count==15000 || sfr::present_count==15001)) {
        int32_t rect[4]={-1,-1,-1,-1};
        if(ctx.r5.u32) try { for(int i=0;i<4;++i) rect[i]=int32_t(memory.load<uint32_t>(uint64_t(ctx.r5.u32)+i*4)); } catch(const sfr::RuntimeStop&) {}
        std::cerr << "RESOLVE_STAT frame=" << sfr::present_count.load() << " source=" << (flags&7) << " flags=0x" << std::hex << flags
                  << " destination=0x" << destination_base << std::dec << " size=" << width << 'x' << height << " format=" << format
                  << " rect=" << rect[0] << ',' << rect[1] << ',' << rect[2] << ',' << rect[3] << " copied=" << copied << '\n';
    }
    if(copied) {
        graphics().select_target(ctx.r3.u32);
        graphics().renderer().adopt_resolved_target(destination_base,depth);
    }
    // SFR_RESOLVE_DUMP=<file.bmp>: what the framebuffer held at the first few
    // colour resolves (shows whether the scene was drawn into it).
    if(copied) {
        static uint32_t dumps=0;
        // SFR_RESOLVE_DUMP_AFTER=N waits for the Nth present, so a race's
        // resolves are dumped rather than the title's first few.
        static const uint32_t after=[]{ const char* t=std::getenv("SFR_RESOLVE_DUMP_AFTER"); return t?uint32_t(std::strtoul(t,nullptr,10)):0u; }();
        // Read once: a frame has many resolves, and getenv was about 0.7% of
        // the main thread in a race (sampled on Windows, 0.10.78).
        static const std::string pattern=[]{ const char* t=std::getenv("SFR_RESOLVE_DUMP"); return std::string(t?t:""); }();
        if(!pattern.empty() && dumps<6 && sfr::present_count>=after) {
            char path[1024];
            std::snprintf(path,sizeof path,pattern.c_str(),int(dumps++));
            write_framebuffer(path);
            std::cerr << "NATIVE_RESOLVE_DUMP path=" << path << " base=0x" << std::hex << destination_base
                      << std::dec << '\n';
        }
    }
    // A resolve in the flat-frame record: vs 0x4E50, ps its flags, t0 its
    // destination's base, t1 x t2 its size, t3 whether it was copied.
    if(flat_trace_enabled())
        flat_current.push_back({uint32_t(ctx.lr),0x4E50,flags,destination_base,width,height,uint32_t(copied),
                                memory.load<uint32_t>(uint64_t(ctx.r3.u32)+0x3148),0,false,0});
    static std::set<uint64_t> reported;
    const uint64_t key=uint64_t(flags)<<32 | destination_base;
    if(reported.size()<64 && reported.insert(key).second)
        std::cerr << "NATIVE_RESOLVE flags=0x" << std::hex << flags << " source=" << std::dec << (flags&7)
                  << " destination=0x" << std::hex << destination << " base=0x" << destination_base << std::dec
                  << " size=" << width << 'x' << height << " format=" << format
                  << " lr=0x" << std::hex << ctx.lr << std::dec
                  << (copied ? " state=framebuffer-copied\n" : " state=not-copied\n");
    ctx.r3.u64=0;
}
