#include "game_patches.h"
#include <algorithm>
#include <stdexcept>

namespace core {
void apply_game_patches(std::span<uint8_t> image, uint32_t base, std::span<const GamePatch> patches) {
    if (image.size() > (uint64_t(1)<<32)-base) throw std::out_of_range("patch image wraps guest address space");
    for (const auto& patch : patches)
        if (patch.address < base || uint64_t(patch.address)-base+patch.bytes.size() > image.size())
            throw std::out_of_range("data patch outside loaded image");
    for (const auto& patch : patches)
        std::copy(patch.bytes.begin(), patch.bytes.end(), image.begin()+(patch.address-base));
}
}
