// SPDX-License-Identifier: GPL-3.0-or-later
// B3 menu projection: the stretch factor read from a camera's matrix and where it applies.
#include "live/menu_camera.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live::menu_camera;

static bool close_to(double a,double b,double e=1e-5) { return std::fabs(a-b)<e; }

static void modes() {
    Mode m=Mode::off;
    CHECK(parse_mode("full",m) && m==Mode::full);
    CHECK(parse_mode("off",m) && m==Mode::off);
    CHECK(!parse_mode("",m) && !parse_mode("Full",m) && !parse_mode("view",m) && m==Mode::off);
    CHECK(std::string_view(mode_name(Mode::full))=="full" && std::string_view(mode_name(Mode::off))=="off");
}
static void views() {
    CHECK(menu_view(2560,2560,0,0,1280,720) && menu_view(1720,1720,0,0,880,720));
    CHECK(!menu_view(2560,1762,0,0,1280,720) && !menu_view(1280,1280,0,0,1280,720));
    CHECK(!menu_view(2560,2560,640,0,1280,720) && !menu_view(2560,2560,0,0,1280,360) && !menu_view(2560,2560,0,0,2560,720));
}
// A perspective-like matrix: x column scaled by cot/aspect, y column by cot, rotated about y (lengths unchanged).
static std::array<std::array<float,2>,3> camera(double aspect,double yaw) {
    const double c=1.0/std::tan(0.5),sx=c/aspect,sy=c;
    return {{{float(sx*std::cos(yaw)),0.0f},{0.0f,float(sy)},{float(sx*std::sin(yaw)),0.0f}}};
}
static void stretches() {
    CHECK(stretch_factor(camera(16.0/9,0.3))==0.0);                // 16:9: left alone
    CHECK(close_to(stretch_factor(camera(32.0/9,0.0)),2.0,1e-5));
    CHECK(close_to(stretch_factor(camera(32.0/9,1.1)),2.0,1e-5));  // rotation does not change it
    CHECK(close_to(stretch_factor(camera(43.0/18,0.0)),(43.0/18)/(16.0/9.0),1e-5));
    CHECK(close_to(stretch_factor(camera(2.1,0.0)),2.1/(16.0/9.0),1e-5)); // k = 1.18 (a frame narrower than 20:9)
    CHECK(stretch_factor(camera(16.0/9*1.01,0.0))==0.0);           // rounding of a 16:9 camera: left alone
    CHECK(stretch_factor({})==0.0);                                // degenerate
    CHECK(stretch_factor(camera(16.0/9*13,0.0))==0.0);             // absurd
    // Layout x about 640: the ring item at 709 with k=2 lands at 778, the centre stays.
    CHECK(close_to(stretch(709.0f,640,2.0),778.0));
    CHECK(close_to(stretch(640.0f,640,3.0),640.0));
    CHECK(close_to(stretch(600.0f,640,2.0),560.0));
}
static void sites() {
    for(const auto s:pause_sites)CHECK(pause_site(s));
    CHECK(!pause_site(0x8246B3A4) && !pause_site(0));
    CHECK(stretch_applies(false,true,false) && !stretch_applies(false,false,true));
    CHECK(stretch_applies(true,false,true) && !stretch_applies(true,true,false));
}
int main() {
    try { modes(); views(); stretches(); sites(); }
    catch(const std::exception& e) { std::cerr<<"FAILED "<<e.what()<<'\n'; return 1; }
    std::cout<<"live_menu_camera ok\n";
    return 0;
}
