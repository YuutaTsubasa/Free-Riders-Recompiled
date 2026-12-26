// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/display_info.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>
#include <vector>

using namespace core::live;
using Bytes=std::vector<uint8_t>;
static int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);++failures;}}while(0)
static void checksum(Bytes& e,size_t at=0) {
    unsigned sum=0;for(size_t i=at;i<at+127;++i)sum+=e[i];e[at+127]=uint8_t(0-sum);
}
static Bytes base() {
    Bytes e(128);std::fill(e.begin()+1,e.begin()+7,255);e[18]=1;e[19]=4;e[24]=1;checksum(e);return e;
}
static void limits(Bytes& e,uint8_t min,uint8_t max,uint8_t flags=0,size_t at=54) {
    e[at+3]=0xfd;e[at+4]=flags;e[at+5]=min;e[at+6]=max;e[at+10]=1;checksum(e);
}
static Bytes amd(uint8_t min=48,uint8_t max=144) {return {0x1a,0,0,1,1,min,max,0};}
static Bytes hf(unsigned min=40,unsigned max=120) {return {0xd8,0x5d,0xc4,1,120,0,0,0,uint8_t(min|((max>>8)<<6)),uint8_t(max)};}
static Bytes cta(std::initializer_list<Bytes> blocks) {
    Bytes e(128);e[0]=2;e[1]=3;size_t at=4;
    for(const auto& b:blocks){e[at++]=uint8_t(0x60|b.size());std::copy(b.begin(),b.end(),e.begin()+at);at+=b.size();}
    e[2]=uint8_t(at);checksum(e);return e;
}
static void append(Bytes& e,const Bytes& extension) {
    e.insert(e.end(),extension.begin(),extension.end());e[126]=uint8_t(e.size()/128-1);checksum(e);
}
static void expect(const Bytes& e,double min,double max) {
    const auto r=parse_edid_range(e);CHECK(r && r->min_hz==min && r->max_hz==max);
}
static void sources_and_order() {
    auto e=base();limits(e,48,165);expect(e,48,165);
    for(size_t at:{72u,90u,108u}){auto later=base();limits(later,48,165,0,at);expect(later,48,165);}
    e=base();append(e,cta({amd()}));expect(e,48,144);
    auto v2=amd();v2[3]=2;v2.resize(13);e=base();append(e,cta({v2}));expect(e,48,144);
    auto v3=v2;v3[3]=3;v3.resize(15);v3[13]=0x58;v3[14]=2;
    e=base();append(e,cta({v3}));expect(e,48,600);
    v3.resize(21);v3[20]=1;e=base();append(e,cta({v3}));expect(e,48,1624);
    e=base();append(e,cta({hf()}));expect(e,40,120);
    for(unsigned high=1;high<=3;++high){e=base();append(e,cta({hf(48,(high<<8)|88)}));expect(e,48,(high<<8)|88);}
    e=base();limits(e,30,240);append(e,cta({hf(),amd()}));expect(e,48,144);
    e=base();limits(e,30,240);append(e,cta({amd(),hf()}));expect(e,48,144);
    e=base();limits(e,30,240);append(e,cta({hf()}));append(e,cta({amd()}));expect(e,48,144);
    e=base();limits(e,30,240);append(e,cta({amd()}));append(e,cta({hf()}));expect(e,48,144);
    e=base();limits(e,30,240);append(e,cta({hf()}));expect(e,40,120);
    e=base();limits(e,30,240);append(e,cta({amd(0,144),hf()}));expect(e,40,120);
    e=base();limits(e,30,240);append(e,cta({amd(144,48),hf(0,120)}));expect(e,30,240);
}
static void rejected_and_offsets() {
    auto e=base();limits(e,56,76);CHECK(!parse_edid_range(e));
    limits(e,56,75);CHECK(!parse_edid_range(e));limits(e,56,77);expect(e,56,77);
    limits(e,48,165);e[24]=0;checksum(e);CHECK(!parse_edid_range(e));
    append(e,cta({hf()}));expect(e,40,120); // Continuous-frequency gate only applies to the base descriptor.
    for(auto pair:{std::pair{0,144},std::pair{144,144},std::pair{144,48}}) {
        e=base();limits(e,uint8_t(pair.first),uint8_t(pair.second));CHECK(!parse_edid_range(e));
        e=base();append(e,cta({amd(uint8_t(pair.first),uint8_t(pair.second))}));CHECK(!parse_edid_range(e));
    }
    for(auto pair:{std::pair{0,120},std::pair{40,0},std::pair{40,40},std::pair{40,39}}) {
        e=base();append(e,cta({hf(pair.first,pair.second)}));CHECK(!parse_edid_range(e));
    }
    e=base();limits(e,45,105,3);expect(e,300,360);
    limits(e,240,105,2);expect(e,240,360);
    limits(e,0,45,3);expect(e,255,300);
    limits(e,45,105,1);CHECK(!parse_edid_range(e));
    limits(e,45,105,12);expect(e,45,105); // Horizontal offset flags must not change the vertical range.
    limits(e,45,105,3);e[19]=3;checksum(e);expect(e,45,105);
    e=base();limits(e,48,165);e[54]=1;checksum(e);CHECK(!parse_edid_range(e));
    e=base();limits(e,48,165);++e[20];CHECK(!parse_edid_range(e));
    e=base();limits(e,48,165);e[0]=1;checksum(e);CHECK(!parse_edid_range(e));
    e=base();append(e,cta({amd()}));++e[150];CHECK(!parse_edid_range(e));
    limits(e,30,240);expect(e,30,240); // A corrupt extension leaves the valid base usable.
    append(e,cta({hf()}));expect(e,40,120);
    e=base();append(e,cta({amd()}));++e[20];CHECK(!parse_edid_range(e));
    e=base();append(e,cta({amd()}));e[126]=0;checksum(e);CHECK(!parse_edid_range(e));
    for(unsigned size=0;size<8;++size){auto b=amd();b.resize(size);e=base();append(e,cta({b}));CHECK(!parse_edid_range(e));}
    for(unsigned version:{2u,3u})for(unsigned size=8;size<(version==2?13u:15u);++size) {
        auto b=amd();b[3]=uint8_t(version);b.resize(size);e=base();append(e,cta({b}));CHECK(!parse_edid_range(e));
    }
    for(unsigned size=0;size<10;++size){auto b=hf();b.resize(size);e=base();append(e,cta({b}));CHECK(!parse_edid_range(e));}
    auto b=amd();b[3]=0;e=base();append(e,cta({b}));CHECK(!parse_edid_range(e));
}
static void malformed_and_truncated() {
    for(unsigned end=0;end<=255;++end) {
        auto e=base();auto ext=cta({amd()});ext[2]=uint8_t(end);checksum(ext);append(e,ext);
        const auto r=parse_edid_range(e);
        if(end<13 || end>127)CHECK(!r);else CHECK(r && r->min_hz==48 && r->max_hz==144);
    }
    auto e=base();auto ext=cta({amd()});ext[4]=0x7f;checksum(ext);append(e,ext);CHECK(!parse_edid_range(e));
    limits(e,30,240);expect(e,30,240);
    e=base();ext=cta({amd()});ext[0]=0x70;checksum(ext);append(e,ext);CHECK(!parse_edid_range(e));
    e=base();ext=cta({amd()});ext[1]=2;checksum(ext);append(e,ext);CHECK(!parse_edid_range(e));
    for(unsigned kind=0;kind<3;++kind) {
        auto full=base();if(kind==2)limits(full,30,240);append(full,cta({kind==1?hf():amd()}));
        for(size_t n=0;n<=256;++n) {
            // Own an allocation of exactly the truncated length so ASan can detect reads beyond it.
            const Bytes short_edid(full.begin(),full.begin()+n);const auto r=parse_edid_range(short_edid);
            if(n<128 || (n<256 && kind!=2))CHECK(!r);
            else if(n<256)CHECK(r && r->min_hz==30 && r->max_hz==240);
            else CHECK(r && r->min_hz==(kind==1?40:48) && r->max_hz==(kind==1?120:144));
        }
    }
    // Exercise every header/length byte value at every position with valid outer checksums.
    e=base();append(e,cta({hf(),amd()}));
    for(size_t at=0;at<e.size();++at)for(unsigned value=0;value<=255;++value) {
        auto changed=e;changed[at]=uint8_t(value);checksum(changed);checksum(changed,128);
        const auto r=parse_edid_range(changed);CHECK(!r || (r->min_hz>0 && r->max_hz>r->min_hz));
    }
}
static void smoke() {
    const auto d=query_display(nullptr);
    std::printf("query_display(nullptr): refresh=%u/%u (%.9f Hz), vrr=",d.refresh_numerator,d.refresh_denominator,d.refresh_hz());
    if(d.vrr)std::printf("%.0f..%.0f Hz\n",d.vrr->min_hz,d.vrr->max_hz);else std::puts("empty");
    const auto v=query_vblank();
    if(v)std::printf("query_vblank(): period_seconds=%.9f, last_seconds=%.9f\n",v->period_seconds,v->last_seconds);else std::puts("query_vblank(): empty");
    const auto start=std::chrono::steady_clock::now();unsigned available=0;
    for(unsigned i=0;i<1000;++i)if(query_vblank())++available;
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    std::printf("query_vblank: 1000 calls, %.3f us total, %.3f us/call, %u available\n",elapsed,elapsed/1000,available);
}
int main() {
    sources_and_order();rejected_and_offsets();malformed_and_truncated();smoke();
    if(failures){std::fprintf(stderr,"live_display_info_test: %d failure(s)\n",failures);return 1;}
    std::puts("live_display_info_test: ok");return 0;
}
