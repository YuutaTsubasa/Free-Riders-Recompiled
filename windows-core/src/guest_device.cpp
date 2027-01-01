// SPDX-License-Identifier: GPL-3.0-or-later
// Device layout/defaults adapted from Free-Riders-Recompiled fcf9b77, guest_graphics.cpp (GPL-3.0).
#include "guest_device.h"
#include "runtime.h"
#include "live/aspect.h"
#include "live/ui_layout.h"
#include "live/menu_camera.h"
#include <fstream>
#include <sstream>
#include <array>
#include <bit>
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <set>

namespace core {
namespace {
constexpr std::array<uint32_t,31> initial_parameters{
    1280,720,0x18280186,1,0,0,1,0,0,1,0x1A220197,0,0,1,0,0,0x28280106,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0};
struct StateRecord { uint32_t metadata, function, value; };
template<size_t N> std::array<StateRecord,N> read_table(GuestMemory& memory, uint32_t address) {
    if (!memory.is_committed(address,N*12)) throw std::runtime_error("unmapped graphics defaults table");
    std::array<StateRecord,N> result{};
    for (size_t i=0;i<N;++i) {
        auto& r=result[i];
        r={uint32_t(load(address+i*12,4)),uint32_t(load(address+i*12+4,4)),uint32_t(load(address+i*12+8,4))};
        if ((r.function&3) || r.function<0x82210000 || r.function>=0x82ACC700)
            throw std::runtime_error("invalid graphics default function");
    }
    return result;
}
void check_pointer(GuestMemory& memory, uint32_t address, uint32_t length) {
    if (!address || (address&3) || !memory.is_committed(address,length))
        throw std::runtime_error("invalid graphics guest pointer");
}
}
uint32_t GuestDevice::create(uint32_t adapter, uint32_t mode, uint32_t reserved, uint32_t flags,
                             uint32_t parameters, uint32_t output) {
    if (created_) throw std::runtime_error("guest graphics device already exists");
    if (adapter || mode!=1 || reserved || flags) throw std::runtime_error("unsupported graphics creation mode/flags");
    check_pointer(memory_,parameters,31*4);
    check_pointer(memory_,output,4);
    std::array<uint32_t,31> words{};
    // W1: a wide logical width arrives already widened by the sub_8249B068 hook; anything else is the title's 1280.
    const uint32_t wide=backend_.logical_width();
    for (size_t i=0;i<words.size();++i) {
        words[i]=uint32_t(load(parameters+i*4,4));
        if (words[i]!=initial_parameters[i] && !(i==0 && wide>1280 && words[i]==wide))
            throw std::runtime_error("unsupported graphics presentation profile");
    }
    if (wide>1280 && words[0]!=wide) {
        std::fprintf(stderr,"GRAPHICS create-widened width=%u was=%u\n",wide,words[0]);
        words[0]=wide;
    }
    for (auto [start,length] : {std::pair{address,size},std::pair{color,64u},std::pair{depth,64u},
                               std::pair{presentation,64u},std::pair{scratch,scratch_size}})
        if (memory_.committed_bytes(start,length)) throw std::runtime_error("graphics shadow address is occupied");
    const auto render=read_table<101>(memory_,0x82AD0A60);
    const auto sampler=read_table<20>(memory_,0x82AD0F20);
    constexpr std::array<std::array<uint32_t,3>,11> blend_profile{{
        {0x3C,0x824E6A40,0},{0x40,0x824E6DD0,0},{0x48,0x824E6B60,1},{0x4C,0x824E6BF0,0},
        {0x50,0x824E6AD0,0},{0x54,0x824E6CF0,1},{0x58,0x824E6D60,0},{0x5C,0x824E6C80,0},
        {0x17C,0x824E8228,0},{0x180,0x824E80D0,2},{0x184,0x824E8100,2}}};
    for (auto row:blend_profile)
        if (render[row[0]/4].function!=row[1] || render[row[0]/4].value!=row[2])
            throw std::runtime_error("unknown graphics blend initialization profile");
    constexpr std::array<std::array<uint32_t,2>,20> sampler_profile{{
        {0x824E89C0,0},{0x824E8A10,0},{0x824E8A60,0},{0x824E8950,0},
        {0x824E83F0,0},{0x824E8248,0},{0x824E8590,2},{0x824E87B0,0},
        {0x824E8850,0},{0x824E8690,1},{0x824E84F0,0},{0x824E8348,0},
        {0x824E85E8,0},{0x824E88D0,13},{0x824E8AB0,0},{0x824E8708,0},
        {0x824E8B08,0},{0x824E8B60,0},{0x824E8BB8,0},{0x824E8C10,1}}};
    for (size_t i=0;i<sampler.size();++i)
        if (sampler[i].function!=sampler_profile[i][0] || sampler[i].value!=sampler_profile[i][1])
            throw std::runtime_error("unknown graphics sampler initialization profile");
    backend_.create(words[0],words[1]);
    memory_.commit(address,size);
    for (uint32_t handle:{color,depth,presentation}) {
        memory_.commit(handle,64);
        store(handle+4,1,4);
        // Only the dimensions consumed by the original viewport setter are supplied below.
    }
    for (uint32_t handle:{color,depth}) store(handle+36,((words[0]-1)<<18)|((words[1]-1)<<3),4);
    memory_.commit(scratch,scratch_size);
    for (uint32_t i=0;i<5;++i) store(address+i*8,UINT64_MAX,8);
    store(address+48,scratch-4,4);
    // Segment end: the chunked register writer 82507EB0 sizes each chunk from +52 minus the write pointer and
    // loops through 824F8720 until it fits, so a zero end never fits (race load hang). Its last word lands at +52.
    store(address+52,scratch+scratch_size-4,4);
    store(address+56,scratch+scratch_size-scratch_margin,4);
    store(address+0x3C,1,4);
    const auto value=[&](uint32_t state) { return render[state/4].value; };
    store(address+0x2EF8,value(0x48)|(value(0x4C)<<8)|(value(0x50)<<5)|(value(0x54)<<16)|(value(0x58)<<24)|(value(0x5C)<<21),4);
    store(address+0x2EFC,(value(0x3C)<<31)|(value(0x40)<<30)|(value(0x17C)<<23)|(value(0x180)<<20)|(value(0x184)<<17),4);
    for (uint32_t offset:{0x295Cu,0x2938u,0x2958u,0x2960u}) store(address+offset,0x10001,4);
    for (uint32_t slot=0;slot<26;++slot) {
        store(address+0x48C+slot*24,(sampler[4].value<<19)|(sampler[5].value<<21)|(sampler[6].value<<23),4);
        store(address+0x490+slot*24,0,4);
        store(address+0x2F44+slot,sampler[9].value,1);
        store(address+0x2F92+slot,sampler[10].value|(sampler[11].value<<1)|(sampler[12].value<<2),1);
        store(address+0x2F5E+slot,sampler[8].value,1);
        store(address+0x2F78+slot,sampler[13].value,1);
    }
    for (size_t i=0;i<render.size();++i) {
        store(address+0x40+i*4,render[i].function,4);
        store(address+0x224+i*4,render[i].metadata,4);
    }
    for (size_t i=0;i<sampler.size();++i) {
        store(address+0x1D4+i*4,sampler[i].function,4);
        store(address+0x3B8+i*4,sampler[i].metadata,4);
    }
    store(address+0x3148,color,4); store(address+0x3158,depth,4);
    const std::array<float,6> viewport{0,0,float(words[0]),float(words[1]),0,1};
    for (size_t i=0;i<viewport.size();++i) store(address+0x3218+i*4,std::bit_cast<uint32_t>(viewport[i]),4);
    store(address+0x323C,65535,4); store(address+0x3240,65535,4);
    for (size_t i=0;i<words.size();++i) store(address+0x35BC+i*4,words[i],4);
    store(address+0x550C,60,4);
    store(address+0x3ABC,depth,4); store(address+0x3AC0,presentation,4); store(address+0x3AC4,color,4);
    store(address+0x5E88,0x0C000000,4);
    store(output,address,4);
    created_=true;
    return 0;
}
void GuestDevice::reset(uint32_t device, uint32_t parameters) {
    if (!created_ || device!=address) throw std::runtime_error("reset of unknown graphics device");
    if(live_)live_->producer("live reset on foreign thread");
    check_pointer(memory_,parameters,31*4);
    std::array<uint32_t,31> words{};
    const uint32_t wide=backend_.logical_width();
    for (size_t i=0;i<words.size();++i) {
        words[i]=uint32_t(load(parameters+i*4,4));
        // W1: the title's 1280 layout becomes the logical width and its 880 race layout widens by the same ratio
        // (stretched to the logical shape at presentation). The guest's parameter block itself is left alone.
        if (i==0 && wide>1280 && uint32_t(load(parameters+4,4))==720) {
            const uint32_t widened=words[0]==1280 ? wide : words[0]==live::race_layout ? live::race_width(wide) : words[0];
            if (widened!=words[0]) {
                std::fprintf(stderr,"GRAPHICS reset-widened width=%u was=%u\n",widened,words[0]);
                words[0]=widened;
            }
        }
        const uint32_t current=uint32_t(load(address+0x35BC+i*4,4));
        if (words[i]==current) continue;
        if (i!=0 && i!=1 && i!=4 && i!=13) {
            std::fprintf(stderr,"GRAPHICS reset-rejected word=%zu wanted=0x%X current=0x%X\n",i,words[i],current);
            throw std::runtime_error("reset changes unsupported presentation parameter");
        }
        if ((i==0 || i==1) && (!words[i] || words[i]>8192))
            throw std::runtime_error("reset to unsupported graphics dimensions");
    }
    backend_.resize(words[0],words[1]);
    for (uint32_t handle:{color,depth}) store(handle+36,((words[0]-1)<<18)|((words[1]-1)<<3),4);
    for (size_t i=0;i<words.size();++i) store(address+0x35BC+i*4,words[i],4);
}
void GuestDevice::clear(uint32_t device, uint32_t rectangle_count, uint32_t rectangles, uint32_t flags, uint32_t packed_color, uint64_t depth_bits, uint32_t stencil) {
    if (!created_ || device!=address) throw std::runtime_error("clear of unknown graphics device");
    if(live_)live_->producer("live clear on foreign thread");
    if (rectangles && !rectangle_count) return;
    if (flags&~0x3Fu) throw std::runtime_error("unsupported graphics clear flags");
    if (load(address+0x2ABC,1)&0x30) throw std::runtime_error("unsupported graphics clear rectangle mode");
    bool color_bound=false;
    for (uint32_t i=0;i<4;++i) {
        if (!(flags&(1u<<i))) continue;
        const uint32_t binding=uint32_t(load(address+0x3148+i*4,4));
        if (!binding) continue;
        // Render-to-texture targets (race shadows, reflections) are guest surfaces; the null backend draws no
        // pixels, so a committed surface header is all a clear of one needs.
        if (i || binding!=color) check_pointer(memory_,binding,4);
        color_bound=true;
    }
    if ((flags&15) && !color_bound) return;
    const uint32_t depth_bound=uint32_t(load(address+0x3158,4));
    if ((flags&0x30) && depth_bound && depth_bound!=depth) check_pointer(memory_,depth_bound,4);
    if (!color_bound && (!(flags&0x30) || !depth_bound)) return;
    if (rectangles) {
        if (rectangle_count>4096) throw std::runtime_error("graphics clear rectangle count exceeds bound");
        check_pointer(memory_,rectangles,rectangle_count*16);
    }
#if CORE_CAPTURE_MODE
    if(!live_)capture_->clear(device,rectangle_count,rectangles,flags,packed_color,depth_bits,stencil);
#endif
    probe_view("clear");
    if (live_ && !rectangles && backend_.logical_width()>1280) {
        // W3: a clear of the native targets in a 1280 view of a wide buffer (menus, title, movies) covers the whole
        // buffer, so the backdrop's wrapped sides start from the same colour and depth as the centre.
        const auto f=[&](uint32_t offset) { return std::bit_cast<float>(uint32_t(load(address+offset,4))); };
        const bool native=uint32_t(load(address+0x3148,4))==color && (!(flags&0x30) || uint32_t(load(address+0x3158,4))==depth);
        const bool menu_modes=live::menu_camera::env_mode()!=live::menu_camera::Mode::off;
        const uint32_t cleared_buffer=uint32_t(load(address+0x35BC,4));
        // B3: the same for a title 880/1280 view of the widened race buffer (calibration, story, loading): its draws
        // are mapped to the whole buffer, so a clear of only the view leaves the rest stale (half-white fades).
        const bool race_view=menu_modes && cleared_buffer==live::race_width(backend_.logical_width()) &&
            (f(0x3220)==880.0f || f(0x3220)==1280.0f);
        if (native && (cleared_buffer==backend_.logical_width() || race_view) && f(0x3218)==0 && f(0x321C)==0 &&
            (f(0x3220)==1280.0f || (menu_modes && f(0x3220)==880.0f)) && f(0x3224)==720.0f)
            live_->layout(live::ui::pack(live::ui::wide_clear,0,backend_.logical_width()));
    }
    if (live_) {
        live_->clear(device,rectangle_count,rectangles,flags,packed_color,depth_bits,stencil);
    } else if (backend_.renders()) {
        // Test backends without a live recorder use the original native-clear interface.
        live::Clear command;
        command.color=packed_color; command.depth=float(std::bit_cast<double>(depth_bits)); command.stencil=stencil;
        for (uint32_t i=0;i<4;++i) {
            if (!(flags&(1u<<i))) continue;
            const auto target=uint32_t(load(address+0x3148+i*4,4));
            if (target==color) { command.flags|=1; command.native_targets|=1u<<i; }
            else if (target) command.foreign_targets|=1u<<i;
        }
        if (depth_bound==depth) { command.flags|=flags&0x30; command.native_targets|=flags&0x30; }
        else if (depth_bound) command.foreign_targets|=flags&0x30;
        const auto coordinate=[&](uint32_t offset) -> int64_t {
            const double value=std::bit_cast<float>(uint32_t(load(address+offset,4)));
            if (!std::isfinite(value) || value<INT32_MIN || value>INT32_MAX)
                throw std::runtime_error("invalid live clear viewport");
            return int64_t(value);
        };
        const auto x=coordinate(0x3218), y=coordinate(0x321C);
        command.clip={int32_t(x),int32_t(y),int32_t(std::clamp<int64_t>(x+coordinate(0x3220),INT32_MIN,INT32_MAX)),
                      int32_t(std::clamp<int64_t>(y+coordinate(0x3224),INT32_MIN,INT32_MAX))};
        if (load(address+0x2F00,4)) {
            const auto scissor=[&](uint32_t offset) { return std::bit_cast<int32_t>(uint32_t(load(address+offset,4))); };
            command.clip.left=std::max(command.clip.left,scissor(0x3234));
            command.clip.top=std::max(command.clip.top,scissor(0x3238));
            command.clip.right=std::min(command.clip.right,scissor(0x323C));
            command.clip.bottom=std::min(command.clip.bottom,scissor(0x3240));
        }
        std::vector<live::Rect> rects;
        if (rectangles) for (uint32_t i=0;i<rectangle_count;++i) {
            const uint32_t rect=rectangles+i*16;
            rects.push_back({std::bit_cast<int32_t>(uint32_t(load(rect,4))),std::bit_cast<int32_t>(uint32_t(load(rect+4,4))),
                             std::bit_cast<int32_t>(uint32_t(load(rect+8,4))),std::bit_cast<int32_t>(uint32_t(load(rect+12,4)))});
        }
        command.rectangles=rects; backend_.clear(command);
    }
}
void GuestDevice::present(uint32_t device) {
    if (!created_ || device!=address || load(address+0x3AC4,4)!=color ||
        load(address+0x3148,4)!=color || load(address+0x3AC0,4)!=presentation)
        throw std::runtime_error("present requires the native back/front buffer pair");
    if(live_)live_->end_frame();
#if CORE_CAPTURE_MODE
    if(!live_)capture_->end_frame(device);
#endif
    if (backend_.renders()) {
        const auto width=uint32_t(load(address+0x35BC,4)), height=uint32_t(load(address+0x35C0,4));
        const auto viewport=[&](uint32_t offset) { return std::bit_cast<float>(uint32_t(load(address+offset,4))); };
        const bool part=viewport(0x3218)==0 && viewport(0x321C)==0 &&
            viewport(0x3220)==float(width) && viewport(0x3224)==float(height);
        // W1: in a wide buffer the title still lays out menus, loading and story screens as a 1280 (or calibration
        // 880) view at x=0 (WIDE1 probe). That part is shown as the centred 16:9 screen the console would show,
        // flagged in bit 31 of the shown width; a whole-buffer view (the race) fills the wide frame.
        const uint32_t wide=backend_.logical_width();
        const bool view16x9=!part && wide>1280 && width>880 && viewport(0x3218)==0 && viewport(0x321C)==0 &&
            viewport(0x3224)==float(height) && (viewport(0x3220)==1280.0f || viewport(0x3220)==880.0f);
        // W3: a 1280 view whose backdrop was wrapped around it this frame shows the backdrop at the sides (bit 30).
        // B3: a menu frame whose every native draw was placed by the menu layout already holds the centred 16:9
        // screen (and the 3D/backdrop across the whole frame): it is shown whole.
        const bool placed=view16x9 && menu_placed_ && !menu_unplaced_;
        // B3: a title 880/1280 view of the widened race buffer: every draw was mapped to the whole buffer (W3 race_view
        // and sub_area), so it is shown like the race, whole. Centring its left part cut the screen to a middle strip.
        const bool race_buffer_view=view16x9 && live::menu_camera::env_mode()!=live::menu_camera::Mode::off &&
            width==live::race_width(wide);
        if (race_buffer_view) backend_.shown_area(width,height);
        // Nothing across the whole frame (a movie, a loading picture): black bars, not what the clear left at the sides.
        else if (placed) { if (menu_full_ && !menu_solo_) backend_.shown_area(0,0); else backend_.shown_area(1280u|live::centered_view|live::middle_part,height); }
        else if (view16x9) backend_.shown_area(uint32_t(viewport(0x3220))|live::centered_view|
            (backdrop_frame_ && viewport(0x3220)==1280.0f ? live::wrapped_backdrop : 0u),height);
        else backend_.shown_area(part?width:0,part?height:0);
        probe_view(part?"present-whole":"present-other");
    }
    backdrop_frame_=false; menu_placed_=menu_unplaced_=0; menu_full_=menu_solo_=false; camera_wide_valid_=false;
    backend_.present();
    if(live_)live_->after_present();
}
namespace {
// The rule table: the built-in one (ui_layout.h), or CORE_UI_RULES=<file> in the same format (tuning without a build).
const std::vector<live::ui::Rule>& ui_rules() {
    static const std::vector<live::ui::Rule> rules=[] {
        std::string text{live::ui::default_rules};
        if (const char* path=std::getenv("CORE_UI_RULES"); path && *path) {
            std::ifstream file(path,std::ios::binary);
            if (!file) throw std::runtime_error("CORE_UI_RULES file cannot be read");
            std::ostringstream buffer; buffer<<file.rdbuf(); text=buffer.str();
        }
        std::vector<live::ui::Rule> parsed; size_t line=0;
        if (!live::ui::parse_rules(text,parsed,&line)) {
            std::fprintf(stderr,"UI rules invalid line=%zu\n",line);
            throw std::runtime_error("invalid UI rule table");
        }
        std::fprintf(stderr,"UI rules count=%zu source=%s\n",parsed.size(),std::getenv("CORE_UI_RULES")?"file":"built-in");
        return parsed;
    }();
    return rules;
}
}
// B3: whether the title services' current camera (the one the ring and the projections use) is wider than 16:9. Some
// pages' cameras are 16:9 (the World Grand Prix team page, story scenes) whatever 0x82B34BE0 says: their 3D goes in the
// centred screen. Read once per frame (a handful of loads); an unreadable camera counts as wide.
bool GuestDevice::camera_wide() {
    if (camera_wide_valid_) return camera_wide_;
    camera_wide_valid_=true; camera_wide_=true;
    const auto word=[&](uint32_t a) { return a && !(a&3) && memory_.is_committed(a,4) ? uint32_t(load(a,4)) : 0u; };
    const uint32_t services=word(0x83E516A0), table=services?word(services+116):0;
    const uint32_t cameras=table?word(table+8):0, index=table?word(table+28):0;
    const uint32_t camera=cameras && index<4096?word(cameras+4*index):0;
    if (!camera || (camera&3) || !memory_.is_committed(camera+352,64)) return true;
    std::array<std::array<float,2>,3> columns{};
    for (uint32_t row=0;row<3;++row) for (uint32_t column=0;column<2;++column)
        columns[row][column]=std::bit_cast<float>(uint32_t(load(camera+352+16*row+4*column,4)));
    double x=0;
    for (const auto& row:columns) x+=double(row[0])*row[0];
    if (!(x>1e-12) || !std::isfinite(x)) return true;
    camera_wide_=live::menu_camera::stretch_factor(columns)!=0.0;
    return camera_wide_;
}
void GuestDevice::classify_draw(uint32_t stack,uint32_t up_count,uint32_t up_data,uint32_t up_stride) {
    const uint32_t wide=backend_.logical_width();
    if (wide<=1280 || !live_ || live_->skipping()) return;
    if (uint32_t(load(address+0x3148,4))!=color) return;
    const auto f=[&](uint32_t offset) { return std::bit_cast<float>(uint32_t(load(address+offset,4))); };
    const float x=f(0x3218),y=f(0x321C),w=f(0x3220),h=f(0x3224);
    const uint32_t buffer=uint32_t(load(address+0x35BC,4));
    const auto mode=live::menu_camera::env_mode();
    const bool menu_modes=mode!=live::menu_camera::Mode::off;
    // B3: a native draw in any other view of the W-wide buffer keeps its frame from being presented whole.
    const bool menu_shape=menu_modes && buffer==wide && x==0 && y==0 && h==720.0f && (w==1280.0f || w==880.0f);
    if (menu_modes && buffer==wide && !menu_shape && !(x==0 && y==0 && w==float(wide))) ++menu_unplaced_;
    if (x!=0 || y!=0 || h!=720.0f) return;
    // The widened race buffer drawn whole, or through one of the title's own 880/1280 race views (both stand for
    // the whole console screen); a 1280 view at x=0 of a W-wide buffer is a 16:9 menu/title/movie screen.
    const bool race=buffer==live::race_width(wide) && (w==float(buffer) || w==880.0f || w==1280.0f);
    const bool menu=menu_modes ? menu_shape : buffer==wide && w==1280.0f;
    if (!race && !menu) return;
    // Return-address chain, innermost first: the draw's own return address, then each frame's saved LR (stored at
    // the caller's stack pointer - 8, reached through the back chain).
    std::array<uint32_t,10> chain{}; size_t count=0;
    chain[count++]=site_lr_;
    uint32_t sp=stack;
    while (count<chain.size()) {
        if (!sp || (sp&3) || !memory_.is_committed(sp,4)) break;
        const uint32_t back=uint32_t(load(sp,4));
        if (back<=sp || back-sp>0x10000 || (back&3) || !memory_.is_committed(back-8,4)) break;
        const uint32_t lr=uint32_t(load(back-8,4));
        if (lr<0x82000000u || lr>=0x82B00000u) break;
        chain[count++]=lr; sp=back;
    }
    live::ui::Classified c;
    if (menu && menu_modes) {
        // Pixel space: PA_CL_VTE_CNTL shadow (+10572) without the viewport scale/offset bits.
        const bool pixel_space=(uint32_t(load(address+10572,4))&0x3F)==0;
        c=live::ui::classify_menu(ui_rules(),std::span(chain.data(),count),w==880.0f,pixel_space,wide,buffer,camera_wide());
        if (c.word) ++menu_placed_; else ++menu_unplaced_;
        if (live::ui::anchor_of(c.word)==live::ui::anchor_full && !(c.flags&live::ui::stretch)) menu_full_=true;
        if (c.flags&live::ui::solo) menu_solo_=true;
    } else {
        c=live::ui::classify(ui_rules(),std::span(chain.data(),count),race,race && w!=float(buffer),menu,backend_.ui_center(),wide,buffer);
        if (race && menu_modes) {
            // B3 `follow` (COM tags) and `half` (mission counters): a bounded read of the quad's own x (rule-listed sites
            // only, at most 6 vertices).
            if ((c.flags&(live::ui::follow|live::ui::half)) && w==float(buffer) && up_stride>=8 && up_stride<=256 && (up_count==4 || up_count==6) &&
                memory_.is_committed(up_data,up_count*up_stride)) {
                double centre=0;
                if (live::ui::sprite_centre(up_count,[&](uint32_t i) { return std::bit_cast<float>(uint32_t(load(up_data+i*up_stride,4))); },centre))
                    c.word=(c.flags&live::ui::follow) ? live::ui::follow_word(centre,wide) :
                        backend_.ui_center() ? c.word : live::ui::half_word(centre,wide,buffer);
            }
            // B3: a title 1280 view of the race buffer stands for the whole buffer (TA/GP calibration), like the 880 one.
            if ((c.word&live::ui::race_view) && w==1280.0f) c.word|=live::ui::view_1280;
            // Story scenes: outside a race, a 16:9 camera's 3D belongs in the centred area.
            if (!(c.word&live::ui::sub_area) && (!c.ui || (c.flags&live::ui::projected)) && !camera_wide() && !load(live::menu_camera::racing_address,4))
                c.word=live::ui::center_in_race_buffer(c.word,w!=float(buffer),wide,buffer);
        }
    }
    if (c.word) { live_->layout(c.word); if (c.word&live::ui::wrap) backdrop_frame_=true; }
    static const bool probe=[]{ const char* v=std::getenv("CORE_WIDE_PROBE"); return v && *v=='2'; }();
    if (probe) {
        // Distinct whole chains: a generic element's site is drawn by several owners (story text, race labels).
        uint32_t chain_key=2166136261u;
        for (size_t i=0;i<count;++i) chain_key=(chain_key^chain[i])*16777619u;
        static std::set<std::array<uint32_t,5>> seen;
        if (seen.size()<4000 && seen.insert({c.site,uint32_t(race)|(uint32_t(menu)<<1)|(uint32_t(c.ui)<<2),site_lr_,uint32_t(w),chain_key}).second) {
            char text[160]; int at=0;
            for (size_t i=0;i<count && at<int(sizeof(text))-12;++i) at+=std::snprintf(text+at,sizeof(text)-at,"%s%08X",i?",":"",chain[i]);
            std::fprintf(stderr,"WIDE_PROBE ui view=%s w=%g site=0x%08X ui=%d flags=0x%X word=0x%016llX chain=%s frames=%llu\n",
                race?"race":"menu",w,c.site,int(c.ui),c.flags,(unsigned long long)c.word,text,
                (unsigned long long)backend_.frames.load(std::memory_order_relaxed));
        }
    }
}
// CORE_WIDE_PROBE=1: each distinct (caller, viewport, target) once, and every change of the presented area.
void GuestDevice::probe_view(const char* operation) {
    static const bool enabled=[]{ const char* v=std::getenv("CORE_WIDE_PROBE"); return v && *v=='1'; }();
    if (!enabled) return;
    static std::set<std::array<uint32_t,7>> seen;
    const auto f=[&](uint32_t offset) { return std::bit_cast<float>(uint32_t(load(address+offset,4))); };
    const uint32_t target=uint32_t(load(address+0x3148,4)), depth_target=uint32_t(load(address+0x3158,4));
    uint32_t tw=0,th=0;
    if (target && memory_.is_committed(target+36,4)) {
        const uint32_t extent=uint32_t(load(target+36,4)); tw=((extent>>18)&16383)+1; th=((extent>>3)&32767)+1;
    }
    const std::array<uint32_t,7> key{site_lr_,uint32_t(f(0x3218)),uint32_t(f(0x321C)),uint32_t(f(0x3220)),uint32_t(f(0x3224)),target,uint32_t(*operation)};
    if (seen.size()>=4000 || !seen.insert(key).second) return;
    std::fprintf(stderr,"WIDE_PROBE view op=%s lr=0x%08X x=%g y=%g w=%g h=%g target=0x%08X target_size=%ux%u depth=0x%08X backbuffer=%ux%u frames=%llu\n",
        operation,site_lr_,f(0x3218),f(0x321C),f(0x3220),f(0x3224),target,tw,th,depth_target,
        uint32_t(load(address+0x35BC,4)),uint32_t(load(address+0x35C0,4)),
        (unsigned long long)backend_.frames.load(std::memory_order_relaxed));
}
void GuestDevice::shader_created(uint32_t object) {
    if (!created_) throw std::runtime_error("shader creation before the graphics device");
    if (object) backend_.shaders.fetch_add(1,std::memory_order_relaxed);
}
void GuestDevice::texture_created(uint32_t object) {
    if (!created_) throw std::runtime_error("texture creation before the graphics device");
    if (object) backend_.textures.fetch_add(1,std::memory_order_relaxed);
}
void GuestDevice::draw_up(uint32_t device, uint32_t primitive, uint32_t count, uint32_t data, uint32_t stride) {
    const uint64_t bytes=uint64_t(count)*stride;
    if (!created_ || device!=address || bytes>0x100000 || !memory_.is_committed(data,bytes))
        throw std::runtime_error("invalid immediate vertex draw range/device");
#if CORE_CAPTURE_MODE
    if(!live_)capture_->draw(device,primitive,0,count,0,false,data,stride,true);
#endif
    probe_view("draw-up");
    if(live_)live_->draw(device,primitive,0,count,0,false,data,stride,true);
    backend_.draws.fetch_add(1,std::memory_order_relaxed);
}
uint32_t GuestDevice::discard_commands(uint32_t device) {
    if (!created_ || device!=address) throw std::runtime_error("command space requested for an unknown device");
    const auto write=uint32_t(load(address+48,4));
    if (write<scratch-4 || write>=scratch+scratch_size || write%4)
        throw std::runtime_error("command write pointer left the scratch buffer");
    store(address+48,scratch-4,4);
    return scratch-4;
}
void GuestDevice::draw_vertices(uint32_t device, uint32_t primitive, uint32_t start, uint32_t count) {
    if (!created_ || device!=address) throw std::runtime_error("vertex draw on an unknown device");
    const auto fetch0=uint32_t(load(address+0x778,4)), fetch1=uint32_t(load(address+0x77C,4));
    const uint32_t stride=uint32_t(load(address+12704,1))*4;
    if ((fetch0&3)!=3 || (fetch1&3)!=2) throw std::runtime_error("invalid stream 0 fetch type/endianness");
    if (stride) {
        const uint64_t bytes=uint64_t(count)*stride;
        const uint64_t source=0xDFFFF000ull+(fetch0&0x1FFFFFFCu)+uint64_t(start)*stride;
        if (uint64_t(start)+count>(fetch1&0x03FFFFFCu)/stride || bytes>0x100000 ||
            source>UINT32_MAX || (bytes && !memory_.owns_physical(uint32_t(source),uint32_t(bytes))))
            throw std::runtime_error("vertex draw exceeds its owned stream 0 buffer");
    }
#if CORE_CAPTURE_MODE
    if(!live_)capture_->draw(device,primitive,start,count,0,false);
#endif
    probe_view("draw");
    if(live_)live_->draw(device,primitive,start,count,0,false);
    backend_.draws.fetch_add(1,std::memory_order_relaxed);
}
// Fixed indexed-draw ABI from upstream guest_graphics_hooks.cpp:2052-2075 (GPL-3.0).
void GuestDevice::draw_indexed(uint32_t device, uint32_t primitive, int32_t base_vertex, uint32_t start, uint32_t count) {
    if (!created_ || device!=address) throw std::runtime_error("indexed draw on an unknown device");
    const auto buffer=uint32_t(load(address+12612,4));
    check_pointer(memory_,buffer,28);
    const uint32_t width=(load(buffer,4)&0x80000000u) ? 4 : 2;
    const auto data=uint32_t(load(buffer+24,4));
    const uint64_t physical=(data&0x1FFFFFFFu)+(data>=0xE0000000u ? 0x1000ull : 0);
    const uint64_t source=0xDFFFF000ull+physical+uint64_t(start)*width;
    const uint64_t bytes=uint64_t(count)*width;
    if (!count || count>0x40000 || source>UINT32_MAX ||
        !memory_.owns_physical(uint32_t(source),uint32_t(bytes)))
        throw std::runtime_error("indexed draw exceeds its owned index buffer");
    const auto fetch0=uint32_t(load(address+0x778,4)), fetch1=uint32_t(load(address+0x77C,4));
    const uint32_t stride=uint32_t(load(address+12704,1))*4;
    if ((fetch0&3)!=3 || (fetch1&3)!=2) throw std::runtime_error("invalid indexed stream 0 fetch type/endianness");
    const uint32_t size=fetch1&0x03FFFFFCu;
    const uint64_t vertices=0xDFFFF000ull+(fetch0&0x1FFFFFFCu);
    if (stride && size && (vertices>UINT32_MAX || !memory_.owns_physical(uint32_t(vertices),size)))
        throw std::runtime_error("indexed draw stream 0 is not owned physical memory");
    // Null rendering reads neither indices nor vertices; no gather, restart conversion or layout scan.
#if CORE_CAPTURE_MODE
    if(!live_)capture_->draw(device,primitive,start,count,base_vertex,true);
#endif
    probe_view("draw-indexed");
    if(live_)live_->draw(device,primitive,start,count,base_vertex,true);
    backend_.draws.fetch_add(1,std::memory_order_relaxed);
}
void GuestDevice::insert_callback(uint32_t device, uint32_t type, uint32_t routine, uint32_t argument) {
    if (!created_ || device!=address || !routine || routine%4)
        throw std::runtime_error("invalid graphics completion callback/device");
#if CORE_CAPTURE_MODE
    if(!live_)capture_->callback(type,routine,argument);
#endif
    std::lock_guard lock(callback_mutex_);
    callbacks_.emplace_back(routine,argument);
}
std::vector<std::pair<uint32_t,uint32_t>> GuestDevice::take_callbacks() {
    std::lock_guard lock(callback_mutex_);
    return std::exchange(callbacks_,{});
}
}
