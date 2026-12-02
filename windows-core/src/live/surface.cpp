// SPDX-License-Identifier: GPL-3.0-or-later
#include "surface.h"
#include "state.h"

namespace core::live {
SurfaceKey surface_key(std::span<const std::byte> h,bool depth) {
    require(h.size()==48,"live surface header extent");
    const auto p=be_word(h,24),f=be_word(h,28),extent=be_word(h,36),mode=(p>>16)&3;
    SurfaceKey k{f&4095,be_word(h,44),p&16383,(f>>16)&15,((extent>>18)&16383)+1,((extent>>3)&32767)+1,
        mode<3?1u<<mode:0,be_word(h,40),uint32_t(depth),int32_t((f>>20)&63)};
    if(k.exponent&32)k.exponent-=64;
    // Bit 31 owns an allocation; caller-placed surfaces from 824F3FC0 have only 0x00100004.
    // shortcut: texture-backed headers (bit 30) are skipped, decode their parent view when observed.
    require((be_word(h,0)&0x4000000Fu)==4u && k.pitch && k.width<=16384 && k.height<=16384 &&
        k.length && k.length%edram_tile_bytes==0 && uint64_t(k.base)*edram_tile_bytes+k.length<=uint64_t(edram_tiles)*edram_tile_bytes,"invalid EDRAM surface span/header");
    require(depth?((k.guest_format&63)==22 || (k.guest_format&63)==23) && k.format<=1:
        (k.guest_format&63)!=22 && (k.guest_format&63)!=23 &&
        (k.format<=7 || k.format==10 || k.format==12 || k.format==14 || k.format==15),"surface aspect/format mismatch");
    return k;
}
DXGI_FORMAT surface_format(const SurfaceKey& k) {
    if(k.depth)return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    switch(k.format) {
    case 0:case 1:return DXGI_FORMAT_B8G8R8A8_UNORM;
    case 2:case 10:return DXGI_FORMAT_R10G10B10A2_UNORM;
    case 4:case 6:return DXGI_FORMAT_R16G16_FLOAT;
    case 3:case 5:case 7:case 12:return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case 14:return DXGI_FORMAT_R32_FLOAT;
    case 15:return DXGI_FORMAT_R32G32_FLOAT;
    default:throw std::runtime_error("unsupported EDRAM render format");
    }
}
uint32_t msaa_supported(ID3D12Device* device) {
    const auto usable=[&](DXGI_FORMAT format,UINT needed) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support))) && (support.Support1&needed)==needed;
    };
    // Colour resolves with the fixed function; depth has none, so its copy pass loads the two planes.
    constexpr DXGI_FORMAT colors[]={DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R32G32_FLOAT};
    for(const auto format:colors)if(!usable(format,D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET|D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RESOLVE))return 0;
    if(!usable(DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD) || !usable(DXGI_FORMAT_X32_TYPELESS_G8X24_UINT,D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD))return 0;
    const auto at_level=[&](DXGI_FORMAT format,UINT level) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{format,level};
        return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&levels,sizeof(levels))) && levels.NumQualityLevels;
    };
    uint32_t supported=0;
    for(const UINT level:{2u,4u,8u}) {
        bool all=at_level(DXGI_FORMAT_D32_FLOAT_S8X24_UINT,level);
        for(const auto format:colors)all=all && at_level(format,level);
        if(all)supported|=level;
    }
    return supported;
}
bool same_surface_storage(SurfaceKey a,SurfaceKey b) {
    a.guest_format=b.guest_format=0;a.exponent=b.exponent=0;return a==b;
}
uint32_t surface_pitch_tiles(const SurfaceKey& k) {
    return ((k.pitch*(k.samples==4?2:1)+79)/80)*(!k.depth && (k.format==5 || k.format==7 || k.format==15)?2:1);
}
Rect intersect(Rect a,Rect b) {
    return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
}
float depth24_float(uint32_t bits) {
    bits&=0xFFFFFF;const auto exponent=bits>>20,mantissa=bits&0xFFFFF;
    return exponent?std::ldexp(1.0f+float(mantissa)/1048576.0f,int(exponent)-15):std::ldexp(float(mantissa),-34);
}
uint32_t float_depth24(float value) {
    if(!(value>0))return 0;
    if(value>=2)return 0xFFFFFF;
    if(value<std::ldexp(1.0f,-14))return uint32_t(std::nearbyint(std::ldexp(double(value),34)));
    const auto bits=std::bit_cast<uint32_t>(value);const auto shifted=bits-0x38000000u;
    return std::min(0xFFFFFFu,(shifted+3+((shifted>>3)&1))>>3);
}
DXGI_FORMAT resolve_format(uint32_t f) {
    switch(f) {
    case 4:return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case 6:return DXGI_FORMAT_R8G8B8A8_UNORM;
    case 22:case 23:return DXGI_FORMAT_R32_FLOAT;
    case 27:case 30:return DXGI_FORMAT_R16_FLOAT;
    case 28:case 31:return DXGI_FORMAT_R16G16_FLOAT;
    case 29:case 32:return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default:return DXGI_FORMAT_UNKNOWN;
    }
}
uint32_t format_mapping(uint32_t f,uint32_t swizzle) {
    uint32_t mapped=0;
    for(unsigned i=0;i<4;++i) {
        auto c=(swizzle>>(3*i))&7;
        if(c<4) {
            if(f==2 || f==22 || f==23 || f==27 || f==30 || f==36)c=0;
            else if(f==4){c=std::min(c,2u);if(c!=1)c=2-c;}
            else if(f==12)c=std::min(c,2u);
            else if(f==28 || f==31)c=std::min(c,1u);
        }
        mapped|=c<<(3*i);
    }
    return texture_mapping(mapped);
}
std::vector<std::byte> texture_guest(std::span<const std::byte> pixels,const TextureLayout& l,uint32_t endian,
    Scale sx,Scale sy,std::span<const std::byte> previous,std::span<const std::byte> stencil) {
    require(previous.size()==l.guest_bytes && l.block_edge==1,"readback guest layout");
    sx=sx.fitted(l.width);sy=sy.fitted(l.height);const auto width=sx.extent(l.width),height=sy.extent(l.height);
    const auto host_bytes=l.guest_format==4?16u:l.format==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:l.format==DXGI_FORMAT_R16_FLOAT?2u:
        l.format==DXGI_FORMAT_R16G16_FLOAT?4u:4u;
    require(pixels.size()==uint64_t(width)*height*host_bytes,"readback host extent");
    require(stencil.empty() || stencil.size()==uint64_t(width)*height,"readback stencil extent");
    std::vector<std::byte> out(previous.begin(),previous.end());texture_endian(out,endian);
    for(uint32_t y=0;y<l.height;++y)for(uint32_t x=0;x<l.width;++x) {
        const auto pixel=size_t(sy.sample(y,l.height))*width+sx.sample(x,l.width);
        const auto from=pixels.data()+pixel*host_bytes;
        const auto at=l.tiled?tiled_offset(x+l.origin_x,y+l.origin_y,l.pitch_blocks,l.block_bytes):
            ((y+l.origin_y)*l.pitch_blocks+x+l.origin_x)*l.block_bytes;
        auto* to=out.data()+at;
        if(l.guest_format==4) {
            const auto q=[&](unsigned i,unsigned limit){float f;std::memcpy(&f,from+i*4,4);return uint32_t(std::floor(std::clamp(f,0.0f,1.0f)*limit+0.5f));};
            const uint16_t packed=uint16_t(q(2,31)|(q(1,63)<<5)|(q(0,31)<<11));std::memcpy(to,&packed,2);
        } else if(l.guest_format==22 || l.guest_format==23) {
            float f;std::memcpy(&f,from,4);
            const auto d=l.guest_format==23?float_depth24(f):uint32_t(std::nearbyint(std::clamp(double(f),0.0,1.0)*16777215));
            if(!stencil.empty())to[0]=stencil[pixel];
            to[1]=std::byte(d);to[2]=std::byte(d>>8);to[3]=std::byte(d>>16);
        } else {require(l.block_bytes==host_bytes,"unsupported readback conversion");std::memcpy(to,from,host_bytes);}
    }
    texture_endian(out,endian);return out;
}
}
