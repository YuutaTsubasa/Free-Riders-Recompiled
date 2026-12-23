#include "image_decode.h"
#include "image_encode.h"
#include "screenshot.h"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <ctime>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// A picture with flat areas, gradients and noise: what a game frame has.
std::vector<uint8_t> test_picture(uint32_t width, uint32_t height) {
    std::vector<uint8_t> bgra(size_t(width) * height * 4);
    uint32_t seed = 12345;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t* p = bgra.data() + (size_t(y) * width + x) * 4;
            seed = seed * 1103515245u + 12345u;
            if (y < height / 3) {
                p[0] = 200, p[1] = 40, p[2] = 10;
            } else if (y < 2 * height / 3) {
                p[0] = uint8_t(x * 255 / width), p[1] = uint8_t(y * 255 / height), p[2] = uint8_t((x + y) & 0xFF);
            } else {
                p[0] = uint8_t(seed >> 24), p[1] = uint8_t(seed >> 16), p[2] = uint8_t(seed >> 8);
            }
            p[3] = 0xFF;
        }
    return bgra;
}

void deflate_round_trips() {
    for (const std::string& text : {std::string(), std::string("a"), std::string("abcabcabcabcabcabcabc"),
                                   std::string(100000, 'z'), std::string("hello, hello, hello world")}) {
        const std::vector<uint8_t> bytes(text.begin(), text.end());
        const std::vector<uint8_t> packed = sfr::deflate(bytes.data(), bytes.size());
        std::vector<uint8_t> unpacked;
        require(sfr::inflate(packed.data(), packed.size(), unpacked), "deflate output inflates");
        require(unpacked == bytes, "deflate round-trips");
    }
    const auto noise = test_picture(97, 61);
    const auto packed = sfr::deflate(noise.data(), noise.size());
    std::vector<uint8_t> unpacked;
    require(sfr::inflate(packed.data(), packed.size(), unpacked) && unpacked == noise, "deflate round-trips noise");
    // Long repeats are found past one match's length (258) and across the window.
    const std::string repeat(70000, 'q');
    const auto small = sfr::deflate(reinterpret_cast<const uint8_t*>(repeat.data()), repeat.size());
    require(small.size() < 1200, "a long run compresses");
}

void png_is_exact() {
    for (const auto& [w, h] : {std::pair{1u, 1u}, std::pair{3u, 2u}, std::pair{97u, 61u}, std::pair{640u, 360u}}) {
        const auto bgra = test_picture(w, h);
        const auto png = sfr::encode_png(bgra.data(), w, h);
        std::string error;
        const sfr::DecodedImage image = sfr::decode_png(png, &error);
        require(bool(image), error.empty() ? "png decodes" : error.c_str());
        require(image.width == w && image.height == h, "png size");
        for (size_t i = 0; i < size_t(w) * h; ++i) {
            require(image.rgba[i * 4] == bgra[i * 4 + 2] && image.rgba[i * 4 + 1] == bgra[i * 4 + 1] &&
                        image.rgba[i * 4 + 2] == bgra[i * 4] && image.rgba[i * 4 + 3] == 0xFF,
                    "png pixels are exact");
        }
    }
}

void jpeg_is_close() {
    for (const auto& [w, h] : {std::pair{8u, 8u}, std::pair{13u, 7u}, std::pair{640u, 360u}}) {
        auto bgra = test_picture(w, h);
        // Noise is what JPEG is worst at: this one is flat and gradients.
        for (uint32_t y = h >= 3 ? 2 * h / 3 : h; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t* p = bgra.data() + (size_t(y) * w + x) * 4;
                p[0] = 30, p[1] = uint8_t(200 - x % 50), p[2] = 90;
            }
        const auto jpeg = sfr::encode_jpeg(bgra.data(), w, h, 92);
        std::string error;
        const sfr::DecodedImage image = sfr::decode_jpeg(jpeg, &error);
        require(bool(image), error.empty() ? "jpeg decodes" : error.c_str());
        require(image.width == w && image.height == h, "jpeg size");
        double total = 0;
        size_t count = 0;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                for (int c = 0; c < 3; ++c) total += std::abs(int(image.rgba[i * 4 + c]) - int(bgra[i * 4 + 2 - c]));
                count += 3;
            }
        if (total / double(count) >= 4.0) {
            std::cerr << w << "x" << h << " mean error " << total / double(count) << '\n';
            require(false, "jpeg is close to the picture");
        }
    }
    // A JPEG of 1080p is much smaller than its pixels.
    const auto big = test_picture(1920, 1080);
    require(sfr::encode_jpeg(big.data(), 1920, 1080).size() < big.size() / 3, "jpeg compresses");
}

