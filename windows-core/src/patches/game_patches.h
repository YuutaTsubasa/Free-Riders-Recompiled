#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace core {
struct GamePatch {
    uint32_t address;
    std::array<uint8_t, 4> bytes;
};
std::span<const GamePatch> game_patches();
// Called once on the loaded image, before any guest threads exist.
void apply_game_patches(std::span<uint8_t> image, uint32_t base, std::span<const GamePatch> patches);
}
