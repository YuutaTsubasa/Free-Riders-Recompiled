// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "photo_probe.h"
#include "race_state.h"
#include "gfx_options.h"
#include "../input_script.h"
#include <chrono>
#include <utility>

namespace core::live::photo {
struct Entry {
    bool paused=false,single_view=false;
    const char* refusal() const {
        if(!single_view)return "requires_single_view_race";
        if(!paused)return "pause_owner_not_held";
        return nullptr;
    }
};
template<class Read> Entry entry(Read read) {
    // 8222B520 requests the view count; 8222B5B0 applies it to camera viewports at manager +152.
    const auto manager=read(0x83E52F5Cull,4u);
    const auto views=manager && *manager && !(*manager&3)?read(uint64_t(*manager)+152,4u):std::nullopt;
    return {race_running(read,true),views && *views==1};
}
struct Camera {
    std::array<double,6> v{}; // dx, dy, dz, yaw, pitch, roll in the original camera's axes
    unsigned speed=1;
    double fov=0; // Zero keeps the scene projection exactly as submitted.
    bool orbit=false;
    std::array<double,3> target{};
    void reset() {v={};fov=0;orbit=false;target={};}
    double radius() const {return std::hypot(v[0]-target[0],v[1]-target[1],v[2]-target[2]);}
    void aim() {
        constexpr double degrees=180/3.14159265358979;
        const double x=target[0]-v[0],y=target[1]-v[1],z=target[2]-v[2];
        if(x || z)v[3]=std::atan2(-x,-z)*degrees;
        v[4]=std::atan2(y,std::hypot(x,z))*degrees;
    }
    bool toggle_orbit(const std::array<double,3>& point) {
        if(orbit){orbit=false;return true;}
        if(std::hypot(v[0]-point[0],v[1]-point[1],v[2]-point[2])<0.05)return false;
        target=point;orbit=true;aim();return true;
    }
    void rotate(double yaw,double pitch) {
        const double distance=orbit?radius():0;
        v[3]=std::remainder(v[3]+yaw,360);
        v[4]=std::clamp(v[4]+pitch,-89.0,89.0);
        if(orbit) {
            const auto axes=orientation(v[3],v[4],v[5]);
            for(unsigned i=0;i<3;++i)v[i]=target[i]+axes[i][2]*distance;
        }
    }
    static double stick(int16_t value) {
        const double magnitude=std::min(32767,std::abs(int(value)));
        return magnitude<=8000?0:std::copysign((magnitude-8000)/24767,value);
    }
    void look(int64_t x,int64_t y) {
        if(x || y)rotate(-double(x)*0.1,-double(y)*0.1);
    }
    void move(const PadState& pad,double seconds) {
        constexpr double speeds[]={2,10,40};
        const double turn=(speed==0?20:60)*seconds;
        if(stick(pad.rx) || stick(pad.ry))rotate(-stick(pad.rx)*turn,stick(pad.ry)*turn);
        // Positive roll rotates the rendered image clockwise: inverse Rz sends screen-right toward -Y.
        v[5]=std::remainder(v[5]+(int(bool(pad.buttons&0x200))-int(bool(pad.buttons&0x100)))*turn,360);
        const double distance=speeds[speed]*seconds,x=stick(pad.lx),z=-stick(pad.ly);
        if(orbit) {
            if(x)rotate(x*distance/std::max(radius(),0.05)*180/3.14159265358979,0);
            const auto axes=orientation(v[3],v[4],v[5]);
            const double next=std::max(0.05,radius()+z*distance);
            if(z)for(unsigned i=0;i<3;++i)v[i]=target[i]+axes[i][2]*next;
            if(pad.rt!=pad.lt) {
                const double height=v[1];v[1]+=(double(pad.rt)-pad.lt)/255*distance;
                if(radius()<0.05)v[1]=height;
                aim();
            }
            return;
        }
        const auto axes=orientation(v[3],v[4],v[5]);
        for(unsigned i=0;i<3;++i)v[i]+=(axes[i][0]*x+axes[i][2]*z)*distance;
        v[1]+=(double(pad.rt)-pad.lt)/255*distance;
    }
};
struct Quarantine {
    uint16_t buttons=0;
    bool left=false,right=false,lt=false,rt=false;
    static bool centred(int16_t x,int16_t y) {return std::abs(int(x))<=8000 && std::abs(int(y))<=8000;}
    void hold(const PadState& p) {
        buttons=p.buttons;left=!centred(p.lx,p.ly);right=!centred(p.rx,p.ry);lt=p.lt!=0;rt=p.rt!=0;
    }
    PadState filter(PadState p) {
        if(!p.connected){*this={};return p;}
        buttons&=p.buttons;p.buttons&=uint16_t(~buttons);
        left=left && !centred(p.lx,p.ly);right=right && !centred(p.rx,p.ry);
        lt=lt && p.lt!=0;rt=rt && p.rt!=0;
        if(left)p.lx=p.ly=0;if(right)p.rx=p.ry=0;
        if(lt)p.lt=0;if(rt)p.rt=0;
        return p;
    }
};
enum class Device {pad,keyboard};
inline constexpr const char* speed_names[]={"Slow","Medium","Fast"};
inline constexpr std::array menu_options{GfxOption::msaa,GfxOption::anisotropy,GfxOption::transparency_aa,GfxOption::shadow_scale,GfxOption::resolution};
inline constexpr const char* menu_names[]={"MSAA","Anisotropic Filtering","Transparency AA","Shadow","Render Size","Camera Speed","FOV"};
inline constexpr unsigned menu_rows=std::size(menu_names),menu_speed=unsigned(menu_options.size()),menu_fov=menu_speed+1;
struct Hint {std::string key,text;};
inline std::vector<Hint> hints(Device device,unsigned speed,bool menu,const KeyboardBindings& keys=player1_keys(),bool target=false,bool orbit=false) {
    using A=InputAction;
    const bool pad=device==Device::pad;
    const auto name=[&](A a){return key_name(keys.bindings[a]);};
    const auto pair=[&](A a,A b){return name(a)+"/"+name(b);};
    const auto stick=[&](A up,A left,A down,A right) {
        if(keys.bindings[up]==0x26 && keys.bindings[left]==0x25 && keys.bindings[down]==0x28 && keys.bindings[right]==0x27)return std::string("Arrows");
        const std::array<std::string,4> names{name(up),name(left),name(down),name(right)};
        const bool letters=std::all_of(names.begin(),names.end(),[](const auto& s){return s.size()==1;});
        return names[0]+(letters?"":"/")+names[1]+(letters?"":"/")+names[2]+(letters?"":"/")+names[3];
    };
    if(menu)return {{pad?"D-pad Up/Down":pair(A::dpad_up,A::dpad_down),"Select"},
        {pad?"D-pad Left/Right":pair(A::dpad_left,A::dpad_right),"Change"},
        {pad?"A":name(A::a),"Next"},{pad?"B":name(A::b),"Back"}};
    std::string move=stick(A::left_stick_up,A::left_stick_left,A::left_stick_down,A::left_stick_right);
    std::string fallback;for(int key:{'W','A','S','D'})if(!keys.used[key])fallback+=char(key);
    if(!fallback.empty())move+=" / "+fallback;
    std::vector<Hint> out{{pad?"LS":move,"Move"},{pad?"RS":"Mouse / "+stick(A::right_stick_up,A::right_stick_left,A::right_stick_down,A::right_stick_right),"Look"},
        {pad?"LT/RT":pair(A::left_trigger,A::right_trigger),"Down/Up"},
        {pad?"LB/RB":pair(A::left_shoulder,A::right_shoulder),"Roll"},
        {pad?"R3":keys.bindings[A::right_thumb]?name(A::right_thumb):"Left Shift",std::string("Speed ")+speed_names[speed]},
        {pad?"A":name(A::a),"Options"},{pad?"Start":name(A::start),"Capture"},
        {pad?"X":name(A::x),"UI"},{pad?"Back":name(A::back),"Reset"},{pad?"B":name(A::b),"Back"}};
    if(target)out.insert(out.begin()+5,{pad?"L3":keys.bindings[A::left_thumb]?name(A::left_thumb):"Left Ctrl",orbit?"Orbit On":"Orbit Off"});
    return out;
}
constexpr bool capture_allowed(bool active,bool focused,bool menu,bool closing) {return active && focused && !menu && !closing;}
class Mouse {
    std::atomic<int64_t> x_{0},y_{0};
public:
    std::atomic<bool> captured{false};
    void capture(bool on) {captured.store(on);if(!on)drain();}
    void add(int x,int y) {if(captured.load()){x_.fetch_add(x,std::memory_order_relaxed);y_.fetch_add(y,std::memory_order_relaxed);}}
    std::array<int64_t,2> drain() {return {x_.exchange(0),y_.exchange(0)};}
};
class Mode {
public:
    // The ring request is consumed on the input thread with its pause check.
    void request() {requested_.store(true,std::memory_order_relaxed);}
    std::atomic<bool> active{false},menu_open{false},focused{true};
    std::atomic<bool> target_needed{false};
    std::atomic<Device> device{Device::pad};
    Mouse mouse;
    struct Frame {
        bool active=false,screenshot=false;Camera camera;
        bool menu=false,bar=true;unsigned selection=0;Device device=Device::pad;
        double scene_fov=0;GfxValues values,wanted;bool waiting=false;std::array<int,menu_options.size()> changes{};bool target=false;int camera_index=-1;
    };
    void keyboard_activity() {if(active.load(std::memory_order_relaxed))device.store(Device::keyboard,std::memory_order_relaxed);}
    void pad_activity(const PadState& p) {
        const auto changed=[](int a,int b){return std::abs(a)>8000 && (std::abs(b)<=8000 || std::abs(a-b)>2000);};
        if(active.load(std::memory_order_relaxed) && p.connected &&
           ((p.buttons&~last_pad_.buttons) || (p.lt>30 && p.lt>last_pad_.lt+8) || (p.rt>30 && p.rt>last_pad_.rt+8) ||
            changed(p.lx,last_pad_.lx) || changed(p.ly,last_pad_.ly) || changed(p.rx,last_pad_.rx) || changed(p.ry,last_pad_.ry)))
            device.store(Device::pad,std::memory_order_relaxed);
        last_pad_=p;
    }
    void graphics(GfxValues values,GfxValues wanted,bool waiting) {
        std::lock_guard lock(mutex_);values_=values;wanted_=wanted;waiting_=waiting;
    }
    void projection(double fov) {std::lock_guard lock(mutex_);scene_fov_=fov;}
    void target(const std::array<double,3>& point) {
        std::lock_guard lock(mutex_);
        if(active && target_needed) {
            target_=point;target_needed=false;
            core::diagnostic_log("LIVE photo_mode target source=player1_view x=%.9f y=%.9f z=%.9f\n",point[0],point[1],point[2]);
        }
    }
    bool apply(const Camera& camera,int index) {
        std::lock_guard lock(mutex_);
        if(!active)return false;
        camera_=camera;camera_index_=index;moving_=false;mouse.drain();return true;
    }
    void shutdown() {
        std::lock_guard lock(mutex_);active=false;menu_open=false;mouse.capture(false);camera_.reset();screenshot_=false;requested_=false;camera_index_=-1;
    }
    void filter(std::array<PadState,4>& pads,Entry gate,double now) {
        std::lock_guard lock(mutex_);
        const auto pad=pads[0];
        const uint16_t buttons=pad.connected?pad.buttons:0,pressed=buttons&~previous_;
        previous_=buttons;
        const double dt=std::max(0.0,now-last_);last_=now;
        bool swallow=active.load(std::memory_order_relaxed);
        const bool ring=requested_.exchange(false,std::memory_order_relaxed);
        const auto delta=mouse.drain();
        if(!swallow && ring) {
            swallow=gate.paused;
            if(const auto reason=gate.refusal())core::diagnostic_log("LIVE photo_mode refused reason=%s\n",reason);
            else {
                camera_.reset();scene_fov_=0;moving_=false;moves_=0;menu_open=false;active=true;repeat_direction_=0;
                target_.reset();target_needed=true;target_logged_=false;camera_index_=-1;
                core::diagnostic_log("LIVE photo_mode enter\nLIVE photo_mode speed=%s\n",speed_names[camera_.speed]);
            }
        } else if(swallow) {
            if(gate.refusal() || ((pressed&0x2000) && !menu_open.load())) {
                active=false;menu_open=false;mouse.capture(false);camera_.reset();screenshot_=false;camera_index_=-1;
                core::diagnostic_log("LIVE photo_mode exit\n");
            } else if(!focused.load()) {
                mouse.capture(false);
            } else if(camera_index_>=0) {
                mouse.drain(); // Present the loaded pose exactly before accepting another movement sample.
            } else if(menu_open.load()) {
                if(pressed&0x2000){menu_open=false;repeat_direction_=0;}
                else {
                    if(pressed&1)selection_=(selection_+menu_rows-1)%menu_rows;
                    if(pressed&2)selection_=(selection_+1)%menu_rows;
                    int step=(pressed&(8|0x1000)?1:0)-(pressed&4?1:0);
                    const int direction=int(bool(buttons&8))-int(bool(buttons&4));
                    if(selection_==menu_fov && direction) {
                        if(direction!=repeat_direction_){repeat_started_=now;repeat_next_=now+0.35;}
                        else if(now>=repeat_next_) {step=direction;repeat_next_=now+(now-repeat_started_>=1.5?0.04:0.12);}
                    }
                    repeat_direction_=selection_==menu_fov?direction:0;
                    if(step) {
                        if(selection_<menu_speed)changes_[selection_]+=step;
                        else if(selection_==menu_speed)camera_.speed=(camera_.speed+3+step)%3;
                        else if(scene_fov_>0)camera_.fov=std::clamp((camera_.fov?camera_.fov:scene_fov_)+step,20.0,90.0);
                    }
                }
            } else if(pressed&0x1000) {
                menu_open=true;mouse.capture(false);
            } else {
                if(pressed&0x80) {
                    camera_.speed=(camera_.speed+1)%3;
                    core::diagnostic_log("LIVE photo_mode speed=%s\n",speed_names[camera_.speed]);
                }
                if(pressed&0x20) {
                    camera_.reset();moving_=false;core::diagnostic_log("LIVE photo_mode reset\n");
                } else {
                    if(pressed&0x40) {
                        if((camera_.orbit || target_) && camera_.toggle_orbit(target_.value_or(camera_.target)))core::diagnostic_log("LIVE photo_mode orbit=%s\n",camera_.orbit?"on":"off");
                        else if(!target_logged_){target_logged_=true;core::diagnostic_log("LIVE photo_mode orbit unavailable\n");}
                    }
                    camera_.look(delta[0],delta[1]);
                    if(pad.connected)camera_.move(pad,dt);
                    const bool moving=delta[0] || delta[1] || (pad.connected && (!Quarantine::centred(pad.lx,pad.ly) || !Quarantine::centred(pad.rx,pad.ry) ||
                        pad.lt!=pad.rt || (pad.buttons&0x300)));
                    if(moving_ && !moving)core::diagnostic_log("LIVE photo_mode settled move=%u\n",++moves_);
                    moving_=moving;
                }
                if(pressed&0x4000)bar_=!bar_;
                if(pressed&0x10)screenshot_=true;
            }
        }
        for(unsigned i=0;i<pads.size();++i) {
            if(swallow){held_[i].hold(pads[i]);const bool connected=pads[i].connected;pads[i]={};pads[i].connected=connected;}
            else pads[i]=held_[i].filter(pads[i]);
        }
    }
    Frame frame(bool consume=true) {
        std::lock_guard lock(mutex_);
        Frame out{active.load(),screenshot_,camera_,menu_open.load(),bar_,selection_,device.load(),scene_fov_,values_,wanted_,waiting_,changes_,target_.has_value() || camera_.orbit,camera_index_};
        if(consume){screenshot_=false;changes_={};camera_index_=-1;}return out;
    }
private:
    std::atomic<bool> requested_{false};
    std::mutex mutex_;
    Camera camera_;
    std::optional<std::array<double,3>> target_;
    bool target_logged_=false;
    int camera_index_=-1;
    PadState last_pad_;
    std::array<Quarantine,4> held_{};
    uint16_t previous_=0;
    double last_=0,scene_fov_=0,repeat_started_=0,repeat_next_=0;
    int repeat_direction_=0;
    bool screenshot_=false,bar_=true,waiting_=false,moving_=false;
    unsigned moves_=0,selection_=0;
    GfxValues values_,wanted_;
    std::array<int,menu_options.size()> changes_{};
};
inline Mode mode;
inline double seconds() {return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
}
