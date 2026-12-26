// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/screenshot.h"
#include "live/printscreen_hook.h"
#include <iostream>
#include <set>

using namespace core::live::screenshot;
static int failures=0;
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<": "<<#x<<'\n';++failures;}}while(0)
static void keys() {
    std::array<bool,256> used{};used['Z']=true;
    CHECK(parse_key("Z",used).reason=="key is bound to the game" && parse_key("Z",used).code==0x2c);
    CHECK(parse_key("H",used).reason.empty() && parse_key("Space",used).code==32);
    CHECK(parse_key("Escape",used).code==27 && parse_key("Backspace",used).code==8);
    for(auto name:{"","F0","F13","F02","F1x","Ctrl","Alt","A1","Print Screen","unknown","\xc3\xa9"}) {
        const auto key=parse_key(name);CHECK(key.code==0x2c && key.reason=="unknown key name");
    }
    CHECK(parse_key("printscreen").code==0x2c && parse_key("PRINTSCREEN").reason.empty());
    for(unsigned i=1;i<=12;++i){const auto k=parse_key("F"+std::to_string(i));CHECK(k.code==0x6f+i && k.reason.empty());}
    for(char c='A';c<='Z';++c) {
        CHECK(parse_key(std::string(1,c)).code==unsigned(c) && parse_key(std::string(1,c)).reason.empty());
        CHECK(parse_key(std::string(1,char(c+'a'-'A'))).code==unsigned(c));
    }
    for(char c='0';c<='9';++c)CHECK(parse_key(std::string(1,c)).code==unsigned(c));
    for(auto pair:{std::pair{"Pause",0x13u},{"ScrollLock",0x91u},{"Insert",0x2du},{"Delete",0x2eu},{"Home",0x24u},
         {"End",0x23u},{"PageUp",0x21u},{"PageDown",0x22u}})CHECK(parse_key(pair.first).code==pair.second && parse_key(pair.first).reason.empty());
}
static void hook_policy() {
    for(bool focus:{false,true})for(bool closing:{false,true})for(unsigned key:{0x2cu,0x78u})
        CHECK(hook_wanted(focus,key,closing)==(focus && !closing && key==0x2c));
    for(int code:{-1,HC_ACTION,1})for(unsigned key:{0x2cu,0x41u})for(bool focus:{false,true})
        for(unsigned message:{WM_KEYDOWN,WM_KEYUP,WM_SYSKEYDOWN,WM_SYSKEYUP,WM_MOUSEMOVE}) {
            const auto event=hook_event(code,key,message,focus);
            const bool active=code==HC_ACTION && key==VK_SNAPSHOT && focus && message!=WM_MOUSEMOVE;
            CHECK(event.swallow==active && event.request==(active && (message==WM_KEYUP || message==WM_SYSKEYUP)));
        }
    PrintScreenHook idle;CHECK(!idle.installed() && !idle.take());idle.stop();CHECK(!idle.installed());
}
static void formats_and_names() {
    bool valid=false;
    CHECK(parse_format("bmp",valid)==Format::bmp && valid);CHECK(parse_format("PNG",valid)==Format::png && valid);
    CHECK(parse_format("jpg",valid)==Format::jpg && valid);
    for(auto name:{"","jpeg","gif","bmpx"})CHECK(parse_format(name,valid)==Format::bmp && !valid);
    std::tm local{};local.tm_year=126;local.tm_mon=10;local.tm_mday=4;local.tm_hour=9;local.tm_min=8;local.tm_sec=7;
    const auto stem=file_stem(local,6);CHECK(stem=="SFR_20261104_090807_006");
    const std::filesystem::path directory="screenshots";
    std::set<std::filesystem::path> used;
    for(unsigned i=0;i<12;++i) {
        const auto path=available_name(directory,stem,Format::bmp,[&](const auto& p){return used.contains(p);});
        CHECK(path==directory/(stem+(i?"_"+std::to_string(i):"")+".bmp"));CHECK(used.insert(path).second);
    }
    CHECK(file_name(directory,stem,Format::png).extension()==".png");CHECK(file_name(directory,stem,Format::jpg).extension()==".jpg");
    used.erase(file_name(directory,stem,Format::bmp,3));
    CHECK(available_name(directory,stem,Format::bmp,[&](const auto& p){return used.contains(p);})==file_name(directory,stem,Format::bmp,3));
}
static void bitmap() {
    // Two BGRA pixels per row, four bytes of source padding; BMP rows need two bytes of padding.
    const std::vector<uint8_t> rows={1,2,3,99,4,5,6,98,201,202,203,204,7,8,9,97,10,11,12,96,205,206,207,208};
    const std::vector<uint8_t> expected={
        0x42,0x4d,70,0,0,0,0,0,0,0,54,0,0,0,
        40,0,0,0,2,0,0,0,2,0,0,0,1,0,24,0,0,0,0,0,16,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        7,8,9,10,11,12,0,0,1,2,3,4,5,6,0,0};
    CHECK(bmp(rows,2,2,12)==expected);
    CHECK(bmp(std::span(rows).first(20),2,2,12)==expected); // No trailing source padding is required.
    const auto rejects=[&](uint32_t w,uint32_t h,size_t pitch,std::span<const uint8_t> bytes) {
        bool rejected=false;try{bmp(bytes,w,h,pitch);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    };
    rejects(0,2,12,rows);rejects(2,0,12,rows);rejects(2,2,7,rows);rejects(2,2,12,std::span(rows).first(19));
    rejects(UINT32_MAX,2,12,rows);rejects(2,UINT32_MAX,12,rows);rejects(2,3,SIZE_MAX,rows);
}
int main() {
    keys();hook_policy();formats_and_names();bitmap();
    std::cout<<"live_screenshot_test: "<<(failures?"FAIL":"PASS")<<" ("<<failures<<" failures)\n";return failures?1:0;
}
