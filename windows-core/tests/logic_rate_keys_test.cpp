// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_rate.h"
#include "live/pso_manifest.h"
#include "live_shader_fixture.h"
#include <xxhash.h>
#include <cstdio>

using namespace core::live;
using namespace sfr::shaders;
#define CHECK(x) require(bool(x),#x)
struct Keys {
    std::array<ShaderKey,2> shaders;
    std::array<std::string,2> names;
    std::array<uint8_t,sizeof(PipelineKey)> pipeline;
    PsoBytes manifest;
    bool operator==(const Keys&) const = default;
};
static Keys keys() {
    Keys out;
    for (unsigned i=0;i<2;++i) {
        out.shaders[i]=make_key(live_fixture::fixture(i==0),{9});
        out.names[i]=key_string(out.shaders[i]);
    }
    PipelineKey pipeline;
    pipeline.vs=out.shaders[0].hash; pipeline.ps=out.shaders[1].hash;
    pipeline.vs_options=pipeline.ps_options=9;
    pipeline.topology=3; pipeline.formats[0]=87; pipeline.write_mask[0]=15; pipeline.sanitize();
    out.pipeline=std::bit_cast<decltype(out.pipeline)>(pipeline);
    CHECK(pso_unhex(pso_hex(pipeline))==pipeline);
    PsoManifest manifest; manifest.generation=17;
    manifest.add(pipeline,pso_boot|pso_phase_mask(3)); manifest.add(CopyKey{87,0},pso_misc);
    out.manifest=encode_manifest(manifest);
    PsoManifest decoded; std::string reason;
    CHECK(decode_manifest(out.manifest,decoded,reason) && encode_manifest(decoded)==out.manifest);
    return out;
}
int main() try {
    CHECK(!_putenv_s("CORE_LOGIC_RATE",""));
    CHECK(core::logic_rate()==1);
    const auto original=keys();
    CHECK(original.names[0]=="df6722f1074f9cf8-vs-00000009" && original.names[1]=="eea86c3bcf8228a1-ps-00000009");
    CHECK(XXH3_64bits(original.pipeline.data(),original.pipeline.size())==0x733c6b847ae3277dull);
    CHECK(XXH3_64bits(original.manifest.data(),original.manifest.size())==0x6f81fa5a790994bdull);
    for (const char* value:{"1","2","3","4"}) {
        CHECK(!_putenv_s("CORE_LOGIC_RATE",value));
        core::active_logic_rate.store(core::parse_logic_rate(value));
        CHECK(keys()==original);
    }
    std::puts("logic-rate shader / pipeline / manifest key bytes passed");
} catch (const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
