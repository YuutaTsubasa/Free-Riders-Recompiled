// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <cstring>
#include <cmath>
#include <span>
#include <stdexcept>
#include <vector>
#include <utility>
#include <type_traits>
#include <future>
#include <string_view>
#include "../shaders/container.h"

namespace core::live {
inline void require(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
enum Debug : uint32_t { white_ps=1, no_depth=2, no_blend=4, no_alpha_test=8, stages=16, draw_color=32, white_tex=64, white_reasons=128 };
inline uint32_t debug_flags(std::string_view value) {
    uint32_t flags=0;
    while(!value.empty()) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        if(name=="white_ps")flags|=white_ps;
        else if(name=="no_depth")flags|=no_depth;
        else if(name=="no_blend")flags|=no_blend;
        else if(name=="no_alpha_test")flags|=no_alpha_test;
        else if(name=="stages")flags|=stages;
        else if(name=="draw_color")flags|=draw_color;
        else if(name=="white_tex")flags|=white_tex;
        else if(name=="white_reasons")flags|=white_reasons;
        else throw std::runtime_error("CORE_LIVE_DEBUG requires white_ps,no_depth,no_blend,no_alpha_test,stages,draw_color,white_tex,white_reasons");
        if(comma==value.npos)break;
        value.remove_prefix(comma+1);require(!value.empty(),"empty CORE_LIVE_DEBUG switch");
    }
    return flags;
}
inline uint32_t shader_booleans(uint32_t bits,bool pixel) {return (bits&65535u)<<(pixel?16:0);}
inline uint32_t alpha_function(uint32_t control,uint32_t debug=0) {
    return (control&8) && !(debug&no_alpha_test)?control&7:7;
}
template<class T> bool ready(const std::shared_future<T>& value) {
    return value.valid() && value.wait_for(std::chrono::seconds(0))==std::future_status::ready;
}
inline uint32_t be_word(std::span<const std::byte> bytes,size_t at) {
    require(at<=bytes.size() && bytes.size()-at>=4,"live BE word range");
    uint32_t n;std::memcpy(&n,bytes.data()+at,4);return __builtin_bswap32(n);
}
inline sfr::shaders::PlannedVertexFetch resolved_vertex_fetch(sfr::shaders::PlannedVertexFetch f,std::span<const std::byte> elements,std::span<const std::byte> shadow) {
    if(f.format)return f;
    if(elements.size()%12)return f;
    for(size_t at=0;at<elements.size();at+=12)if(uint8_t(elements[at+9])==f.usage && uint8_t(elements[at+10])==f.usage_index) {
        const auto stream=(uint32_t(elements[at])<<8)|uint32_t(elements[at+1]);
        const auto offset=(uint32_t(elements[at+2])<<8)|uint32_t(elements[at+3]);
        sfr::shaders::FetchConstants d;
        if(stream>=16 || 12704+stream>=shadow.size() || offset%4 || !sfr::shaders::declaration_format(d,be_word(elements,at+4)))return f;
        f.format=d.format;f.offset_words=offset/4;f.stride_words=uint8_t(shadow[12704+stream]);return f;
    }
    return f;
}
inline bool vertex_index_bound(const sfr::shaders::PlannedVertexFetch& f,std::span<const std::byte> shadow,uint64_t hi) {
    if(hi>f.index_limit)return false;
    if(f.divisor_constant==UINT32_MAX)return true;
    if(f.divisor_constant>=1024 || shadow.size()<1920+4*f.divisor_constant+4)return false;
    const auto divisor=std::bit_cast<float>(be_word(shadow,1920+4*f.divisor_constant));
    // Keep the quotient below 0.5, far from truncation's 1.0 boundary even with reciprocal rounding.
    return std::isfinite(divisor) && double(divisor)>=2.0*(double(hi)+1.0);
}
inline uint32_t physical_offset(uint32_t address) {
    const uint64_t n=address>=0xE0000000u?uint64_t(address)-0xDFFFF000ull:address&0x1FFFFFFFu;
    require(n<(512u<<20),"live physical offset outside arena");return uint32_t(n);
}
inline void swap_endian(std::span<std::byte> bytes,uint32_t width) {
    require((width==2 || width==4) && bytes.size()%width==0,"live endian extent");
    for(size_t i=0;i<bytes.size();i+=width)std::reverse(bytes.begin()+i,bytes.begin()+i+width);
}
inline std::array<int32_t,4> unpack_loop(uint32_t value) {
    return {int8_t(value),int8_t(value>>8),int8_t(value>>16),int8_t(value>>24)};
}
inline std::pair<int32_t,float> depth_bias(uint32_t raster,uint32_t topology,const std::array<float,4>& values,float scale) {
    int face=-1;
    if(topology==1 || topology==2 || topology==4){if(raster&0x2000)face=0;}
    else {
        if((raster&0x800) && !(raster&1))face=0;
        if((raster&0x1000) && !(raster&2) && (face<0 || (values[0]==0 && values[1]==0)))face=2;
    }
    if(face<0)return {};
    const float offset=values[face+1],slope=values[face];
    if(!std::isfinite(offset) || !std::isfinite(slope))return {};
    // D24FS8 separation rounded up in 20-bit layers, then converted to float32 ULPs.
    const auto layers=std::min(std::ceil(std::abs(double(offset))*2097152.0),double(INT32_MAX/8));
    return {int32_t(layers*8)*(offset<0?-1:1),slope*(float(scale)/16.0f)};
}
// Named uint32 fields only: no padding, pointers or dynamic stencil reference in the hash.
struct PipelineKey {
    uint64_t vs{},ps{};
    uint32_t vs_options=1,ps_options=1,topology{},strip_cut{},depth{},stencil_masks{};
    std::array<uint32_t,4> blend{},formats{},write_mask{};
    uint32_t raster{},depth_format{},samples=1;
    std::array<uint32_t,4> bias{};
    uint32_t blend_flags{}; // bit 0: A2C; bits 4..7: RT blend enables.
    bool operator==(const PipelineKey&) const = default;
    void debug_override(uint32_t flags) {
        if(flags&no_depth){depth=0;bias={};}
        if(flags&no_blend){blend_flags=0;blend={};}
    }
    void sanitize() {
        if(!depth_format)depth=0;
        if(!(depth&2)){depth&=~0x76u;bias={};}
        if(!(depth&1)){depth&=0x76u;stencil_masks=0;}
        else {depth&=~8u;if(!(depth&0x80))depth&=0x000FFFFFu;}
        raster&=0x3FFFu;blend_flags&=0xF1u;
        for(size_t i=0;i<4;++i) {
            write_mask[i]&=15;
            if(!formats[i] || !write_mask[i]){formats[i]=blend[i]=write_mask[i]=0;blend_flags&=~(16u<<i);}
            else {blend[i]&=~0xE000E000u;if(blend[i]==0x10001){blend[i]=0;blend_flags&=~(16u<<i);}if(!(blend_flags&(16u<<i)))blend[i]=0;}
        }
        if(topology!=2 && topology!=3)strip_cut=0;
        if((bias[0]&0x7FFFFFFFu)==0)bias[0]=0; // Canonicalize the slope float, not the integer offset.
    }
};
static_assert(sizeof(PipelineKey)==120 && std::has_unique_object_representations_v<PipelineKey>);
struct ArenaRetirement {
    struct Range {uint32_t first,length;uint64_t fence;};
    std::vector<Range> ranges;
    void retire(uint64_t completed) {std::erase_if(ranges,[&](auto r){return r.fence<=completed;});}
    uint64_t conflict(uint32_t first,uint32_t length,uint64_t before=UINT64_MAX) const {
        uint64_t result=0;
        for(auto r:ranges)if(r.fence<before && uint64_t(first)+length>r.first && uint64_t(r.first)+r.length>first)result=std::max(result,r.fence);
        return result;
    }
    void reference(uint32_t first,uint32_t length,uint64_t fence) {
        require(uint64_t(first)+length<=512u<<20,"arena reference overflow");
        if(!length)return;
        if(!ranges.empty()) {
            auto& r=ranges.back();
            if(r.fence==fence && first<=uint64_t(r.first)+r.length && r.first<=uint64_t(first)+length) {
                auto end=std::max(uint64_t(r.first)+r.length,uint64_t(first)+length);
                r.first=std::min(r.first,first);r.length=uint32_t(end-r.first);return;
            }
        }
        ranges.push_back({first,length,fence});
    }
};
inline std::vector<uint32_t> convert_topology(uint32_t primitive,std::span<const uint32_t> input) {
    std::vector<uint32_t> out;
    if(primitive==5)for(size_t i=1;i+1<input.size();++i)out.insert(out.end(),{input[0],input[i],input[i+1]});
    else if(primitive==13)for(size_t i=0;i+3<input.size();i+=4)out.insert(out.end(),{input[i],input[i+1],input[i+2],input[i],input[i+2],input[i+3]});
    else throw std::runtime_error("topology has no index conversion");
    return out;
}
inline bool flip_viewport(float& min_depth,float& max_depth,bool supported) {
    require(std::isfinite(min_depth) && std::isfinite(max_depth) && min_depth>=0 && min_depth<=1 && max_depth>=0 && max_depth<=1,"invalid live viewport depth");
    if(!supported && min_depth>max_depth){std::swap(min_depth,max_depth);return true;}return false;
}
}
