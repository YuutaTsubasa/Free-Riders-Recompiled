// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace core::live::screenshot {
inline bool equal(std::string_view a,std::string_view b) {
    if(a.size()!=b.size())return false;
    for(size_t i=0;i<a.size();++i) {
        const auto lower=[](char c){return c>='A' && c<='Z'?char(c+'a'-'A'):c;};
        if(lower(a[i])!=lower(b[i]))return false;
    }
    return true;
}
struct Key {uint32_t code=0x2c;std::string_view reason;};
inline Key parse_key(std::string_view name,const std::array<bool,256>& used={}) {
    struct Named {std::string_view name;uint32_t code;};
    const auto key=[&](uint32_t code)->Key{return used[code]?Key{0x2c,"key is bound to the game"}:Key{code,{}};};
    for(const auto& named:{Named{"PrintScreen",0x2c},{"Pause",0x13},{"ScrollLock",0x91},{"Insert",0x2d},{"Delete",0x2e},
         {"Home",0x24},{"End",0x23},{"PageUp",0x21},{"PageDown",0x22},{"Left",0x25},{"Right",0x27},{"Up",0x26},{"Down",0x28},
         {"ArrowLeft",0x25},{"ArrowRight",0x27},{"ArrowUp",0x26},{"ArrowDown",0x28},{"Enter",0x0d},{"Return",0x0d},
         {"Backspace",0x08},{"Esc",0x1b},{"Escape",0x1b},{"Space",0x20},{"Tab",0x09}})
        if(equal(name,named.name))return key(named.code);
    if(name.size()==1) {
        auto c=name[0];if(c>='a' && c<='z')c=char(c+'A'-'a');
        if((c>='A' && c<='Z') || (c>='0' && c<='9'))return key(uint32_t(c));
    }
    for(unsigned i=1;i<=12;++i)if(equal(name,"F"+std::to_string(i)))return key(0x6f+i);
    return {0x2c,"unknown key name"};
}

enum class Format {bmp,png,jpg};
inline Format parse_format(std::string_view name,bool& valid) {
    valid=true;
    if(equal(name,"bmp"))return Format::bmp;
    if(equal(name,"png"))return Format::png;
    if(equal(name,"jpg"))return Format::jpg;
    valid=false;return Format::bmp;
}
inline const char* extension(Format format) {return format==Format::png?"png":format==Format::jpg?"jpg":"bmp";}
inline std::string file_stem(const std::tm& local,unsigned milliseconds) {
    char out[64];
    std::snprintf(out,sizeof(out),"SFR_%04d%02d%02d_%02d%02d%02d_%03u",local.tm_year+1900,local.tm_mon+1,local.tm_mday,
        local.tm_hour,local.tm_min,local.tm_sec,milliseconds);
    return out;
}
inline std::filesystem::path file_name(const std::filesystem::path& directory,std::string_view stem,Format format,uint64_t collision=0) {
    return directory/(std::string(stem)+(collision?"_"+std::to_string(collision):"")+"."+extension(format));
}
inline std::filesystem::path available_name(const std::filesystem::path& directory,std::string_view stem,Format format,auto exists) {
    for(uint64_t i=0;;++i) {
        auto path=file_name(directory,stem,format,i);if(!exists(path))return path;
        if(i==UINT64_MAX)throw std::runtime_error("screenshot name space exhausted");
    }
}
inline std::vector<uint8_t> bmp(std::span<const uint8_t> bgra,uint32_t width,uint32_t height,size_t pitch) {
    const uint64_t stride=(uint64_t(width)*3+3)&~uint64_t(3),size=54+stride*height;
    if(!width || !height || width>INT32_MAX || height>INT32_MAX || uint64_t(width)*4>pitch || size>UINT32_MAX ||
       uint64_t(height-1)>std::numeric_limits<size_t>::max()/pitch ||
       uint64_t(height-1)*pitch>bgra.size() || uint64_t(width)*4>bgra.size()-size_t(height-1)*pitch)
        throw std::runtime_error("invalid screenshot BGRA rows");
    std::vector<uint8_t> out(size_t(size),0);
    const auto put=[&](size_t at,uint32_t n,unsigned count=4){for(unsigned i=0;i<count;++i)out[at+i]=uint8_t(n>>(i*8));};
    out[0]='B';out[1]='M';put(2,uint32_t(size));put(10,54);put(14,40);put(18,width);put(22,height);
    put(26,1,2);put(28,24,2);put(34,uint32_t(stride*height));
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
        const auto src=size_t(height-1-y)*pitch+size_t(x)*4,dst=54+size_t(y*stride)+size_t(x)*3;
        for(unsigned c=0;c<3;++c)out[dst+c]=bgra[src+c];
    }
    return out;
}
}
