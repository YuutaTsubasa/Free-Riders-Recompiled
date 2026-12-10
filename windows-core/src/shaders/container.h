#pragma once
#include "shader_library.h"
#include <utility>
namespace sfr::shaders {
uint32_t be32(std::span<const uint8_t>, size_t);
void store_be32(std::vector<uint8_t>&, size_t, uint32_t);
struct Container {
    ShaderType type;
    size_t virtual_size, physical_size, shader, constants, definitions;
    std::vector<uint32_t> code;
    std::vector<std::pair<uint32_t, bool>> instructions;
    std::vector<uint64_t> control_flow;
};
Container validate_container(std::span<const uint8_t>);
// Input planning only: no HLSL emission or host compilation.
struct PlannedVertexFetch : VertexFetch {bool plain_index=false;uint32_t usage=UINT32_MAX,usage_index=UINT32_MAX,divisor_constant=UINT32_MAX,index_limit=0xFFFFFF;};
std::vector<PlannedVertexFetch> reflect_vertex_fetches(std::span<const uint8_t>,bool narrow2=false);
inline uint32_t format_bytes(uint32_t format) {
#include "fetch_formats.inc"
}
inline bool declaration_format(FetchConstants& d,uint32_t type) {
    switch(type){case 0x2C83A4:d.format=36;break;case 0x2C23A5:d.format=37;break;case 0x2A23B9:d.format=57;break;case 0x1A23A6:d.format=38;break;
    case 0x182886:d.format=6;d.reserved[0]=1;break;case 0x1A2286:case 0x1A2386:d.format=6;d.integer=1;break;case 0x1A2086:case 0x1A2186:d.format=6;break;
    case 0x2C2359:d.format=25;d.integer=d.signed_format=1;break;case 0x1A235A:d.format=26;d.integer=d.signed_format=1;break;
    case 0x2C2159:d.format=25;d.signed_format=1;break;case 0x1A215A:d.format=26;d.signed_format=1;break;
    case 0x2C2059:d.format=25;break;case 0x1A205A:d.format=26;break;case 0x2C82A1:d.format=33;d.integer=1;break;
    case 0x2A2187:d.format=64;d.signed_format=1;break;case 0x2A2287:d.format=65;d.integer=1;break;case 0x2A2190:d.format=16;d.signed_format=1;break;case 0x2A2390:d.format=16;d.signed_format=d.integer=1;break;
    case 0x2C235F:d.format=31;break;case 0x1A2360:d.format=32;break;default:d.format=0;return false;}
    return true;
}
std::vector<uint8_t> unpack_xctd(std::span<const uint8_t>);
std::vector<uint8_t> unpack_game_xex(std::span<const uint8_t>);
}
