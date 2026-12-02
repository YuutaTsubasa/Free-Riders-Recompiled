// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// B3 menu projection: the title's 3D-to-layout functions on a wide frame. Ported semantics of upstream 49fb08d
// (YuutaTsubasa/Free-Riders-Recompiled, src/game_patches.cpp:88-177, GPL-3.0, knuckleslee), which is the same fix as the user's
// Xenia patch group "Menu 3D-to-layout x for centered 2D" (5345084D - Ultrawide.patch.toml) for any width.
//
// The title turns a 3D position into a point of its 1280x720 layout with 8226CB10 (the title services' camera) and
// 823F18D0 (a camera given by the caller): x = (ndc_x+1)*640. The ring menu places the selected item's quad and tests
// the hand cursor with them. Cameras keep the frame's aspect (W/720, W1), where the same ndc_x covers k = W/1280 times
// more of the frame than of the layout, so the item came out k times too narrow and too close to the middle. Both
// results are stretched about 640 by k, read from the camera's own matrix; a 16:9 camera reads k = 1 and is left alone.
//
// CORE_MENU_CAMERA: full (default) | off (W1/W3: no stretch, wrapped backdrop, menus shown as a centred 16:9 part).
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace core::live::menu_camera {

enum class Mode { full, off };
inline bool parse_mode(std::string_view text,Mode& mode) {
    if(text=="full"){mode=Mode::full;return true;}
    if(text=="off"){mode=Mode::off;return true;}
    return false;
}
inline const char* mode_name(Mode mode) { return mode==Mode::full?"full":"off"; }
// The process-wide mode (CORE_MENU_CAMERA, read once; an invalid value is an error).
inline Mode env_mode() {
    static const Mode mode=[] {
        Mode m=Mode::full;
        if(const char* v=std::getenv("CORE_MENU_CAMERA"); v && *v && !parse_mode(v,m))
            throw std::runtime_error("CORE_MENU_CAMERA must be full or off");
        return m;
    }();
    return mode;
}

inline constexpr uint32_t centre_address=0x82B34BD8;   // layout half width (640) used by the projections
inline constexpr uint32_t racing_address=0x83E52F8C;   // nonzero while a race object exists

// k = (|y column| / |x column|) / (16/9) of the camera's matrix rows 0..2 (element(row,column)); 0 unless wider than
// 16:9 (1.02 < k < 12; upstream's lower bound is 1.25, which leaves frames up to 20:9 squeezed), so 16:9 cameras stay.
inline double stretch_factor(const std::array<std::array<float,2>,3>& columns) {
    double x=0,y=0;
    for(const auto& row:columns){x+=double(row[0])*row[0];y+=double(row[1])*row[1];}
    x=std::sqrt(x);y=std::sqrt(y);
    if(!(x>1e-9) || !std::isfinite(y))return 0.0;
    const double k=(y/x)/(16.0/9.0);
    return k>1.02 && k<12.0?k:0.0;
}
inline float stretch(float x,double centre,double k) { return float(centre+(double(x)-centre)*k); }

// 823F18D0 call sites of the race's pause and results menus: the ring's point-in-item test (8246B338), the generic
// widget's textured quad (823F2318) and its corner test (823F63F8); return addresses after each bl (upstream list,
// re-checked against the disassembly).
inline constexpr std::array<uint32_t,12> pause_sites{0x8246B3A0,0x8246B3E4,0x8246B428,0x8246B46C,
                                                     0x823F2414,0x823F2510,0x823F2724,0x823F2768,
                                                     0x823F6554,0x823F65DC,0x823F6664,0x823F64CC};
constexpr bool pause_site(uint32_t lr) {
    for(const auto s:pause_sites)if(s==lr)return true;
    return false;
}
// Whether a projection made now should be stretched: a menu view outside a race, or a pause site in a race.
constexpr bool stretch_applies(bool racing,bool menu_view,bool at_pause_site) {
    return racing?at_pause_site:menu_view;
}
constexpr bool menu_view(uint32_t logical,uint32_t buffer,float view_x,float view_y,float view_w,float view_h) {
    return logical>1280 && buffer==logical && view_x==0 && view_y==0 && view_h==720.0f && (view_w==1280.0f || view_w==880.0f);
}
}
