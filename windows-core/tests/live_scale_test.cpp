// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/scale.h"
#include <iostream>
#include <string>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live;
constexpr bool integer_mapping() {
    for(uint32_t n=1;n<=4;++n) {
        const Scale s(n);
        for(int32_t x=-64;x<=128;++x)if(s.edge(x)!=int64_t(x)*n)return false;
        for(uint32_t x=0;x<128;++x)if(s.sample(x,128)!=x*n || s.guest(x)!=x/n)return false;
    }
    return true;
}
constexpr bool fractional_mapping() {
    for(const auto s:{Scale(3,2),Scale(3),Scale(1,2),Scale(3,4),Scale(7,3)}) {
        int64_t tiled=0;
        for(uint32_t x=0;x<128;++x)tiled+=s.edge(x+1)-s.edge(x);
        if(tiled!=s.edge(128))return false;
        for(uint32_t p=0;p<s.extent(128);++p) {
            const auto guest=s.guest(p);
            if(s.edge(guest)>p || s.edge(guest+1)<=p)return false;
        }
        if(s.numerator>=s.denominator)for(uint32_t x=0;x<128;++x)
            if(s.guest(s.sample(x,128))!=x)return false;
    }
    return true;
}
static_assert(integer_mapping() && fractional_mapping());
static_assert(Scale(6,4)==Scale(3,2) && Scale(3,2).edge(-1)==-2);
static_assert(Scale(4).fitted(8193).extent(8193)==16384);
static_assert(Scale(1,8).fitted(1).extent(1)==1);
static_assert(Scale(3,2).fitted(1280)==Scale(3,2));
static_assert(output_scale(5120,100,1280)==Scale(4) && output_scale(1440,100,720)==Scale(2));
static_assert(output_scale(5120,75,1280)==Scale(3) && output_scale(1440,75,720)==Scale(3,2));
static_assert(output_scale(5120,0,1280)==Scale(1) && output_scale(1440,0,720)==Scale(1));
static_assert(output_scale(16384,275,1280).extent(1280)==16384);
int main() try {
    CHECK(integer_mapping() && fractional_mapping());
    for(uint32_t p=0;p<=300;p+=25) {
        bool valid=false;CHECK(resolution_percent(std::to_string(p),valid)==p && valid);
        const auto x=output_scale(5120,p,1280),y=output_scale(1440,p,720);
        CHECK(x.extent(1280)==(p?5120*p/100:1280));
        CHECK(y.extent(720)==(p?1440*p/100:720));
    }
    for(const auto text:{"", "off", "Original", "-25", "+25", "24", "301", "325", "75%", " 75", "4294967296"}) {
        bool valid=true;CHECK(resolution_percent(text,valid)==0 && !valid);
    }
    CHECK(output_scale(16384,300,1280).extent(1280)==16384);
    CHECK(output_scale(16384,300,720).extent(720)==16384);
    CHECK(output_scale(1920,100,1280)==Scale(3,2));
    CHECK(output_scale(1080,100,720)==Scale(3,2));
    CHECK(Scale(3,2).span(1,2)==3 && Scale(3,2).position(-1)==-2);
    bool rejected=false;try{Scale invalid(0);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
