// SPDX-License-Identifier: GPL-3.0-or-later
#include "photo_ring.h"
#include "shaders/container.h"
#include <fstream>

std::vector<uint8_t> core::photo_ring::load_icon_asset(const std::filesystem::path& path,std::string_view name) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    const auto size=input.tellg();
    if(!input || size<=0 || size>128*1024*1024)throw std::runtime_error("cannot read a00");
    std::vector<uint8_t> packed(static_cast<size_t>(size));
    input.seekg(0); input.read(reinterpret_cast<char*>(packed.data()),size);
    if(!input)throw std::runtime_error("truncated a00");
    const auto asset=sfr::shaders::unpack_xctd(packed);
    const auto dds=icon_dds(asset,name);
    return {dds.begin(),dds.end()};
}
