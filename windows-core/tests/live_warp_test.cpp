// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/device.h"
#include <array>
#include <cmath>
#include <fstream>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
using namespace core::live;
static void pixel(const Image& image, uint32_t x, uint32_t y, std::array<uint8_t, 4> expected) {
    const auto* data = image.bgra.data() + (size_t(y) * image.width + x) * 4;
    for (size_t i = 0; i < 4; ++i) CHECK(std::abs(int(data[i]) - expected[i]) <= 1);
}
static void profile(uint32_t sx, uint32_t sy) {
    Options options; options.warp = true; options.window = false;
    options.scale_x = sx; options.scale_y = sy;
    options.width = 641; options.height = 180; // Near 32:9, with a padded readback row pitch.
    Device device(options);
    Clear clear; clear.flags = 0x31; clear.color = 0xFF204080; clear.depth = 0.5f;
    clear.clip = {0, 0, 1280, 720};
    device.clear(clear);
    auto internal = device.readback(false);
    CHECK(internal.width == 1280 * sx && internal.height == 720 * sy);
    pixel(internal, 100, 100, {128, 64, 32, 255});
    pixel(internal, internal.width - 1, internal.height - 1, {128, 64, 32, 255});
    // An asymmetric rectangle proves this goes through the textured scale path, not a copied clear color.
    const Rect rectangle{0, 0, 640, 720}; clear.rectangles = {&rectangle, 1}; clear.flags = 1; clear.color = 0xFFFF0000;
    device.clear(clear); device.end_frame(1, 0, 0, true); device.drain();
    auto scaled = device.readback(true);
    pixel(scaled, 10, 90, {0, 0, 0, 255}); pixel(scaled, 630, 90, {0, 0, 0, 255});
    pixel(scaled, 200, 90, {0, 0, 255, 255}); pixel(scaled, 440, 90, {128, 64, 32, 255});
    auto timings = device.poll(); CHECK(timings.size() == 1 && timings[0].frame == 1);
    CHECK(std::isfinite(timings[0].gpu_ms) && timings[0].gpu_ms >= 0);
    auto dumps = device.take_dumps(); CHECK(dumps.size() == 1 && dumps[0].first == 1);
    CHECK(dumps[0].second.bgra == scaled.bgra);
    auto native_dumps=device.take_dumps(true);CHECK(native_dumps.size()==1 && native_dumps[0].first==1);
    CHECK(native_dumps[0].second.width==1280*sx && native_dumps[0].second.height==720*sy);
    CHECK(native_dumps[0].second.bgra==device.readback(false).bgra);
    // 880x720 is cropped from the internal image and stretched into the same centered 16:9 area.
    device.resize(880, 720); device.end_frame(2, 880, 720); device.drain();
    scaled = device.readback(true);
    pixel(scaled, 370, 90, {0, 0, 255, 255}); pixel(scaled, 470, 90, {128, 64, 32, 255});
    // Clip against the viewport/scissor intersection before scaling, including empty rectangles.
    clear.clip = {10, 10, 20, 20}; clear.color = 0xFF00FF00; clear.rectangles = {};
    device.clear(clear); internal = device.readback(false);
    pixel(internal, 15 * sx, 15 * sy, {0, 255, 0, 255});
    pixel(internal, 9 * sx, 15 * sy, {0, 0, 255, 255});
    clear.clip = {20, 20, 10, 10}; clear.color = 0xFFFFFFFF;
    device.clear(clear); CHECK(device.readback(false).bgra == internal.bgra);
    // Timestamp and allocator reuse across more than two GPU frames.
    for (uint64_t i = 3; i <= 7; ++i) { device.end_frame(i); device.drain(); }
    timings = device.poll(); CHECK(timings.size() == 6);
    for (size_t i = 0; i < timings.size(); ++i) CHECK(timings[i].frame == i + 2);
    bool invalid = false;
    try { clear.flags = 0x40; device.clear(clear); } catch (const std::runtime_error&) { invalid = true; }
    CHECK(invalid);
}
int main() {
    profile(2, 1); profile(4, 2);
    for(uint32_t percent:{0u,25u,75u,100u,150u,300u}) {
        Options options;options.warp=true;options.window=options.vsync=false;options.percent_scale=true;
        options.width=640;options.height=360;options.resolution_scale=percent;
        Device device(options);const auto expected_width=percent?640*percent/100:1280,expected_height=percent?360*percent/100:720;
        CHECK(device.options().scale_x.extent(1280)==expected_width && device.options().scale_y.extent(720)==expected_height);
        Clear clear;clear.flags=1;clear.clip={0,0,1280,720};clear.color=0xFF204080;device.clear(clear);
        auto image=device.readback(false);CHECK(image.width==expected_width && image.height==expected_height);
        pixel(image,image.width-1,image.height-1,{128,64,32,255});
        device.resize(880,720);device.output_size(320,180);device.end_frame(1);device.drain();
        image=device.readback(false);CHECK(image.width==expected_width && image.height==expected_height);
    }
    Image image{3, 2, std::vector<uint8_t>(24, 255)};
    const auto path = std::filesystem::temp_directory_path() / ("core-live-png-" + std::to_string(GetCurrentProcessId()) + ".png");
    write_png(path, image);
    std::ifstream file(path, std::ios::binary); std::array<unsigned char, 8> signature{};
    file.read(reinterpret_cast<char*>(signature.data()), signature.size()); file.close();
    const std::array<unsigned char, 8> expected{137, 80, 78, 71, 13, 10, 26, 10};
    CHECK(signature == expected); std::filesystem::remove(path);
}
