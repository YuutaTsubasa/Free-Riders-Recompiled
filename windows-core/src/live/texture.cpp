// SPDX-License-Identifier: GPL-3.0-or-later
#include "texture.h"
#include "state.h"
#include "surface.h"
#include "l4d.h"
#include <bit>
#include <tmmintrin.h>

namespace core::live {
namespace {
bool texture_signs_supported(const TextureFetch& f) {
    // Half/EXPAND already carry a sign bit; biased and PWL modes still need conversion.
    return !f.signs || (f.format>=27 && f.format<=32 && !(f.signs&0xAA));
}
}
TextureFetch texture_fetch(const FetchWords& w) {
    TextureFetch f;
    f.type=w[0]&3;f.signs=(w[0]>>2)&255;f.pitch=((w[0]>>22)&511)*32;f.tiled=(w[0]>>31)!=0;
    f.format=w[1]&63;f.endian=(w[1]>>6)&3;f.base=w[1]&0x1FFFF000;f.stacked=(w[1]&1024)!=0;
    f.swizzle=(w[3]>>1)&4095;f.integer=(w[3]&1)!=0;f.exponent=int32_t((w[3]>>13)&63);if(f.exponent&32)f.exponent-=64;
    f.min_mip=(w[4]>>2)&15;f.max_mip=(w[4]>>6)&15;
    f.dimension=(w[5]>>9)&3;f.packed=(w[5]&2048)!=0;f.mip=w[5]&0x1FFFF000;
    if(f.dimension==0){f.width=(w[2]&0xFFFFFF)+1;f.height=f.depth=1;}
    else if(f.dimension==2){f.width=(w[2]&2047)+1;f.height=((w[2]>>11)&2047)+1;f.depth=(w[2]>>22)+1;}
    else {f.width=(w[2]&8191)+1;f.height=((w[2]>>13)&8191)+1;f.depth=(w[2]>>26)+1;}
    return f;
}
TextureFetch resolve_fetch(FetchWords words) {
    words[1]=(words[1]&4095)|physical_offset(words[1]&~4095u);
    if(words[5]&~4095u)words[5]=(words[5]&4095)|physical_offset(words[5]&~4095u);
    return texture_fetch(words);
}
bool resolve_texture_matches(const TextureFetch& destination,const TextureFetch& fetch) {
    const auto copy_format=[](uint32_t format){return format>=27 && format<=29?format+3:format;};
    if(destination.base!=fetch.base || resolve_format(destination.format)==DXGI_FORMAT_UNKNOWN ||
        copy_format(destination.format)!=copy_format(fetch.format) || !texture_signs_supported(fetch))return false;
    const auto origin=[](const TextureFetch& f)->std::pair<uint32_t,uint32_t> {
        if(!f.packed || std::min(f.width,f.height)>16)return {};
        return std::bit_width(f.width-1)>std::bit_width(f.height-1)?std::pair{0u,16u}:std::pair{16u,0u};
    };
    const auto pitch=[&](const TextureFetch& f) {
        const auto format=copy_format(f.format),bytes=format==4 || format==30?2u:format==32?8u:4u;
        const auto pixels=std::max(f.pitch,f.width+origin(f).first);
        return f.tiled?(pixels+31)&~31u:((pixels*bytes+255)&~255u)/bytes;
    };
    return destination.width==fetch.width && destination.height==fetch.height && destination.depth==fetch.depth &&
        destination.dimension==fetch.dimension && destination.stacked==fetch.stacked &&
        pitch(destination)==pitch(fetch) && origin(destination)==origin(fetch) &&
        destination.tiled==fetch.tiled && destination.endian==fetch.endian;
}
uint32_t tiled_offset(uint32_t x,uint32_t y,uint32_t pitch,uint32_t bytes) {
    require(bytes && std::has_single_bit(bytes) && bytes<=16,"invalid texture block size");
    const uint32_t shift=std::countr_zero(bytes);
    const uint32_t macro=((x/32)+(y/32)*((pitch+31)/32))<<(shift+7);
    const uint32_t micro=((x&7)+((y&6)*4))<<shift;
    const uint32_t inner=macro+((micro&~15u)*2)+(micro&15)+((y&8)<<(shift+3))+((y&1)*16);
    return ((inner&~511u)*8+(inner&448)*4+(inner&63)+(y&16)*128+((((y&8)/4+x/8)&3)*64));
}
namespace {
// The address permutation is additive across macro, x-micro and y-micro bits.
uint32_t bank_address(uint32_t inner) {return (inner&~511u)*8+(inner&448)*4+(inner&63);}
uint32_t micro_bits(uint32_t value,uint32_t shift) {value<<=shift;return (value&~15u)*2+(value&15);}
template<class Score> uint32_t permuted_max(uint32_t lo,uint32_t hi,Score score) {
    auto result=score(hi);
    // Every interval prefix ends at hi or just below one of its five set bits.
    for(unsigned bit=0;bit<5;++bit)if(hi&(1u<<bit)) {
        const auto candidate=(hi&~((2u<<bit)-1))|((1u<<bit)-1);
        if(candidate>=lo)result=std::max(result,score(candidate));
    }
    return result;
}
struct TileSpan {uint32_t tile{},lo=1,hi{};};
std::array<TileSpan,3> tile_spans(uint32_t first,uint32_t count) {
    const auto last=first+count-1,a=first/32,b=last/32;
    if(a==b)return {TileSpan{a,first&31,last&31}};
    std::array<TileSpan,3> spans{TileSpan{a,first&31,31},TileSpan{b,0,last&31}};
    if(b>a+1)spans[2]={b-1,0,31};
    return spans;
}
uint64_t tiled_extent(const TextureLayout& l,uint32_t blocks) {
    const auto shift=std::countr_zero(l.block_bytes);uint32_t result=0;
    const auto xs=tile_spans(l.origin_x,blocks),ys=tile_spans(l.origin_y,l.rows);
    for(auto x:xs)for(auto y:ys) {
        if(x.lo>x.hi || y.lo>y.hi)continue;
        const auto macro=bank_address((x.tile+y.tile*(l.pitch_blocks/32))<<(shift+7));
        for(uint32_t bank=y.lo/8;bank<=y.hi/8;++bank) {
            const auto ylo=std::max(y.lo,bank*8),yhi=std::min(y.hi,bank*8+7);
            const auto across=permuted_max(x.lo,x.hi,[&](uint32_t n) {
                return bank_address(micro_bits(n&7,shift))+(((n/8)^((bank&1)*2))*64);
            });
            const auto down=permuted_max(ylo,yhi,[&](uint32_t n) {
                return bank_address(micro_bits((n&6)*4,shift)+((n&8)<<(shift+3))+(n&1)*16)+(n&16)*128;
            });
            result=std::max(result,macro+across+down);
        }
    }
    return uint64_t(result)+l.block_bytes;
}
std::optional<TextureLayout> level_layout(TextureFetch f,uint32_t level,const char** reason) {
    if(reason)*reason=nullptr;
    const auto rejected=[&](const char* why)->std::optional<TextureLayout>{if(reason)*reason=why;return {};};
    const bool floating=f.format==23 || (f.format>=27 && f.format<=32);
    if(f.dimension!=1 || f.stacked || f.depth!=1)return rejected("dimension");
    if(!f.width || !f.height || f.width>8192 || f.height>8192)return rejected("extent");
    if(f.integer && !floating)return rejected("num_format");
    if(!texture_signs_supported(f))return rejected("signs");
    const uint32_t width_log=std::bit_width(f.width-1),height_log=std::bit_width(f.height-1);
    const auto tail=f.packed?std::max(std::min(width_log,height_log),4u)-4:32u;
    const auto stored_level=std::min(level,tail);
    const bool decode_bc=(f.width&3) || (f.height&3);
    if(level) {
        f.pitch=tail==0?std::max(f.pitch,f.width+(width_log>height_log?0u:16u)):std::max(std::bit_ceil(f.width)>>stored_level,1u);
        f.width=std::max(f.width>>level,1u);f.height=std::max(f.height>>level,1u);
    }
    // Fetch exponent scaling belongs to sampling, not the byte layout.
    TextureLayout l{};l.width=f.width;l.height=f.height;l.block_edge=1;l.tiled=f.tiled;l.guest_format=f.format;
    switch(f.format) {
    case 2:l.format=DXGI_FORMAT_R8_UNORM;l.block_bytes=1;break;
    case 4:l.format=DXGI_FORMAT_R32G32B32A32_FLOAT;l.block_bytes=2;break;
    case 6:l.format=DXGI_FORMAT_R8G8B8A8_UNORM;l.block_bytes=4;break;
    case 12:l.format=DXGI_FORMAT_R8G8B8A8_UNORM;l.block_bytes=2;break;
    case 15:l.format=DXGI_FORMAT_R8G8B8A8_UNORM;l.block_bytes=2;l.expand_rgba4=true;break;
    case 18:l.format=DXGI_FORMAT_BC1_UNORM;l.block_edge=4;l.block_bytes=8;break;
    case 19:l.format=DXGI_FORMAT_BC2_UNORM;l.block_edge=4;l.block_bytes=16;break;
    case 20:l.format=DXGI_FORMAT_BC3_UNORM;l.block_edge=4;l.block_bytes=16;break;
    case 22:case 23:l.format=DXGI_FORMAT_R32_FLOAT;l.block_bytes=4;break;
    case 27:case 30:l.format=DXGI_FORMAT_R16_FLOAT;l.block_bytes=2;break;
    case 28:case 31:l.format=DXGI_FORMAT_R16G16_FLOAT;l.block_bytes=4;break;
    case 29:case 32:l.format=DXGI_FORMAT_R16G16B16A16_FLOAT;l.block_bytes=8;break;
    default:return rejected("format");
    }
    for(unsigned i=0;i<4;++i)if(((f.swizzle>>(3*i))&7)>5)return rejected("swizzle");
    if(f.format==12 && (f.width&1))return rejected("packed_pair_width"); // A packed pair supplies the chroma for both pixels.
    if(level>=tail) {
        const auto packed_level=level-tail;
        if(packed_level<3) {
            if(width_log>height_log)l.origin_y=(16u>>packed_level)/l.block_edge;
            else l.origin_x=(16u>>packed_level)/l.block_edge;
        } else {
            if(width_log>height_log)l.origin_x=((1u<<(width_log-tail))>>(packed_level-2))/l.block_edge;
            else l.origin_y=((1u<<(height_log-tail))>>(packed_level-2))/l.block_edge;
        }
    }
    l.pitch_blocks=(std::max(f.pitch,f.width+l.origin_x*l.block_edge)+l.block_edge-1)/l.block_edge;
    l.rows=(f.height+l.block_edge-1)/l.block_edge;
    uint64_t size;
    if(f.tiled) {
        l.pitch_blocks=(l.pitch_blocks+31)&~31u;
        // Bank interleaving can place even a 32x32 R8 tile beyond its nominal area.
        if(l4d_config()&l4d_layout)size=tiled_extent(l,(f.width+l.block_edge-1)/l.block_edge);
        else {
            size=0;
            for(uint32_t y=l.origin_y;y<l.origin_y+l.rows;++y)
                for(uint32_t x=l.origin_x;x<l.origin_x+(f.width+l.block_edge-1)/l.block_edge;++x)
                    size=std::max(size,uint64_t(tiled_offset(x,y,l.pitch_blocks,l.block_bytes))+l.block_bytes);
        }
    } else {
        l.pitch_blocks=((l.pitch_blocks*l.block_bytes+255)&~255u)/l.block_bytes;
        if(level && tail!=0)l.pitch_blocks=(l.pitch_blocks+31)&~31u;
        size=(uint64_t(l.origin_y+l.rows-1)*l.pitch_blocks+l.origin_x+(f.width+l.block_edge-1)/l.block_edge)*l.block_bytes;
    }
    size=(size+3)&~uint64_t(3);
    if(!size || size>256u<<20 || (!level && uint64_t(f.base)+size>512u<<20))return rejected("address_extent");
    l.guest_bytes=uint32_t(size);
    l.decode_bc=l.block_edge==4 && decode_bc;
    if(l.decode_bc)l.format=DXGI_FORMAT_R8G8B8A8_UNORM;
    return l;
}
}
std::optional<TextureLayout> texture_layout(const TextureFetch& f,const char** reason) {return level_layout(f,0,reason);}
std::optional<std::vector<TextureMip>> texture_mips(const TextureFetch& f,const char** reason) {
    auto base=texture_layout(f,reason);if(!base)return {};
    const uint32_t shortest_log=std::min(std::bit_width(f.width-1),std::bit_width(f.height-1));
    const auto tail=f.packed?std::max(shortest_log,4u)-4:32u;
    // The inventory's level-zero packed tail, including its lower levels, lives at the base page.
    const auto mip_address=tail==0?f.base:f.mip;
    const auto last=mip_address?std::min(std::max(f.min_mip,f.max_mip),uint32_t(std::bit_width(std::max(f.width,f.height))-1)):0u;
    std::vector<TextureMip> levels{{{f.base,base->guest_bytes},*base}};
    uint64_t offset=0;
    for(uint32_t level=1;level<=last;++level) {
        auto l=level_layout(f,level,reason);if(!l)return {};
        const auto address=uint64_t(mip_address)+offset;
        if(address+l->guest_bytes>512u<<20){if(reason)*reason="address_extent";return {};}
        levels.push_back({{uint32_t(address),l->guest_bytes},*l});
        if(level<tail) {
            const auto padded_rows=((std::max(std::bit_ceil(f.height)>>level,1u)+l->block_edge-1)/l->block_edge+31)&~31u;
            offset+=(uint64_t(l->pitch_blocks)*padded_rows*l->block_bytes+4095)&~uint64_t(4095);
        }
    }
    return levels;
}
void texture_endian(std::span<std::byte> b,uint32_t mode) {
    require(mode<4 && b.size()%(mode==1?2:mode?4:1)==0,"texture endian extent");
    if(!mode)return;
    const unsigned width=mode==1?2:4,mask=mode==1?1:mode==2?3:2;
    for(size_t i=0;i<b.size();i+=width)for(unsigned j=0;j<width;++j)if(j<(j^mask))std::swap(b[i+j],b[i+(j^mask)]);
}
namespace {
void bc_block(const std::byte* bytes,uint32_t format,uint8_t out[16][4]) {
    const auto* b=reinterpret_cast<const uint8_t*>(bytes);const auto* color=b+(format==18?0:8);
    const uint32_t a=color[0]|(color[1]<<8),z=color[2]|(color[3]<<8);
    uint8_t p[4][4]{};
    for(unsigned i=0;i<2;++i){auto c=i?z:a;p[i][0]=uint8_t((c>>11)*255/31);p[i][1]=uint8_t(((c>>5)&63)*255/63);p[i][2]=uint8_t((c&31)*255/31);p[i][3]=255;}
    const bool four=format!=18 || a>z;
    for(unsigned c=0;c<3;++c){p[2][c]=uint8_t(four?(2*p[0][c]+p[1][c]+1)/3:(p[0][c]+p[1][c])/2);p[3][c]=uint8_t(four?(p[0][c]+2*p[1][c]+1)/3:0);}
    p[2][3]=255;p[3][3]=four?255:0;
    uint32_t indices;std::memcpy(&indices,color+4,4);
    for(unsigned i=0;i<16;++i)std::memcpy(out[i],p[(indices>>(2*i))&3],4);
    if(format==19)for(unsigned i=0;i<16;++i)out[i][3]=uint8_t(((b[i/2]>>(4*(i&1)))&15)*17);
    if(format==20){uint8_t alpha[8]={b[0],b[1]};
        if(b[0]>b[1])for(unsigned i=1;i<7;++i)alpha[i+1]=uint8_t(((7-i)*b[0]+i*b[1]+3)/7);
        else {for(unsigned i=1;i<5;++i)alpha[i+1]=uint8_t(((5-i)*b[0]+i*b[1]+2)/5);alpha[7]=255;}
        uint64_t bits=0;for(unsigned i=0;i<6;++i)bits|=uint64_t(b[i+2])<<(8*i);
        for(unsigned i=0;i<16;++i)out[i][3]=alpha[(bits>>(3*i))&7];}
}
}
std::vector<std::byte> texture_pixels(std::span<const std::byte> guest,const TextureLayout& l,uint32_t endian) {
    require(guest.size()==l.guest_bytes,"texture source extent");
    std::vector<std::byte> source(guest.begin(),guest.end());texture_endian(source,endian);
    const auto blocks=(l.width+l.block_edge-1)/l.block_edge;
    std::vector<std::byte> out(size_t(blocks)*l.rows*l.block_bytes);
    for(uint32_t y=0;y<l.rows;++y) {
        if(!l.tiled) {
            const size_t from=(size_t(y+l.origin_y)*l.pitch_blocks+l.origin_x)*l.block_bytes,size=size_t(blocks)*l.block_bytes;
            require(from+size<=source.size(),"texture row outside source");std::memcpy(out.data()+size_t(y)*size,source.data()+from,size);continue;
        }
        for(uint32_t x=0;x<blocks;++x) {
            const size_t from=tiled_offset(x+l.origin_x,y+l.origin_y,l.pitch_blocks,l.block_bytes);
            require(from+l.block_bytes<=source.size(),"texture tile outside source");
            std::memcpy(out.data()+(size_t(y)*blocks+x)*l.block_bytes,source.data()+from,l.block_bytes);
        }
    }
    if(l.expand_rgba4){std::vector<std::byte> expanded(size_t(l.width)*l.height*4);
        for(size_t i=0;i<out.size()/2;++i){auto p=uint32_t(out[i*2])|(uint32_t(out[i*2+1])<<8);for(unsigned c=0;c<4;++c)expanded[i*4+c]=std::byte(((p>>(4*c))&15)*17);}return expanded;}
    if(l.guest_format==4) {
        std::vector<std::byte> expanded(size_t(l.width)*l.height*16);
        for(size_t i=0;i<size_t(l.width)*l.height;++i) {
            const auto n=uint32_t(out[i*2])|(uint32_t(out[i*2+1])<<8);
            // Host 565 views use B5G6R5 order; Xenos stores R in the low five bits.
            const float pixel[]={float(n>>11)/31,float((n>>5)&63)/63,float(n&31)/31,float(n>>11)/31};
            std::memcpy(expanded.data()+i*16,pixel,16);
        }
        return expanded;
    }
    if(l.guest_format==12) {
        std::vector<std::byte> expanded(size_t(l.width)*l.height*4);
        for(size_t i=0;i<size_t(l.width)*l.height;++i) {
            auto* p=expanded.data()+i*4;
            // BGRG packed pairs share chroma; the guest movie shader does the YUV matrix.
            const auto* pair=out.data()+(i&~size_t(1))*2;
            p[0]=pair[2];p[1]=pair[(i&1)?3:1];p[2]=p[3]=pair[0];
        }
        return expanded;
    }
    if(l.guest_format==22 || l.guest_format==23) {
        for(size_t i=0;i<out.size();i+=4) {
            uint32_t n;std::memcpy(&n,out.data()+i,4);n>>=8;
            const float value=l.guest_format==23?depth24_float(n):float(double(n)/16777215.0);
            std::memcpy(out.data()+i,&value,4);
        }
    }
    if(l.decode_bc){std::vector<std::byte> expanded(size_t(l.width)*l.height*4);uint8_t decoded[16][4];
        for(uint32_t y=0;y<l.rows;++y)for(uint32_t x=0;x<blocks;++x){bc_block(out.data()+(size_t(y)*blocks+x)*l.block_bytes,l.guest_format,decoded);
            for(uint32_t by=0;by<4 && y*4+by<l.height;++by)for(uint32_t bx=0;bx<4 && x*4+bx<l.width;++bx)
                std::memcpy(expanded.data()+((size_t(y)*4+by)*l.width+x*4+bx)*4,decoded[by*4+bx],4);}return expanded;}
    return out;
}
uint32_t texture_row_bytes(const TextureLayout& l) {
    const auto bytes=l.guest_format==4?16u:l.expand_rgba4 || l.guest_format==12 || l.decode_bc?4u:l.block_bytes;
    return (l.decode_bc?l.width:(l.width+l.block_edge-1)/l.block_edge)*bytes;
}
void texture_decode(std::span<const std::byte> guest,const TextureLayout& l,uint32_t endian,
    std::span<std::byte> destination,uint32_t row_pitch,uint32_t first_row,uint32_t rows) {
    require(guest.size()==l.guest_bytes && endian<4 && guest.size()%(endian==1?2:endian?4:1)==0,"texture source extent");
    const auto blocks=(l.width+l.block_edge-1)/l.block_edge;
    const auto output_rows=l.decode_bc?l.height:l.rows;
    const auto row_bytes=texture_row_bytes(l);
    require(first_row<=output_rows && rows<=output_rows-first_row && row_pitch>=row_bytes &&
        (!rows || uint64_t(rows-1)*row_pitch+row_bytes<=destination.size()),"texture destination extent");
    require(l.guest_format!=12 || !(l.width&1),"texture packed pair width");
    if(!rows)return;
    const auto read=[&](uint32_t x,uint32_t y,std::byte* out) {
        const size_t from=l.tiled?tiled_offset(x+l.origin_x,y+l.origin_y,l.pitch_blocks,l.block_bytes):
            (size_t(y+l.origin_y)*l.pitch_blocks+x+l.origin_x)*l.block_bytes;
        require(from+l.block_bytes<=guest.size(),"texture block outside source");
        const auto mask=endian==1?1u:endian==2?3u:endian==3?2u:0u;
        if(l.block_bytes<4) {
            for(uint32_t b=0;b<l.block_bytes;++b){require(((from+b)^mask)<guest.size(),"texture endian outside source");out[b]=guest[(from+b)^mask];}
        } else if(l.block_bytes==16) {
            const auto shuffle=_mm_setr_epi8(char(0^mask),char(1^mask),char(2^mask),char(3^mask),char(4^mask),char(5^mask),char(6^mask),char(7^mask),
                char(8^mask),char(9^mask),char(10^mask),char(11^mask),char(12^mask),char(13^mask),char(14^mask),char(15^mask));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(guest.data()+from)),shuffle));
        } else for(uint32_t b=0;b<l.block_bytes;b+=4) {
            uint32_t word;std::memcpy(&word,guest.data()+from+b,4);
            if(endian==1)word=((word&0x00FF00FFu)<<8)|((word&0xFF00FF00u)>>8);
            else if(endian==2)word=__builtin_bswap32(word);
            else if(endian==3)word=(word<<16)|(word>>16);
            std::memcpy(out+b,&word,4);
        }
    };
    if(l.decode_bc) {
        for(uint32_t y=first_row/4;y<(first_row+rows+3)/4;++y)for(uint32_t x=0;x<blocks;++x) {
            std::byte block[16];uint8_t decoded[16][4];read(x,y,block);bc_block(block,l.guest_format,decoded);
            for(uint32_t py=std::max(first_row,y*4);py<std::min(first_row+rows,y*4+4);++py)
                for(uint32_t px=x*4;px<std::min(l.width,x*4+4);++px)
                    std::memcpy(destination.data()+size_t(py-first_row)*row_pitch+px*4,decoded[(py-y*4)*4+px-x*4],4);
        }
        return;
    }
    for(uint32_t y=first_row;y<first_row+rows;++y) {
        auto* out=destination.data()+size_t(y-first_row)*row_pitch;
        if(!l.tiled && !endian && !l.expand_rgba4 && l.guest_format!=4 && l.guest_format!=12 && l.guest_format!=22 && l.guest_format!=23) {
            const auto from=(size_t(y+l.origin_y)*l.pitch_blocks+l.origin_x)*l.block_bytes;
            require(from+row_bytes<=guest.size(),"texture row outside source");std::memcpy(out,guest.data()+from,row_bytes);continue;
        }
        for(uint32_t x=0;x<blocks;++x) {
            if(l.guest_format==12) {
                std::byte pair[4];read(x,y,pair);read(x+1,y,pair+2);
                for(unsigned p=0;p<2;++p){auto* pixel=out+(x+p)*4;pixel[0]=pair[2];pixel[1]=pair[p*2+1];pixel[2]=pixel[3]=pair[0];}
                ++x;continue;
            }
            std::byte block[16];read(x,y,block);
            if(l.expand_rgba4 || l.guest_format==4) {
                uint16_t n;std::memcpy(&n,block,2);
                if(l.expand_rgba4)for(unsigned c=0;c<4;++c)out[x*4+c]=std::byte(((n>>(4*c))&15)*17);
                else {const float pixel[]={float(n>>11)/31,float((n>>5)&63)/63,float(n&31)/31,float(n>>11)/31};std::memcpy(out+x*16,pixel,16);}
            } else if(l.guest_format==22 || l.guest_format==23) {
                uint32_t n;std::memcpy(&n,block,4);n>>=8;
                const float value=l.guest_format==23?depth24_float(n):float(double(n)/16777215.0);std::memcpy(out+x*4,&value,4);
            } else std::memcpy(out+size_t(x)*l.block_bytes,block,l.block_bytes);
        }
    }
}
uint32_t texture_mapping(uint32_t swizzle) {
    uint32_t out=D3D12_SHADER_COMPONENT_MAPPING_ALWAYS_SET_BIT_AVOIDING_ZEROMEM_MISTAKES;
    for(unsigned i=0;i<4;++i){const auto c=(swizzle>>(3*i))&7;require(c<=5,"reserved texture swizzle");out|=c<<(3*i);}return out;
}
D3D12_SAMPLER_DESC texture_sampler(const FetchWords& w,uint32_t anisotropy) {
    D3D12_SAMPLER_DESC d{};
    const auto address=[](uint32_t n){switch(n){case 0:return D3D12_TEXTURE_ADDRESS_MODE_WRAP;case 1:return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;case 2:case 4:return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;case 3:case 5:return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;default:return D3D12_TEXTURE_ADDRESS_MODE_BORDER;}};
    d.AddressU=address((w[0]>>10)&7);d.AddressV=address((w[0]>>13)&7);d.AddressW=address((w[0]>>16)&7);
    const auto aniso=(w[3]>>25)&7;d.MaxAnisotropy=aniso>1?1u<<std::min(aniso-1,4u):1;
    const bool mag=((w[3]>>19)&3)!=0,min_linear=((w[3]>>21)&3)!=0,mip=((w[3]>>23)&3)==1;
    d.Filter=aniso>1?D3D12_FILTER_ANISOTROPIC:D3D12_ENCODE_BASIC_FILTER(min_linear?D3D12_FILTER_TYPE_LINEAR:D3D12_FILTER_TYPE_POINT,mag?D3D12_FILTER_TYPE_LINEAR:D3D12_FILTER_TYPE_POINT,mip?D3D12_FILTER_TYPE_LINEAR:D3D12_FILTER_TYPE_POINT,D3D12_FILTER_REDUCTION_TYPE_STANDARD);
    int32_t bias=(w[4]>>12)&1023;if(bias&512)bias-=1024;d.MipLODBias=float(bias)/32;
    d.MinLOD=float((w[4]>>2)&15);d.MaxLOD=std::max(d.MinLOD,float((w[4]>>6)&15));
    if(((w[3]>>23)&3)==2)d.MinLOD=d.MaxLOD=0;
    else if(anisotropy && mag && min_linear){d.Filter=D3D12_FILTER_ANISOTROPIC;d.MaxAnisotropy=std::max(d.MaxAnisotropy,anisotropy);}
    d.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    const auto border=w[5]&3;
    if(border==1)std::fill_n(d.BorderColor,4,1.0f);
    // shortcut: YCbCr border values are approximate, replace when a route uses these modes.
    if(border==2){d.BorderColor[0]=d.BorderColor[2]=0.5f;}
    if(border==3){d.BorderColor[1]=d.BorderColor[2]=0.5f;}
    return d;
}
}