void framing() {
    // Whole and unshaped: the frame as it is.
    std::vector<uint8_t> frame(4 * 2 * 4);
    for (size_t i = 0; i < frame.size(); ++i) frame[i] = uint8_t(i);
    require(sfr::screenshot::shown_picture(frame, 4, 2, 0, 0, 0.0f) == frame, "a whole frame is kept");
    // A presented area of 2x1 stretched over 4x2.
    const auto area = sfr::screenshot::shown_picture(frame, 4, 2, 2, 1, 0.0f);
    require(area.size() == frame.size(), "stretched size");
    for (uint32_t y = 0; y < 2; ++y)
        for (uint32_t x = 0; x < 4; ++x)
            for (int c = 0; c < 4; ++c)
                require(area[(y * 4 + x) * 4 + c] == frame[(x / 2) * 4 + c], "area stretched");
    // A 1:1 shape in a 4x2 frame: two black columns each side.
    const auto shaped = sfr::screenshot::shown_picture(frame, 4, 2, 0, 0, 1.0f);
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x : {0u, 3u})
            require(shaped[(y * 4 + x) * 4] == 0 && shaped[(y * 4 + x) * 4 + 3] == 0xFF, "black sides");
        require(shaped[(y * 4 + 1) * 4] == frame[(y * 4 + 0) * 4], "shaped picture starts at the left");
    }
    require(sfr::screenshot::shown_picture(std::vector<uint8_t>(3), 4, 2, 0, 0, 0).empty(), "short frame refused");
}

void names() {
    std::tm when{};
    when.tm_year = 2026 - 1900;
    when.tm_mon = 11;
    when.tm_mday = 24;
    when.tm_hour = 9;
    when.tm_min = 5;
    when.tm_sec = 7;
    using sfr::screenshot::Format;
    require(sfr::screenshot::file_name(when, Format::png) == "2026-12-24_09-05-07_FreeRiders.png", "png name");
    require(sfr::screenshot::file_name(when, Format::jpeg, 1) == "2026-12-24_09-05-07_FreeRiders_2.jpg", "second name");
    require(sfr::screenshot::format_from_name("jpeg") == Format::jpeg, "jpeg");
    require(sfr::screenshot::format_from_name("jpg") == Format::jpeg, "jpg");
    require(sfr::screenshot::format_from_name("png") == Format::png, "png");
    require(sfr::screenshot::format_from_name("bmp") == Format::png, "unknown is png");
#if !defined(__ANDROID__)
#ifdef _WIN32
    require(!sfr::screenshot::default_directory().empty(), "a default folder");
#endif
    const std::string folder = sfr::screenshot::default_directory();
    require(folder.size() < 22 || folder.substr(folder.size() - 22) == "Free Riders Recompiled", "folder name");
#endif
    sfr::screenshot::Trigger trigger;
    require(trigger.pressed(true) && !trigger.pressed(true) && !trigger.pressed(false) && trigger.pressed(true),
            "one shot a press");
}

void saving() {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "sfr_screenshot_test" / "nested";
    std::error_code code;
    fs::remove_all(folder.parent_path(), code);
    const auto bgra = test_picture(16, 9);
    const auto folder_text = folder.u8string();
    const std::string directory(folder_text.begin(), folder_text.end());
    std::string error;
    const std::string first = sfr::screenshot::save(sfr::screenshot::Format::png, directory, bgra, 16, 9, &error);
    const std::string second = sfr::screenshot::save(sfr::screenshot::Format::png, directory, bgra, 16, 9, &error);
    require(!first.empty() && !second.empty() && first != second, "two shots, two files");
    std::ifstream in(fs::path(std::u8string(first.begin(), first.end())), std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const sfr::DecodedImage image = sfr::decode_image(bytes);
    require(image && image.width == 16 && image.height == 9, "the file is the picture");
    require(sfr::screenshot::save(sfr::screenshot::Format::png, "", bgra, 16, 9, &error).empty() && !error.empty(),
            "no folder refused");
    fs::remove_all(folder.parent_path(), code);
}

void timings() {
    // Not a test: how long a 1080p frame takes, for the log.
    const auto big = test_picture(1920, 1080);
    const auto start = std::chrono::steady_clock::now();
    const auto png = sfr::encode_png(big.data(), 1920, 1080);
    const auto middle = std::chrono::steady_clock::now();
    const auto jpeg = sfr::encode_jpeg(big.data(), 1920, 1080);
    const auto end = std::chrono::steady_clock::now();
    std::cout << "1080p png " << png.size() << " bytes "
              << std::chrono::duration<double, std::milli>(middle - start).count() << " ms, jpeg " << jpeg.size()
              << " bytes " << std::chrono::duration<double, std::milli>(end - middle).count() << " ms\n";
}
}

int main() {
    try {
        deflate_round_trips();
        png_is_exact();
        jpeg_is_close();
        framing();
        names();
        saving();
        timings();
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    std::cout << "screenshot tests passed\n";
    return 0;
}
