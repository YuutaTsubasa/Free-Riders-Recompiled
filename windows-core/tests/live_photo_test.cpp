// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only photo controls, guest-read entry gates, prompt/routing and the real scripted input filter chain.
#include "live/photo_mode.h"
#include "live/photo_target.h"
#include "live/photo_camera_file.h"
#include "achievement_ui.h"
#include "live/device.h"
#include <fstream>
#include <iostream>
#include <sstream>

#define CHECK(x) do { if(!(x))throw std::runtime_error(std::string("line ")+std::to_string(__LINE__)+": " #x); } while(0)
using namespace core;
namespace photo=core::live::photo;
static bool approx(double a,double b) {return std::abs(a-b)<1e-6;}
static PadState pad(uint16_t buttons=0) {PadState p;p.connected=true;p.buttons=buttons;return p;}
static void gates() {
    std::map<uint64_t,uint32_t> words{{0x83E52F8C,0x1000},{0x1050,0x2000},{0x2008,11},{0x2828,0x3000},
        {0x307B,1},{0x83E52F5C,0x4000},{0x4098,1}};
    const auto read=[&](uint64_t a,unsigned)->std::optional<uint32_t> {
        const auto it=words.find(a);return it==words.end()?std::nullopt:std::optional(it->second);
    };
    CHECK(!photo::entry(read).refusal());
    words[0x4098]=2;CHECK(std::string(photo::entry(read).refusal())=="requires_single_view_race");
    words[0x4098]=1;words[0x307B]=0;
    CHECK(std::string(photo::entry(read).refusal())=="pause_owner_not_held");
    words[0x307B]=1;words[0x2008]=1;CHECK(!photo::entry(read).paused);
    words[0x2008]=10;CHECK(!photo::entry(read).refusal());
    words.erase(0x4098);CHECK(photo::entry(read).refusal());
    for(const auto gate:{photo::Entry{true,false},photo::Entry{false,true}}) {
        photo::Mode m;std::array<PadState,4> pads{pad(0x20)};
        m.request();m.filter(pads,gate,1);CHECK(!m.active.load());
    }
}
static void movement() {
    photo::Camera c;auto p=pad();p.ly=32767;c.move(p,1);CHECK(approx(c.v[2],-10));
    p.ly=-32768;c.move(p,1);CHECK(approx(c.v[2],0));
    p.ly=0;p.lx=32767;c.move(p,1);CHECK(approx(c.v[0],10));
    p.lx=-32767;c.move(p,1);CHECK(approx(c.v[0],0));
    p={};p.rt=255;c.move(p,1);CHECK(approx(c.v[1],10));
    p.rt=0;p.lt=255;c.move(p,1);CHECK(approx(c.v[1],0));
    p={};p.rx=-32767;c.move(p,1.5);CHECK(approx(c.v[3],90));
    p.rx=0;p.ly=32767;c.move(p,1);CHECK(approx(c.v[0],-10) && approx(c.v[2],0)); // Left-facing forward.
    c={};p={};p.ry=32767;c.move(p,0.5);CHECK(approx(c.v[4],30));
    p.ry=0;p.ly=32767;c.move(p,1);CHECK(approx(c.v[1],5) && approx(c.v[2],-10*std::cos(3.14159265358979/6)));
    p={};p.ry=32767;c.move(p,10);CHECK(c.v[4]==89);
    p.ry=-32767;c.move(p,10);CHECK(c.v[4]==-89);
    c={};p={};p.rx=32767;p.ry=-32767;c.move(p,0.5);CHECK(approx(c.v[3],-30) && approx(c.v[4],-30));
    c={};p={};p.buttons=0x200;c.move(p,1.5);CHECK(approx(c.v[5],90));
    const auto rolled=photo::offset(c.v);CHECK(approx(rolled.back[1][0],-1)); // Right edge goes down on screen.
    p={};p.lx=32767;c.move(p,1);CHECK(approx(c.v[0],0) && approx(c.v[1],10)); // Rolled camera's own right axis.
    p={};p.rt=255;c.move(p,1);CHECK(approx(c.v[1],20)); // Lift keeps the original up axis.
    c={};p={};p.lx=8000;p.ly=-8000;p.rx=7999;p.ry=-7999;c.move(p,5);CHECK(c.v==photo::Camera{}.v);
    p.lx=32767;photo::Camera a,b;a.move(p,1);for(unsigned i=0;i<4;++i)b.move(p,0.25);CHECK(a.v==b.v);
    c={};c.speed=0;p={};p.ly=32767;p.rx=32767;c.move(p,1);CHECK(approx(c.v[3],-20) && approx(std::hypot(c.v[0],c.v[2]),2));
}
struct Harness {
    photo::Mode mode;
    double t=0;
    std::array<PadState,4> step(PadState p,double dt=1.0/60,PadState second={}) {
        t+=dt;std::array<PadState,4> pads{p,second,pad(0x1000),pad(0x2000)};
        mode.filter(pads,{true,true},t);return pads;
    }
};
static void controls() {
    Harness h;CHECK(h.step(pad(0x20))[0].buttons==0x20 && !h.mode.active.load());
    h.mode.request();const auto entered=h.step(pad(0x1000));CHECK(h.mode.active.load());
    for(const auto& p:entered)CHECK(!p.buttons && !p.lx && !p.rt);
    CHECK(h.mode.frame().camera.speed==1);
    auto p=pad();p.ly=32767;h.step(p,0.5);CHECK(approx(h.mode.frame().camera.v[2],-5));
    h.step(pad(0x8000));CHECK(approx(h.mode.frame().camera.v[2],-5)); // Y is unassigned.
    h.step(pad(0x40));CHECK(h.mode.active.load()); // L3 is unassigned.
    h.step(pad(0x20));CHECK(h.mode.frame().camera.v==photo::Camera{}.v);
    for(unsigned speed:{2u,0u,1u}) {
        h.step(pad());h.step(pad(0x80));CHECK(h.mode.frame().camera.speed==speed);
        h.step(pad(0x80));CHECK(h.mode.frame().camera.speed==speed);
    }
    h.step(pad(0x10));CHECK(h.mode.active && h.mode.frame().screenshot && !h.mode.frame().screenshot);
    h.step(pad(0x10));CHECK(!h.mode.frame().screenshot);
    h.step(pad(0x4000));CHECK(!h.mode.frame().bar && !h.mode.frame().screenshot);
    h.step(pad(),60);CHECK(!h.mode.frame().bar); // No timer brings the bar back.
    h.step(pad(0x1000));CHECK(h.mode.menu_open && !h.mode.frame().bar);
    for(uint16_t ignored:{0x10,0x4000,0x8000,0x20,0x40,0x80}) {
        h.step(pad(ignored));CHECK(h.mode.menu_open && h.mode.active && !h.mode.frame().screenshot && !h.mode.frame().bar);
    }
    h.step(pad(0x2000));CHECK(h.mode.active && !h.mode.menu_open && !h.mode.frame().bar);
    h.step(pad(0x4000));CHECK(h.mode.frame().bar);
    p=pad(0x2000|0x1000|0x20);p.lx=32767;p.ry=-32768;p.lt=255;p.rt=160;
    const auto out=h.step(p,0.1,p);
    CHECK(!h.mode.active);for(const auto& v:out)CHECK(!v.buttons && !v.lx && !v.ry && !v.lt && !v.rt);
    auto held=h.step(p,0.1,p);for(const auto& v:held)CHECK(!v.buttons && !v.lx && !v.ry && !v.lt && !v.rt);
    h.step(pad(),0.1,pad());h.mode.request();h.step(p,0.1,p);
    CHECK(h.mode.active && h.mode.frame().camera.v==photo::Camera{}.v && !h.mode.frame().camera.fov);
    photo::Quarantine q;p=pad(0x2000);p.lx=20000;p.ry=-20000;p.rt=50;q.hold(p);
    p.buttons|=0x1000;auto filtered=q.filter(p);CHECK(filtered.buttons==0x1000 && !filtered.lx && !filtered.ry && !filtered.rt);
    q.filter(pad());CHECK(q.filter(p)==p);
}
static void sweep() {
    Harness h;h.mode.request();h.step(pad(0x1000));
    for(unsigned i=0;i<4;++i) {
        auto moving=pad();moving.rx=30000;
        h.step(moving,0.1);h.step(moving,0.1);h.step(pad(),0.1);
        const auto stopped=h.mode.frame().camera.v;
        h.step(pad(),0.1);CHECK(h.mode.frame().camera.v==stopped);
    }
    CHECK(h.mode.frame().camera.v!=photo::Camera{}.v);
    h.step(pad(0x20));CHECK(h.mode.frame().camera.v==photo::Camera{}.v);
    h.step(pad());CHECK(h.mode.frame().camera.v==photo::Camera{}.v);
}
struct Painter final:ach_ui::Painter {
    std::string hint_text;uint32_t language=0;
    static std::shared_ptr<live::Image> image() {auto p=std::make_shared<live::Image>();p->width=200;p->height=34;return p;}
    std::shared_ptr<live::Image> toast(const ach_ui::ToastContent&,float) override {return image();}
    std::shared_ptr<live::Image> row(const ach_ui::RowContent&,float) override {return image();}
    std::shared_ptr<live::Image> panel(const ach_ui::PanelContent&,float) override {return image();}
    std::shared_ptr<live::Image> highlight(float) override {return image();}
    std::shared_ptr<live::Image> hint(const ach_ui::HintContent& c,float) override {hint_text=c.text;language=c.language;return image();}
};
static void routing() {
    _putenv_s("CORE_ACH_MENU","pause");CHECK(ach_ui::read_config(1).menu==ach_ui::MenuMode::pause);_putenv_s("CORE_ACH_MENU","");
    bool paused=true;Painter* painter=nullptr;
    auto catalog=std::make_shared<ach_ui::Catalog>();ach::Achievement a;a.id=1;a.label.by_language[1]="Test";catalog->table.items.push_back(a);
    ach_ui::Controller::Options o;o.asynchronous=false;o.config.sound=false;o.config.language=2;
    o.pause_active=[&]{return paused;};o.painter=[&]{auto p=std::make_unique<Painter>();painter=p.get();return p;};
    auto defaults=std::make_shared<ach_ui::Controller>(catalog,std::map<uint32_t,uint64_t>{},o);
    defaults->filter(pad(0x20));CHECK(!defaults->menu_open());
    std::vector<live::OverlaySprite> sprites;defaults->frame(1,sprites);
    CHECK(sprites.empty());
    photo::mode.active=true;sprites.clear();defaults->frame(1,sprites);CHECK(sprites.size()==10);
    defaults->unlocked(1,123);sprites.clear();defaults->frame(1,sprites);CHECK(defaults->showing()==1); // Notifications remain live.
    photo::mode.active=false;
    o.config.menu=ach_ui::MenuMode::hotkey;
    auto achievements=std::make_shared<ach_ui::Controller>(catalog,std::map<uint32_t,uint64_t>{},o);
    achievements->filter(pad(0x20));CHECK(!achievements->menu_open());
    paused=false;achievements->filter(pad());achievements->filter(pad(0x20));CHECK(achievements->menu_open());
    achievements->filter(pad());achievements->filter(pad(0x2000));CHECK(!achievements->menu_open());
    achievements->filter(pad());paused=true;
    auto mode=std::make_shared<photo::Mode>();auto now=std::make_shared<double>(0);
    add_pad_filter([mode,now](auto& pads){*now+=0.5;mode->filter(pads,{true,true},*now);});
    add_pad_filter([weak=std::weak_ptr(achievements)](auto& pads){if(auto c=weak.lock())c->filter(pads);});
    std::istringstream script("CORE_INPUT_SCRIPT 1 60000\n[race_begin]\n"
        "0 pad 0 1 0x20 0 0 0 0 0 0\n0 pad 1 1 0x1000 255 255 32767 0 0 32767\n"
        "1000 pad 0 1 0 0 0 0 32767 0 0\n3000 pad 0 1 0x2000 0 0 0 32767 0 0\n"
        "5000 pad 0 1 0 0 0 0 0 0 0\n5000 pad 1 1 0 0 0 0 0 0 0\n"
        "6000 pad 0 1 0x1000 0 0 32767 0 0 0\n6000 pad 1 1 0x1000 255 255 32767 0 0 32767\n");
    InputSampler sampler(parse_input_script(script));sampler.anchor(InputAnchor::race_begin,0);
    mode->request();sampler.sample(0);CHECK(mode->active.load() && !achievements->menu_open() && sampler.second_present());
    sampler.sample(1000);CHECK(approx(mode->frame().camera.v[2],-5));
    sampler.sample(2000);CHECK(approx(mode->frame().camera.v[2],-10)); // No event: raw held stick still drives the camera.
    for(unsigned player=0;player<2;++player)CHECK(sampler.poll(player).state==pad());
    sampler.sample(3000);CHECK(!mode->active.load() && !sampler.poll(0).state.buttons && !sampler.poll(1).state.rt);
    sampler.sample(4000);CHECK(sampler.poll(0).state==pad() && sampler.poll(1).state==pad());
    sampler.sample(5000);sampler.sample(6000);CHECK(sampler.poll(0).state.buttons==0x1000 && sampler.poll(0).state.lx==32767);
    CHECK(sampler.poll(1).state.rt==255 && sampler.poll(1).state.ry==32767);
}
static void options_mouse_device() {
    Harness h;h.mode.request();h.step(pad(0x1000));h.step(pad());
    CHECK(h.mode.device==photo::Device::pad && h.mode.frame().bar);
    h.mode.keyboard_activity();CHECK(h.mode.device==photo::Device::keyboard);
    auto noise=pad();noise.lx=7900;noise.ry=-7900;noise.lt=10;h.mode.pad_activity(noise);CHECK(h.mode.device==photo::Device::keyboard);
    noise.lx=16000;h.mode.pad_activity(noise);CHECK(h.mode.device==photo::Device::pad);
    h.mode.keyboard_activity();h.mode.pad_activity(noise);CHECK(h.mode.device==photo::Device::keyboard);
    const auto keys=photo::hints(photo::Device::keyboard,2,false),buttons=photo::hints(photo::Device::pad,0,false);
    CHECK(keys.size()==10 && buttons.size()==10 && keys[0].key=="Arrows / WASD");
    CHECK(keys[1].key=="Mouse / IJKL" && keys[2].key=="R/F" && keys[3].key=="Q/E");
    CHECK(keys[4].key=="Left Shift" && keys[4].text=="Speed Fast");
    CHECK(keys[5].key=="Z" && keys[6].key=="Enter" && keys[7].key=="C" && keys[8].key=="Tab" && keys[9].key=="X");
    CHECK(buttons[4].key=="R3" && buttons[4].text=="Speed Slow" && photo::hints(photo::Device::pad,0,true).back().key=="B");
    auto bindings=default_bindings(0);read_keys("a=Space,b=Escape,start=P,x=H,back=Backspace,right_thumb=F2,dpad_up=U,dpad_down=N,left_trigger=T,left_stick_up=W",bindings);
    const KeyboardBindings rebound(bindings);
    const auto hint=photo::hints(photo::Device::keyboard,1,false,rebound),menu=photo::hints(photo::Device::keyboard,1,true,rebound);
    CHECK(hint[5].key=="Space" && hint[6].key=="P" && hint[7].key=="H" && hint[8].key=="Backspace" && hint[9].key=="Escape");
    CHECK(hint[4].key=="F2" && menu[0].key=="U/N" && menu[2].key=="Space");
    CHECK(hint[0].key=="W/Left/Down/Right / ASD");
    h.mode.mouse.capture(true);h.mode.mouse.add(20,-30);h.step(pad(),0.25);
    auto camera=h.mode.frame().camera;CHECK(approx(camera.v[3],-2) && approx(camera.v[4],3));
    h.step(pad(),0.9);CHECK(camera.v==h.mode.frame().camera.v);
    h.mode.mouse.add(10,-10);auto stick=pad();stick.rx=32767;h.step(stick,0.5);
    camera=h.mode.frame().camera;CHECK(approx(camera.v[3],-33) && approx(camera.v[4],4));
    h.mode.projection(62.5);
    h.step(pad(0x1000));CHECK(h.mode.menu_open && !h.mode.mouse.captured);
    const auto still=h.mode.frame().camera;auto move=pad(0xC030);move.lx=32767;move.rt=255;
    h.mode.mouse.add(300,300);h.step(move,3);CHECK(h.mode.frame().camera.v==still.v && !h.mode.frame().screenshot);
    h.step(pad(1));CHECK(h.mode.frame().selection==photo::menu_fov);h.step(pad(8));CHECK(h.mode.frame().camera.fov==63.5);
    h.step(pad(8),0.1);CHECK(h.mode.frame().camera.fov==63.5);
    h.step(pad(8),0.3);CHECK(h.mode.frame().camera.fov==64.5);
    for(unsigned i=0;i<100;++i)h.step(pad(8),0.04);
    CHECK(h.mode.frame().camera.fov==90);
    for(unsigned i=0;i<120;++i)h.step(pad(4),0.04);
    CHECK(h.mode.frame().camera.fov==20);
    h.step(pad(0x1000));CHECK(h.mode.frame().camera.fov==21 && h.mode.menu_open);
    h.step(pad(0x20));CHECK(h.mode.frame().camera.fov==21); // Back is ignored in the menu.
    h.step(pad(2));CHECK(h.mode.frame().selection==0);h.step(pad(4));CHECK(h.mode.frame().changes[0]==-1);
    CHECK(h.mode.frame().changes[0]==0);h.step(pad(0x1000));CHECK(h.mode.frame().changes[0]==1);
    h.step(pad(1));h.step(pad());h.step(pad(1));CHECK(h.mode.frame().selection==photo::menu_speed);
    h.step(pad(4));CHECK(h.mode.frame().camera.speed==0);h.step(pad());h.step(pad(4));CHECK(h.mode.frame().camera.speed==2);
    h.step(pad(0x2000));CHECK(!h.mode.menu_open && h.mode.active);
    h.step(pad(0x20));CHECK(!h.mode.frame().camera.fov && h.mode.frame().camera.v==photo::Camera{}.v);
    h.step(pad(0x1000));h.step(pad(2));h.step(pad(8));CHECK(h.mode.frame().camera.fov>0);
    h.step(pad(0x2000));h.step(pad());h.step(pad(0x2000));CHECK(!h.mode.active);
    h.mode.request();h.step(pad());CHECK(h.mode.frame().camera.speed==2 && !h.mode.frame().camera.fov);
    h.mode.mouse.capture(true);h.mode.mouse.add(10,10);h.mode.focused=false;h.step(stick);CHECK(!h.mode.mouse.captured && h.mode.frame().camera.v==photo::Camera{}.v);
    h.mode.focused=true;h.step(pad());CHECK(h.mode.frame().camera.v==photo::Camera{}.v);
    h.mode.mouse.capture(true);std::array<PadState,4> pads{pad()};h.mode.filter(pads,{false,true},10);CHECK(!h.mode.active && !h.mode.mouse.captured);
    for(unsigned mask=0;mask<16;++mask)CHECK(photo::capture_allowed(mask&1,mask&2,mask&4,mask&8)==(mask==3));
    h.mode.shutdown();CHECK(!h.mode.active && !h.mode.menu_open && !h.mode.mouse.captured);
}

