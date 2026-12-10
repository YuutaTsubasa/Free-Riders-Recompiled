#include "patches/game_patches.h"
#include <stdexcept>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
int main() {
    std::array<uint8_t, 16> image{};
    const core::GamePatch patches[] = {{0x1004, {0x40, 0x63, 0x8E, 0x39}}, {0x100C, {1, 2, 3, 4}}};
    core::apply_game_patches(image, 0x1000, {});
    CHECK(image[4] == 0);
    core::apply_game_patches(image, 0x1000, patches);
    CHECK(image[4] == 0x40 && image[5] == 0x63 && image[6] == 0x8E && image[7] == 0x39);
    CHECK(image[0] == 0 && image[8] == 0 && image[12] == 1 && image[15] == 4);
    const auto original = image;
    const core::GamePatch invalid[] = {{0x1000, {9, 9, 9, 9}}, {0x100D, {5, 6, 7, 8}}};
    bool rejected = false;
    try { core::apply_game_patches(image, 0x1000, invalid); } catch (const std::out_of_range&) { rejected = true; }
    CHECK(rejected && image == original);
    rejected = false;
    try { core::apply_game_patches(image, 0xFFFFFFFC, {}); } catch (const std::out_of_range&) { rejected = true; }
    CHECK(rejected);
    rejected = false;
    try { core::apply_game_patches(image, 0x1010, patches); } catch (const std::out_of_range&) { rejected = true; }
    CHECK(rejected && image == original);
}
