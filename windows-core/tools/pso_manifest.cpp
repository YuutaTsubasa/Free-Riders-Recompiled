// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/pso_manifest.h"
#include <iostream>

using namespace core::live;
int main(int argc,char** argv) try {
    require(argc>=3,"usage: pso_manifest merge <out> <in...> | diff <a> <b> | list <in> | phases <in>");
    const std::string_view command=argv[1];
    if(command=="merge") {
        require(argc>=4,"merge needs at least one input");PsoManifest out;
        for(int i=3;i<argc;++i)out.merge(read_manifest(argv[i]));require(out.generation<UINT32_MAX,"manifest generation overflow");++out.generation;
        write_pso_file(argv[2],encode_manifest(out));
    } else if(command=="list" || command=="diff" || command=="phases") {
        require(argc==(command=="diff"?4:3),"wrong PSO tool argument count");const auto a=read_manifest(argv[2]);
        const auto b=command=="diff"?read_manifest(argv[3]):a;
        if(command=="list") {
            for(const auto& k:b.keys)std::cout<<pso_hex(k)<<'\n';
            for(auto k:b.copies)std::cout<<"copy-"<<k.format<<'-'<<k.depth<<'\n';
        } else for(uint32_t id=0;id<18;++id) {
            const auto prefix="phase="+pso_phase_name(id)+" key=";const auto bit=1u<<id;
            for(const auto& k:b.keys)if((b.phases(k)&bit) && (command=="phases" || !a.keys.contains(k) || !(a.phases(k)&bit)))std::cout<<prefix<<pso_hex(k)<<'\n';
            for(auto k:b.copies)if((b.phases(k)&bit) && (command=="phases" || !a.copies.contains(k) || !(a.phases(k)&bit)))std::cout<<prefix<<"copy-"<<k.format<<'-'<<k.depth<<'\n';
        }
    } else throw std::runtime_error("unknown PSO manifest command");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