static void photo_bar() {
    photo::mode.active=true;
    photo::mode.target_needed=true;photo::mode.target({0,0,-10});
    ach_ui::Controller::Options o;o.asynchronous=false;o.config.notifications=false;
    ach_ui::Controller controller(std::make_shared<ach_ui::Catalog>(),{},o);
    // Real DirectWrite pill widths, including long rebound keys; a fixed-width stub misses clipping/wrapping.
    for(const auto device:{photo::Device::pad,photo::Device::keyboard})for(const bool menu:{false,true}) {
        photo::mode.device=device;photo::mode.menu_open=menu;
        for(const auto [width,height]:{std::pair{1280u,720u},{1920u,1080u},{2560u,1440u},{1680u,720u},
                                      {3440u,1440u},{2560u,720u},{5120u,1440u},{7680u,1440u}}) {
            const float ppu=live::overlay_scale(width,height);
            std::vector<live::OverlaySprite> first,second;
            controller.frame(ppu,first,width/ppu);controller.frame(ppu,second,width/ppu);
            const size_t count=menu?4:11;
            CHECK(first.size()==(menu?4+2+photo::menu_rows:11) && second.size()==first.size()); // menu: hints, panel, highlight, rows
            const auto left=live::overlay_pixels(first.front(),width,height);
            const auto right=live::overlay_pixels(first[count-1],width,height);
            CHECK(std::abs(left.left-(width-right.right))<1.1f);
            const float scale=first[0].width*ppu/first[0].image->width;
            for(size_t i=0;i<count;++i) {
                const auto rect=live::overlay_pixels(first[i],width,height);
                CHECK(first[i].image==second[i].image && !first[i].full_screen && !first[i].output_pixels);
                CHECK(rect.left>=24*ppu-1 && rect.right<=width-24*ppu+1);
                CHECK(std::abs(rect.top-left.top)<0.01f && std::abs(rect.bottom-696*ppu)<1.1f);
                CHECK(std::abs(first[i].width*ppu/first[i].image->width-scale)<1e-5f);
                if(i)CHECK(live::overlay_pixels(first[i-1],width,height).right<rect.left);
            }
            if(!menu) {
                if(width*9==height*16)CHECK(scale<1 && std::abs(left.left-24*ppu)<0.01f);
                if(width==7680) {
                    CHECK(scale==1 && first.front().native);
                    CHECK(left.left<(width-height*16/9)/2.0f); // Uses the ultrawide area outside the old safe box.
                }
                std::cout<<"photo_bar "<<(device==photo::Device::pad?"pad":"keyboard")<<' '<<width<<'x'<<height
                         <<" items="<<count<<" scale="<<scale<<" bounds="<<left.left<<','<<right.right<<'\n';
            }
        }
    }
    photo::mode.shutdown();
}
static void mydata_return() {
    using namespace ach_hooks;
    auto catalog=std::make_shared<ach_ui::Catalog>();
    for(uint32_t i=1;i<=3;++i) { ach::Achievement a; a.id=i; catalog->table.items.push_back(a); }
    ach_ui::Controller::Options o; o.asynchronous=false; o.config.notifications=false;
    o.painter=[] {return std::make_unique<Painter>();}; o.pause_active=[] {return false;};
    ach_ui::Controller controller(catalog,{},o);
    take_sound(); CHECK(controller.open_menu(true) && mydata_active.load());
    CHECK(take_sound()==pack_sound(18,1)); // One normal main-menu confirm, no additional dialog-open sound.
    CHECK(controller.open_menu(true) && !take_sound());
    std::array<PadState,4> pads{pad(0x1000),pad(0x2000)};
    controller.filter(pads); CHECK(controller.menu_open());
    for(const auto& p:pads)CHECK(!p.buttons);
    pads={pad(),pad()}; controller.filter(pads); // Release the opening confirm before accepting overlay input.
    pads={pad(2),pad(0x1000)}; controller.filter(pads); CHECK(controller.selection()==1);
    for(const auto& p:pads)CHECK(!p.buttons);
    pads={pad()}; controller.filter(pads);
    pads={pad(0x2000|0x1000),pad()}; pads[0].lx=32767; pads[0].ry=-32768; pads[0].lt=255; pads[1].rt=255;
    controller.filter(pads); CHECK(!controller.menu_open() && mydata_active.load());
    CHECK(take_sound()==pack_sound(16,8));
    for(const auto& p:pads)CHECK(!p.buttons && !p.lx && !p.ry && !p.lt && !p.rt);
    pads={pad(0x10),pad()}; controller.filter(pads); CHECK(!pads[0].buttons && mydata_active.load());
    pads={pad(),pad()}; pads[1].rx=16000; controller.filter(pads); CHECK(!pads[1].rx && mydata_active.load());
    pads={pad(),pad()}; pads[2]=pad(); pads[2].lt=1; controller.filter(pads); CHECK(!pads[2].lt && mydata_active.load());
    pads={pad(),pad()}; pads[3]=pad(0x1000); controller.filter(pads); CHECK(!pads[3].buttons && mydata_active.load());
    pads={pad(),pad()}; controller.filter(pads); CHECK(!mydata_active.load());
    pads={pad(0x1000),pad(0x1000)}; controller.filter(pads); CHECK(pads[0].buttons==0x1000 && pads[1].buttons==0x1000);
    CHECK(controller.open_menu(true)); controller.close_menu(); pads={pad()}; controller.filter(pads); CHECK(!mydata_active.load());
    o.config.menu=ach_ui::MenuMode::off; ach_ui::Controller off(catalog,{},o);
    CHECK(!off.open_menu(true) && !off.menu_open() && !mydata_active.load());
    CHECK(off.filter(pad(0x20)).buttons==0x20 && !off.menu_open());
    _putenv_s("CORE_ACH_MENU","off"); CHECK(ach_ui::read_config(1).menu==ach_ui::MenuMode::off); _putenv_s("CORE_ACH_MENU","");
}
static void ring_route(const char* path) {
    std::ifstream input(path);CHECK(bool(input));const auto script=parse_input_script(input);const auto& race=script.sections[1];
    const auto start=std::find_if(race.begin(),race.end(),[](const auto& e){return e.pad.buttons==0x10;});
    CHECK(start!=race.end() && race.end()-start>=10);
    CHECK((start+1)->pad==pad());
    for(unsigned i=0;i<3;++i) {
        const auto& pulse=*(start+2+i*2);const auto& release=*(start+3+i*2);
        CHECK(pulse.tick==start->tick+120000*(i+1) && pulse.pad.lx==-30000 && !pulse.pad.buttons);
        CHECK(release.tick==pulse.tick+18000 && release.pad==pad());
    }
    CHECK((start+8)->tick==start->tick+510000 && (start+8)->pad.buttons==0x1000 && (start+9)->pad==pad());
    for(const auto& e:race)CHECK(!(e.pad.buttons&0x20));
}
static void orbit_camera() {
    const std::array<double,3> target{3,2,-15};
    photo::Camera c;c.v={8,6,4,32,12,20};c.fov=55;
    const auto position=c.v;
    CHECK(c.toggle_orbit(target) && c.orbit);
    for(unsigned i=0;i<3;++i)CHECK(c.v[i]==position[i]);
    const auto centred=[&](const photo::Camera& camera) {
        const auto back=photo::offset(camera.v).back;
        std::array<double,3> view{};
        for(unsigned i=0;i<3;++i){view[i]=back[i][3];for(unsigned j=0;j<3;++j)view[i]+=back[i][j]*target[j];}
        CHECK(approx(view[0],0) && approx(view[1],0) && approx(view[2],-camera.radius()));
    };
    centred(c);const double radius=c.radius();
    auto p=pad();p.rx=32767;c.move(p,0.1);centred(c);CHECK(approx(c.radius(),radius));
    c.look(35,-22);centred(c);CHECK(approx(c.radius(),radius));
    const auto before=c.v;CHECK(c.toggle_orbit(target) && !c.orbit && c.v==before && c.fov==55);
    const auto neutral=[&]{photo::Camera a;a.v={target[0],target[1],target[2]+10,0,0,0};CHECK(a.toggle_orbit(target));return a;};
    c=neutral();p=pad();p.rx=32767;c.move(p,0.1);CHECK(c.v[0]<target[0] && c.v[3]<0);centred(c);
    c=neutral();p.rx=-32767;c.move(p,0.1);CHECK(c.v[0]>target[0] && c.v[3]>0);centred(c);
    c=neutral();p=pad();p.ry=32767;c.move(p,0.1);CHECK(c.v[1]<target[1] && c.v[4]>0);centred(c);
    c=neutral();p.ry=-32767;c.move(p,0.1);CHECK(c.v[1]>target[1] && c.v[4]<0);centred(c);
    c=neutral();p=pad();p.lx=32767;c.move(p,0.1);CHECK(c.v[0]>target[0] && approx(c.radius(),10));centred(c);
    c=neutral();p.lx=-32767;c.move(p,0.1);CHECK(c.v[0]<target[0] && approx(c.radius(),10));centred(c);
    c=neutral();p=pad();p.ly=32767;c.move(p,0.1);CHECK(approx(c.radius(),9));centred(c);
    p.ly=-32767;c.move(p,0.1);CHECK(approx(c.radius(),10));centred(c);
    p.ly=32767;c.move(p,100);CHECK(approx(c.radius(),0.05));centred(c);
    c=neutral();p=pad();p.rt=255;c.move(p,0.1);CHECK(c.v[1]==target[1]+1);centred(c);
    p.rt=0;p.lt=255;c.move(p,0.1);CHECK(c.v[1]==target[1]);centred(c);
    c=neutral();c.v={target[0],target[1]+1,target[2],0,0,0};c.aim();
    c.move(p,0.1);CHECK(approx(c.radius(),1));centred(c); // Vertical movement cannot land on the target itself.
    c=neutral();c.look(10,-10);CHECK(c.v[0]<target[0] && c.v[1]<target[1] && approx(c.radius(),10));centred(c);
    c.reset();CHECK(!c.orbit && !c.fov && c.v==photo::Camera{}.v);
    Harness h;h.mode.request();h.step(pad());h.step(pad(0x40));CHECK(!h.mode.frame().camera.orbit);
    h.mode.target(target);CHECK(h.mode.frame().target);h.step(pad());h.step(pad(0x40));CHECK(h.mode.frame().camera.orbit);
    h.step(pad());h.step(pad(0x20));CHECK(!h.mode.frame().camera.orbit && h.mode.frame().target);
    const auto hint=photo::hints(photo::Device::keyboard,1,false,player1_keys(),true,false);
    CHECK(hint.size()==11 && hint[5].key=="Left Ctrl" && hint[5].text=="Orbit Off");
    auto binding=default_bindings(0);binding[InputAction::left_thumb]='O';
    CHECK(photo::hints(photo::Device::keyboard,1,false,KeyboardBindings(binding),true,true)[5].key=="O");
    CHECK(photo::hints(photo::Device::pad,1,false,player1_keys(),true,true)[5].text=="Orbit On");
}
static void target_source() {
    std::map<uint64_t,uint32_t> words{{0x83E52F8C,0x1000},{0x1050,0x2000},{0x2008,11},{0x2828,0x3000},
        {0x307B,1},{0x83E52F5C,0x4000},{0x4098,1},{0x409C,1},{0x82B0569F,1},
        {0x83E52FDC,0x5000},{0x5014,8},{0x5024,0x6000},{0x5028,0x6020},{0x6000,0x7000},
        {0x83E516A0,0x8000},{0x8074,0x9000},{0x9008,0xA000},{0x900C,0xA008},{0xA000,0xB000},
        {0x901C,1}}; // Current camera is UI slot 1; the target must use the frozen scene slot 0.
    const auto read=[&](uint64_t a,unsigned)->std::optional<uint32_t>{const auto it=words.find(a);return it==words.end()?std::nullopt:std::optional(it->second);};
    auto view=photo::orientation(45,20,0);view[0][3]=3;view[1][3]=5;view[2][3]=-20;
    const std::array<float,3> world{4,2,6};
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)words[0xB020+i*16+j*4]=std::bit_cast<uint32_t>(float(view[j][i]));
    for(unsigned i=0;i<3;++i)words[0x7120+i*4]=std::bit_cast<uint32_t>(world[i]);
    const auto target=photo::rider_target(read);CHECK(target);
    for(unsigned i=0;i<3;++i){double expected=view[i][3];for(unsigned j=0;j<3;++j)expected+=float(view[i][j])*world[j];CHECK(approx((*target)[i],expected));}
    for(const auto [at,value]:std::array<std::pair<uint64_t,uint32_t>,8>{{{0x307B,0},{0x4098,2},{0x409C,2},
        {0x82B0569F,0},{0x5028,0x6000},{0xA000,0},{0xB020,0x7FC00000},{0x7120,0x7F800000}}}) {
        const auto old=words[at];words[at]=value;CHECK(!photo::rider_target(read));words[at]=old;
    }
    words.erase(0x7124);CHECK(!photo::rider_target(read));
}
static void camera_files() {
    photo::Camera c;c.v={1.2345678901234567,-0.0,8,-32,15,45};c.fov=63.5;c.speed=2;c.toggle_orbit({2,3,-6});
    const auto line=photo::camera_line({"rider front",c});const auto saved=photo::read_camera(line);
    CHECK(saved.label=="rider front" && saved.camera.v==c.v && saved.camera.target==c.target && saved.camera.orbit && saved.camera.fov==63.5);
    const auto rejects=[](const std::string& s){bool bad=false;try{photo::read_camera(s);}catch(const std::exception&){bad=true;}CHECK(bad);};
    rejects(line+" extra");rejects("photo_camera_v2 \"x\" 0 0 0 0 0 0 0 1 0 0 0 0");
    for(const auto fov:{"nan","inf","19","91"})rejects("photo_camera_v1 \"x\" 0 0 0 0 0 0 "+std::string(fov)+" 1 0 0 0 0");
    rejects("photo_camera_v1 \"x\" 0 0 0 0 0 0 0 3 0 0 0 0");rejects("photo_camera_v1 \"x\" 0 0 0 0 0 0 0 1 2 0 0 0");
    const auto path=std::filesystem::path("photo-camera-test.txt");CHECK(!std::filesystem::exists(path));
    photo::CameraFile file(path);CHECK(file.append(c)==0);c.reset();CHECK(file.append(c)==1);
    auto [index,first]=file.next();CHECK(index==0 && first.camera.v==saved.camera.v);
    auto [second_index,second]=file.next();CHECK(second_index==1 && second.camera.v==c.v && !second.camera.fov);
    CHECK(file.next().first==0);
    Harness h;CHECK(!h.mode.apply(first.camera,0));h.mode.request();h.step(pad());CHECK(h.mode.apply(first.camera,0));
    auto held=pad();held.lx=32767;h.step(held);CHECK(h.mode.frame(false).camera.v==first.camera.v);
    CHECK(h.mode.frame(false).camera_index==0 && h.mode.frame().camera.v==first.camera.v && h.mode.frame().camera_index==-1);
    {std::ofstream corrupt(path,std::ios::app);corrupt<<"broken\n";}
    bool bad=false;try{file.next();}catch(const std::exception&){bad=true;}CHECK(bad);
    std::filesystem::remove(path);
}
int main(int argc,char** argv) {
    try {
        if(argc>1 && std::string_view(argv[1])=="--photo-bar-rebound") {
            const auto hint=photo::hints(photo::Device::keyboard,1,false),menu=photo::hints(photo::Device::keyboard,1,true);
            CHECK(hint[0].key=="W/Left/Down/Right / ASD" && hint[2].key=="Home/End" && hint[8].key=="Backspace");
            CHECK(menu[0].key=="Page Up/Page Down");
            photo_bar();return 0;
        }
        gates();movement();controls();sweep();routing();options_mouse_device();photo_bar();mydata_return();orbit_camera();target_source();camera_files();
        if(argc>1)ring_route(argv[1]);
        for(int i=3;i<argc;++i)ring_route(argv[i]);
        if(argc>2){std::ifstream route(argv[2]);CHECK(bool(route));CHECK(!parse_input_script(route).sections[0].empty());}
        std::cout<<"live_photo passed\n";return 0;
    }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
