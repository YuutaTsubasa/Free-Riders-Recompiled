// SPDX-License-Identifier: GPL-3.0-or-later
// CORE_INPUT_LIVE=1 uses the launcher player1_keys bindings throughout the game.
#include "input_script.h"
#include "achievement_hooks.h"
#include "live/photo_mode.h"
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "boot2_state.h"

namespace core {
static std::unique_ptr<InputSampler> active;
static std::vector<PadFilter> pad_filters;
void add_pad_filter(PadFilter filter) { pad_filters.push_back(std::move(filter)); }
static void bad(unsigned line, const char* reason) {
    throw std::runtime_error("CORE_INPUT_SCRIPT line "+std::to_string(line)+": "+reason);
}
static uint64_t number(const std::string& text, uint64_t maximum, unsigned line, bool hex=false) {
    std::string_view digits=text;
    int base=10;
    if (hex && digits.starts_with("0x")) { digits.remove_prefix(2); base=16; }
    uint64_t value=0;
    const auto result=std::from_chars(digits.data(),digits.data()+digits.size(),value,base);
    if (digits.empty() || result.ec!=std::errc{} || result.ptr!=digits.data()+digits.size() || value>maximum)
        bad(line,"invalid or overflowing unsigned field");
    return value;
}
static int16_t axis(const std::string& text, unsigned line) {
    int value=0;
    const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
    if (result.ec!=std::errc{} || result.ptr!=text.data()+text.size() || value < -32768 || value>32767)
        bad(line,"stick must be -32768..32767");
    return int16_t(value);
}
InputScript parse_input_script(std::istream& stream) {
    InputScript script;
    std::array<bool,2> seen{};
    int section=-1;
    unsigned line=0;
    bool header=false;
    std::string text;
    while (std::getline(stream,text)) {
        ++line;
        if (line==1 && text.starts_with("\xEF\xBB\xBF")) text.erase(0,3);
        text=text.substr(0,text.find('#'));
        std::istringstream words(text);
        std::vector<std::string> fields;
        for (std::string word; words>>word;) fields.push_back(std::move(word));
        if (fields.empty()) continue;
        if (!header) {
            if (fields!=std::vector<std::string>{"CORE_INPUT_SCRIPT","1","60000"}) bad(line,"expected CORE_INPUT_SCRIPT 1 60000");
            header=true; continue;
        }
        if (fields[0].starts_with('[')) {
            if (fields.size()!=1 || (fields[0]!="[menu_ready]" && fields[0]!="[race_begin]")) bad(line,"unknown section");
            section=fields[0]=="[menu_ready]" ? 0 : 1;
            if (seen[section]) bad(line,"duplicate section");
            seen[section]=true; continue;
        }
        if (section<0 || fields.size()<3) bad(line,"event requires a section and fields");
        InputEvent event; event.line=line; event.tick=number(fields[0],UINT64_MAX,line);
        if (fields[1]=="say") {
            if (fields.size()!=3 || fields[2].size()>31) bad(line,"say requires one word of at most 31 ASCII characters");
            for (unsigned char c:fields[2]) if (c<33 || c>126) bad(line,"speech word must be ASCII");
            event.word=fields[2];
        } else if (fields[1]=="pad") {
            if (fields.size()!=11) bad(line,"pad requires player connected buttons LT RT LX LY RX RY");
            event.player=unsigned(number(fields[2],3,line));
            auto& p=event.pad;
            p.connected=number(fields[3],1,line)!=0;
            p.buttons=uint16_t(number(fields[4],65535,line,true));
            if (p.buttons&~0xF3FFu) bad(line,"unknown XInput button bits");
            p.lt=uint8_t(number(fields[5],255,line)); p.rt=uint8_t(number(fields[6],255,line));
            p.lx=axis(fields[7],line); p.ly=axis(fields[8],line); p.rx=axis(fields[9],line); p.ry=axis(fields[10],line);
            if (!p.connected && p!=PadState{}) bad(line,"disconnected pad fields must be zero");
        } else bad(line,"unknown event");
        auto& events=script.sections[section];
        if (!events.empty() && event.tick<events.back().tick) bad(line,"ticks are out of order");
        for (auto it=events.rbegin();it!=events.rend();++it) {
            const bool same=event.word.empty() ? it->word.empty() && it->player==event.player : !it->word.empty();
            if (!same) continue;
            if (it->tick==event.tick) bad(line,"duplicate player or speech at the same tick");
            if (event.tick-it->tick<1000 && (!event.word.empty() || event.pad!=it->pad))
                bad(line,"input edges must span at least one 60 Hz sample (1000 ticks)");
            break;
        }
        events.push_back(std::move(event));
    }
    if (stream.bad()) bad(line,"read failed");
    if (!header) bad(line+1,"missing version line");
    return script;
}
InputSampler::InputSampler(InputScript script, bool live):script_(std::move(script)),live_(live) { raw_[0].connected=pads_[0].state.connected=true; }
PadState keyboard_pad(const std::array<bool,256>& keys,bool foreground,bool photo,const KeyboardBindings& resolved) {
    using A=InputAction;
    PadState pad;pad.connected=true;
    if(!foreground)return pad;
    const auto& bindings=resolved.bindings;
    const auto down=[&](A action) {const int key=bindings[action];return key>0 && key<256 && keys[key];};
    constexpr std::array<uint16_t,16> bits{0x1000,0x2000,0x4000,0x8000,0x100,0x200,0,0,0x10,0x20,0x40,0x80,1,2,4,8};
    for(unsigned i=0;i<bits.size();++i)if(down(A(i)))pad.buttons|=bits[i];
    const auto fallback=[&](int key) {return photo && !resolved.used[key] && keys[key];};
    const auto axis=[](bool low,bool high) {return int16_t(low==high?0:low?-32768:32767);};
    pad.lx=axis(down(A::left_stick_left)||fallback('A'),down(A::left_stick_right)||fallback('D'));
    pad.ly=axis(down(A::left_stick_down)||fallback('S'),down(A::left_stick_up)||fallback('W'));
    pad.rx=axis(down(A::right_stick_left),down(A::right_stick_right));
    pad.ry=axis(down(A::right_stick_down),down(A::right_stick_up));
    pad.lt=down(A::left_trigger)?255:0;pad.rt=down(A::right_trigger)?255:0;
    if(photo && !bindings[A::right_thumb] && keys[0xA0])pad.buttons|=0x80;
    if(photo && !bindings[A::left_thumb] && keys[0xA2])pad.buttons|=0x40;
    return pad;
}
PadState combine_pads(PadState pad,const PadState& keyboard) {
    pad.buttons|=keyboard.buttons;
    pad.lt=std::max(pad.lt,keyboard.lt);pad.rt=std::max(pad.rt,keyboard.rt);
    const auto axis=[](int16_t a,int16_t b){return std::abs(int(b))>std::abs(int(a))?b:a;};
    pad.lx=axis(pad.lx,keyboard.lx);pad.ly=axis(pad.ly,keyboard.ly);
    pad.rx=axis(pad.rx,keyboard.rx);pad.ry=axis(pad.ry,keyboard.ry);
    return pad;
}
PadState SecondPadJoin::update(const PadState& raw) {
    joined_=raw.connected && (joined_ || (raw.buttons&(0x1000|0x10)));
    return joined_ ? raw : PadState{};
}
namespace {
// Loaded at run time so the parser tests need no input libraries.
struct LiveSource {
    struct Gamepad { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
    struct State { uint32_t packet; Gamepad pad; };
    using GetState=uint32_t(__stdcall*)(uint32_t, State*);
    using KeyState=int16_t(__stdcall*)(int);
    using Foreground=HWND(__stdcall*)();
    GetState get_state=nullptr; KeyState key_state=nullptr;
    Foreground foreground=nullptr;
    // XInputGetState on an empty port can take milliseconds, so only this thread looks for the second pad; sample reads
    // it only once it is there. CORE_SECOND_PAD=0: never.
    std::atomic<bool> second_seen{false};
    std::jthread second_watcher;
    PadState read_second() {
        State state{};
        if (get_state(1,&state)!=0) { second_seen.store(false,std::memory_order_relaxed); return {}; }
        PadState p; p.connected=true;
        p.buttons=uint16_t(state.pad.buttons&0xF3FFu); p.lt=state.pad.lt; p.rt=state.pad.rt;
        p.lx=state.pad.lx; p.ly=state.pad.ly; p.rx=state.pad.rx; p.ry=state.pad.ry;
        return p;
    }
    LiveSource() {
        for (const char* name:{"xinput1_4.dll","xinput9_1_0.dll"})
            if (auto* module=LoadLibraryA(name)) { get_state=reinterpret_cast<GetState>(GetProcAddress(module,"XInputGetState")); if (get_state) break; }
        if (auto* module=LoadLibraryA("user32.dll")) {
            key_state=reinterpret_cast<KeyState>(GetProcAddress(module,"GetAsyncKeyState"));
            foreground=reinterpret_cast<Foreground>(GetProcAddress(module,"GetForegroundWindow"));
        }
        const wchar_t* second=_wgetenv(L"CORE_SECOND_PAD");
        if (get_state && !(second && std::wstring_view(second)==L"0"))
            second_watcher=std::jthread([this](std::stop_token stop) {
                for (unsigned wait=0;!stop.stop_requested();wait=(wait+1)%20) {
                    if (!wait && !second_seen.load(std::memory_order_relaxed)) {
                        State state{};
                        if (get_state(1,&state)==0) second_seen.store(true,std::memory_order_relaxed);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            });
    }
    PadState read() const {
        PadState p; p.connected=true;
        State state{};
        if (get_state && get_state(0,&state)==0) {
            p.buttons=uint16_t(state.pad.buttons&0xF3FFu); p.lt=state.pad.lt; p.rt=state.pad.rt;
            p.lx=state.pad.lx; p.ly=state.pad.ly; p.rx=state.pad.rx; p.ry=state.pad.ry;
        }
        live::photo::mode.pad_activity(p);
        const auto window=input_window.load();
        if (!key_state || !foreground || !window || foreground()!=window) return p;
        std::array<bool,256> keys{};
        const auto& resolved=player1_keys();
        for(unsigned i=0;i<resolved.poll_count;++i) {
            const auto key=resolved.poll_keys[i];keys[key]=(key_state(key)&0x8000)!=0;
        }
        if(keys[0x12])keys[0x0D]=false; // Alt+Enter belongs to the window's fullscreen toggle.
        return combine_pads(p,keyboard_pad(keys,true,live::photo::mode.active.load(std::memory_order_relaxed)));
    }
};
}
bool InputSampler::anchor(InputAnchor anchor, uint64_t tick) {
    auto& origin=origins_[size_t(anchor)];
    if (origin) return false;
    origin=tick; return true;
}
std::string InputSampler::sample(uint64_t tick) {
    if (previous_ && tick<*previous_) throw std::runtime_error("input simulation clock moved backwards");
    previous_=tick;
    const auto publish=[&] {
        auto filtered=raw_;
        for(const auto& filter:pad_filters)filter(filtered);
        std::lock_guard lock(mutex_);
        for(unsigned i=0;i<pads_.size();++i) {
            if(live_)filtered[i].buttons=boot2::filter_live_buttons(filtered[i].buttons);
            if(pads_[i].state!=filtered[i]){pads_[i].state=filtered[i];++pads_[i].packet;}
        }
        second_present_.store(filtered[1].connected,std::memory_order_relaxed);
    };
    if (live_) {
        static LiveSource source;
        raw_[0]=source.read();
        if (source.second_seen.load(std::memory_order_relaxed) || raw_[1].connected) {
            static SecondPadJoin join;
            raw_[1]=join.update(source.second_seen.load(std::memory_order_relaxed) ? source.read_second() : PadState{});
        }
        publish();
        return {};
    }
    const size_t section=origins_[1] ? 1 : 0;
    if (!origins_[section]) return {};
    if (tick<*origins_[section]) throw std::runtime_error("input sample precedes anchor");
    const uint64_t relative=tick-*origins_[section];
    auto updated=raw_;
    std::array<bool,4> changed{};
    std::string speech;
    auto cursor=next_[section];
    const auto& events=script_.sections[section];
    for (;cursor<events.size() && events[cursor].tick<=relative;++cursor) {
        const auto& event=events[cursor];
        if (!event.word.empty()) {
            if (!speech.empty()) bad(event.line,"multiple speech events crossed in one update");
            speech=event.word;
        } else if (updated[event.player]!=event.pad) {
            if (changed[event.player]) bad(event.line,"pad edge lost between logical updates");
            changed[event.player]=true;
            updated[event.player]=event.pad;
        }
    }
    raw_=updated;publish();
    next_[section]=cursor;
    return speech;
}
PadSnapshot InputSampler::poll(unsigned player) const {
    if (player>=4) throw std::out_of_range("input player");
    std::lock_guard lock(mutex_); return pads_[player];
}
void initialize_input_script() {
    (void)player1_keys();
    if (const wchar_t* live=_wgetenv(L"CORE_INPUT_LIVE"); live && std::wstring_view(live)==L"1") {
        active=std::make_unique<InputSampler>(InputScript{},true); return;
    }
    const wchar_t* path=_wgetenv(L"CORE_INPUT_SCRIPT");
    if (!path) return;
    std::ifstream file{std::filesystem::path(path)};
    if (!file) bad(1,"cannot open script");
    active=std::make_unique<InputSampler>(parse_input_script(file));
    if (const wchar_t* as_live=_wgetenv(L"CORE_INPUT_AS_LIVE"); as_live && std::wstring_view(as_live)==L"1") active->set_as_live(true);
}
InputSampler* input_script() { return active.get(); }
}
