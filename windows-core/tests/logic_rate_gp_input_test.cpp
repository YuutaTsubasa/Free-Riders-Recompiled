// SPDX-License-Identifier: GPL-3.0-or-later
#include "input_script.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

int main(int argc, char** argv) {
    CHECK(argc==3);
    std::ifstream gp_file(argv[1]), dolphin_file(argv[2]);
    CHECK(gp_file && dolphin_file);
    const auto gp=core::parse_input_script(gp_file), dolphin=core::parse_input_script(dolphin_file);
    CHECK(gp.sections[0].size()==13 && gp.sections[1].size()==2);
    for(unsigned i=0;i<6;++i) {
        const auto& a=gp.sections[0][i]; const auto& b=dolphin.sections[0][i];
        CHECK(a.tick==b.tick && a.word==b.word && a.pad==b.pad);
    }
    CHECK(gp.sections[0][6].tick==3007500 && gp.sections[0][6].word=="ok");
    CHECK(dolphin.sections[0][6].word=="right");
    for(const auto& event:gp.sections[0])CHECK(event.pad.buttons!=0x2000 && event.word!="right");
    CHECK(gp.sections[1][0].tick==0 && gp.sections[1][0].pad.ly==32767);
    CHECK(gp.sections[1][1].tick==36000000 && gp.sections[1][1].pad.ly==0);
    for(unsigned rate:{1u,2u,3u,4u}) {
        core::InputSampler sampler(gp);
        sampler.anchor(core::InputAnchor::menu_ready,0);
        unsigned words=0,starts=0;
        uint16_t previous=0;
        for(uint64_t update=0,tick=0;tick<=6000000;tick=++update*1000/rate) {
            words+=!sampler.sample(tick).empty();
            const auto buttons=sampler.poll(0).state.buttons;
            starts+=bool(buttons&0x10) && !(previous&0x10);
            previous=buttons;
        }
        CHECK(words==8 && starts==2 && previous==0);
        sampler.anchor(core::InputAnchor::race_begin,6000000);
        sampler.sample(6000000);
        CHECK(sampler.poll(0).state.ly==32767 && sampler.poll(0).state.buttons==0);
        sampler.sample(41999999); CHECK(sampler.poll(0).state.ly==32767);
        sampler.sample(42000000); CHECK(sampler.poll(0).state.ly==0);
    }
    std::cout<<"signed-in GP route parser/sampler passed at x1/x2/x3/x4; menu reachability uncalibrated\n";
}
