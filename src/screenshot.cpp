#include "screenshot.h"

#include "image_encode.h"

#include <algorithm>
#include <cstddef>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace sfr::screenshot {

const char* extension(Format format) { return format == Format::jpeg ? "jpg" : "png"; }

Format format_from_name(std::string_view name) {
    return name == "jpeg" || name == "jpg" ? Format::jpeg : Format::png;
}

std::string default_directory() {
#if defined(__ANDROID__) || defined(SFR_IOS)
    return {};
#elif defined(_WIN32)
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, SHGFP_TYPE_CURRENT, path))) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string text(size_t(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, path, -1, text.data(), bytes, nullptr, nullptr);
    return text + "\\Free Riders Recompiled";
#else
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    std::string pictures = std::string(home) + "/Pictures";
#ifndef __APPLE__
    // XDG_PICTURES_DIR, from the environment or user-dirs.dirs ("$HOME/...").
    std::string configured;
    if (const char* set = std::getenv("XDG_PICTURES_DIR"); set && *set) configured = set;
    else {
        const char* config = std::getenv("XDG_CONFIG_HOME");
        std::ifstream dirs((config && *config ? std::string(config) : std::string(home) + "/.config") + "/user-dirs.dirs");
        for (std::string line; std::getline(dirs, line);)
            if (line.rfind("XDG_PICTURES_DIR=", 0) == 0) {
                configured = line.substr(17);
                configured.erase(std::remove(configured.begin(), configured.end(), '"'), configured.end());
            }
    }
    if (configured.rfind("$HOME", 0) == 0) configured = home + configured.substr(5);
    if (!configured.empty() && configured[0] == '/') pictures = configured;
#endif
    return pictures + "/Free Riders Recompiled";
#endif
}

std::string file_name(const std::tm& local, Format format, unsigned collision) {
    char stem[64];
    std::snprintf(stem, sizeof stem, "%04d-%02d-%02d_%02d-%02d-%02d_FreeRiders", local.tm_year + 1900, local.tm_mon + 1,
                  local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
    std::string name = stem;
    if (collision) name += "_" + std::to_string(collision + 1);
    return name + "." + extension(format);
}

std::vector<uint8_t> shown_picture(const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height,
                                   uint32_t area_width, uint32_t area_height, float shape) {
    const size_t size = size_t(width) * height * 4;
    if (bgra.size() < size || !width || !height) return {};
    area_width = std::clamp<uint32_t>(area_width ? area_width : width, 1, width);
    area_height = std::clamp<uint32_t>(area_height ? area_height : height, 1, height);
    const uint32_t shown = shape > 0.0f ? (std::min)(width, uint32_t(float(height) * shape + 0.5f)) : width;
    if (area_width == width && area_height == height && shown == width)
        return std::vector<uint8_t>(bgra.begin(), bgra.begin() + ptrdiff_t(size));
    const uint32_t left = (width - shown) / 2;
    std::vector<uint8_t> out(size, 0);
    for (size_t i = 3; i < size; i += 4) out[i] = 0xFF;
    for (uint32_t y = 0; y < height; ++y) {
        const uint64_t source = uint64_t(y) * area_height / height * width;
        for (uint32_t x = 0; x < shown; ++x)
            std::memcpy(out.data() + (uint64_t(y) * width + left + x) * 4,
                        bgra.data() + (source + uint64_t(x) * area_width / shown) * 4, 4);
    }
    return out;
}

std::vector<uint8_t> encode(Format format, const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height) {
    if (bgra.size() < size_t(width) * height * 4 || !width || !height) return {};
    return format == Format::jpeg ? encode_jpeg(bgra.data(), width, height) : encode_png(bgra.data(), width, height);
}

std::string save(Format format, const std::string& directory, const std::vector<uint8_t>& bgra, uint32_t width,
                 uint32_t height, std::string* error) {
    namespace fs = std::filesystem;
    const auto fail = [&](std::string why) {
        if (error) *error = std::move(why);
        return std::string();
    };
    if (directory.empty()) return fail("no folder");
    const std::vector<uint8_t> bytes = encode(format, bgra, width, height);
    if (bytes.empty()) return fail("nothing to encode");
    const fs::path folder(std::u8string(directory.begin(), directory.end()));
    std::error_code code;
    fs::create_directories(folder, code);
    if (!fs::is_directory(folder, code)) return fail("cannot make the folder");
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    for (unsigned collision = 0; collision < 1000; ++collision) {
        const std::string name = file_name(local, format, collision);
        const fs::path path = folder / fs::path(std::u8string(name.begin(), name.end()));
        if (fs::exists(path, code)) continue;
        {
            std::ofstream out(path, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            if (!out) {
                out.close();
                fs::remove(path, code);
                return fail("cannot write the file");
            }
        }
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }
    return fail("no free name");
}

namespace {
std::mutex line_lock;
std::string line_text;
std::chrono::steady_clock::time_point line_until{};
}

void say(std::string line, double seconds) {
    std::lock_guard lock(line_lock);
    line_text = std::move(line);
    line_until = std::chrono::steady_clock::now() +
                 std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

std::string current_line() {
    std::lock_guard lock(line_lock);
    return std::chrono::steady_clock::now() < line_until ? line_text : std::string();
}

}
