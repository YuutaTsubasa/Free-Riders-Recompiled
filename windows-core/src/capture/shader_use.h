// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../shaders/shader_library.h"
#include <algorithm>
#include <array>
#include <utility>

namespace core::capture {
// docs/S2_SHADER_USE.md: 55 E-class and 9 R-class VS hashes, independent of draw specialization.
inline constexpr std::array<uint64_t,64> memexport_keys{
    0x001f2a3f204b11ecULL,0x0155ae0341cf03b1ULL,0x0402729c46a79e91ULL,0x08e8cf614003803cULL,
    0x08f54b3c836ba4fbULL,0x0bd61c323d1014dfULL,0x140972599eb59564ULL,0x143116d246e0b228ULL,
    0x1672ed30de531215ULL,0x1da78b9676fe2cecULL,0x24db4f34e5fa4d24ULL,0x25861afbb0c3b710ULL,
    0x25a4de167f1a7996ULL,0x2ec7055c97e2b7acULL,0x38995c9d910c4d57ULL,0x3df10902290e8cecULL,
    0x42a3c3b6a17c7688ULL,0x4717b2651cddce77ULL,0x472d2654d0388a86ULL,0x4932ef9596776fffULL,
    0x5311a4ef9d72d56aULL,0x5a8729341e1c792dULL,0x5cc0de394f3e6153ULL,0x6149fc18c172e1c0ULL,
    0x6838e51f83aa4d94ULL,0x696968f0e1a7d3b6ULL,0x69e234dc6b78487fULL,0x7704926099913b78ULL,
    0x7a9eeea03e2f7af7ULL,0x806eed9678f89895ULL,0x830c1cf5bb99baaeULL,0x899025a93c988d31ULL,
    0x8aba4942d744fa05ULL,0x8be2591bafb0a053ULL,0x8f99206cc81efa82ULL,0x8fc528bf7af5aef9ULL,
    0x8ffe50cbfdc26889ULL,0x90f8b016db2b29fdULL,0xa17386473659a35bULL,0xaf3f551430b93e71ULL,
    0xaf99504048db1826ULL,0xb49e1a5c0c1d9634ULL,0xb78609a17414eea1ULL,0xbabc485e6dc7181dULL,
    0xbd5612b6fef516b1ULL,0xbf7bb17bea0aa29aULL,0xd2e010217ab2a245ULL,0xd59fbd0d657d3b15ULL,
    0xd9426fe283ff63f5ULL,0xdc3d8c887145c23dULL,0xe42217c3af9ee836ULL,0xe6493024b8651e8fULL,
    0xe6b50cff6a8d2998ULL,0xe6c130281f513280ULL,0xe6dbec68dfea09c8ULL,0xe7e45597315d3585ULL,
    0xe87a3e1cbcbe0d5bULL,0xf2419dec378c262bULL,0xf3c83cfca8c6ff27ULL,0xf6df1995ac20f52fULL,
    0xf8c7fe857fcf410aULL,0xf8cb6bc901453d3cULL,0xfa6d583db3fb67bcULL,0xfd60e51e31aad67dULL
};
static_assert(std::is_sorted(memexport_keys.begin(),memexport_keys.end()));
struct ShaderUse {
    sfr::shaders::ShaderKey key;
    bool memexport=false;
    struct Frame {uint64_t frame,draws;};
    // shortcut: retain per-frame counts for shutdown's window; stream window markers for long-running telemetry.
    std::vector<Frame> frames;
    void bind(sfr::shaders::ShaderKey bound) {
        key=bound;memexport=key.type==sfr::shaders::ShaderType::vertex &&
            std::binary_search(memexport_keys.begin(),memexport_keys.end(),key.hash);
    }
    void draw(uint64_t frame) {
        if(frames.empty() || frames.back().frame!=frame)frames.push_back({frame,0});
        ++frames.back().draws;
    }
    std::pair<uint64_t,uint64_t> counts(uint64_t first,uint64_t last) const {
        uint64_t race=0,outside=0;
        for(auto f:frames)(f.frame>first && f.frame<=last?race:outside)+=f.draws;
        return {race,outside};
    }
};
}
