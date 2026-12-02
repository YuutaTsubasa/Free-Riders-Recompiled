// SPDX-License-Identifier: GPL-3.0-or-later
// XCTD framing derived from the original header/block readers. LZX itself is
// the already vendored, unmodified libmspack decoder (LGPL-2.1).
#include "container.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <array>
#include <stdexcept>
#include <image.h>
#include <TinySHA1.hpp>
#include <mspack.h>
#include <lzx.h>

namespace sfr::shaders {
namespace {
struct Stream {uint8_t* bytes;size_t size,at=0;};
int input(mspack_file* opaque,void* bytes,int count) {
    auto& file=*reinterpret_cast<Stream*>(opaque);
    size_t n=std::min(size_t(count),file.size-file.at);std::memcpy(bytes,file.bytes+file.at,n);file.at+=n;return int(n);
}
int output(mspack_file* opaque,void* bytes,int count) {
    auto& file=*reinterpret_cast<Stream*>(opaque);
    size_t n=std::min(size_t(count),file.size-file.at);std::memcpy(file.bytes+file.at,bytes,n);file.at+=n;return int(n);
}
void need(bool value,const char* reason) {if(!value)throw std::invalid_argument(reason);}
uint32_t bits(std::span<const uint8_t> bytes,size_t first,unsigned width) {
    need(first<=bytes.size()*8 && width<=bytes.size()*8-first,"truncated XCTD size table");
    uint32_t value=0;
    for(unsigned i=0;i<width;++i)value=(value<<1)|((bytes[(first+i)/8]>>(7-(first+i)%8))&1);
    return value;
}
}
std::vector<uint8_t> unpack_xctd(std::span<const uint8_t> bytes) {
    need(bytes.size()>=16 && be32(bytes,0)==0x0ff512ed,"invalid XCTD header");
    const uint32_t flags=be32(bytes,12),selector=(flags>>22)&3,count=(flags>>6)&65535;
    need(selector<=1 && (flags&15)<=6,"unsupported XCTD properties");
    if(!count)return {bytes.begin()+16,bytes.end()};
    const unsigned width=selector==0 ? 20 : 32,window_bits=15+(flags&15);
    const size_t chunk=size_t(32768)<<((flags>>4)&3),header=16+((size_t(count)*width+31)/32)*4;
    need(header<=bytes.size() && header<=chunk,"invalid XCTD header extent");
    need((bytes.size()+chunk-1)/chunk==count,"XCTD compressed block count mismatch");
    std::vector<uint32_t> sizes;
    size_t total=0;
    for(uint32_t i=0;i<count;++i) {
        uint32_t n=bits(bytes,128+size_t(i)*width,width);
        need(n && n<=512*1024*1024-total,"XCTD output exceeds 512 MiB safety limit");total+=n;sizes.push_back(n);
    }
    std::vector<uint8_t> result(total);size_t written=0;
    mspack_system system{};
    system.read=input;system.write=output;
    system.alloc=[](mspack_system*,size_t size)->void* {return std::calloc(1,size);};
    system.free=std::free;system.copy=[](void* from,void* to,size_t n){std::memcpy(to,from,n);};
    for(uint32_t block=0;block<count;++block) {
        const size_t end=std::min(bytes.size(),(size_t(block)+1)*chunk);
        size_t at=block ? size_t(block)*chunk : header;
        std::vector<uint8_t> packed;
        while(at<end) {
            need(end-at>=2,"truncated XCTD LZX frame");
            size_t length;
            if(bytes[at]==255) {
                need(end-at>=5,"truncated extended LZX frame");
                length=(uint32_t(bytes[at+3])<<8)|bytes[at+4];at+=5;
            } else {length=(uint32_t(bytes[at])<<8)|bytes[at+1];at+=2;}
            if(!length) {need(std::all_of(bytes.begin()+at,bytes.begin()+end,[](uint8_t v){return v==0;}),"nonzero XCTD padding");break;}
            need(length<=end-at,"LZX frame crosses XCTD block boundary");
            packed.insert(packed.end(),bytes.begin()+at,bytes.begin()+at+length);at+=length;
        }
        Stream source{packed.data(),packed.size()},target{result.data()+written,sizes[block]};
        std::unique_ptr<lzxd_stream,decltype(&lzxd_free)> decoder(lzxd_init(&system,reinterpret_cast<mspack_file*>(&source),
            reinterpret_cast<mspack_file*>(&target),window_bits,0,32768,off_t(sizes[block]),0),lzxd_free);
        if(!decoder)throw std::runtime_error("cannot allocate LZX decoder");
        int status=lzxd_decompress(decoder.get(),off_t(sizes[block]));
        if(status || target.at!=target.size)throw std::runtime_error("XCTD LZX block "+std::to_string(block)+" failed: "+std::to_string(status));
        written+=sizes[block];
    }
    return result;
}
std::vector<uint8_t> unpack_game_xex(std::span<const uint8_t> bytes) {
    // Match tools/xex_image.cpp's guard before the existing upstream parser.
    const std::array<uint8_t,20> expected={0x34,0x3d,0xcf,0xb1,0xa9,0xb5,0x04,0xd1,0xd5,0x9c,
        0xe8,0x87,0x63,0x58,0x70,0xa0,0xc0,0x50,0xfe,0x24};
    need(bytes.size()==14241792,"unsupported XEX size");
    sha1::SHA1 hash;hash.processBytes(bytes.data(),bytes.size());std::array<uint8_t,20> actual;hash.finalize(actual.data());
    need(actual==expected,"unsupported XEX fingerprint");
    auto image=Image::ParseImage(bytes.data(),bytes.size());
    need(image.data && image.base==0x82000000 && image.entry_point==0x824d22f0 && image.size==34209792,"unexpected decoded XEX image");
    return {image.data.get(),image.data.get()+image.size};
}
}
