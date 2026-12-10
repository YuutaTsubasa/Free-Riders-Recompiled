// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "live/device.h"
#include <algorithm>
#include <fstream>
#include <iterator>

// Test-only transcript: compare every readback byte across separate rollback/check processes.
struct FixtureCapture {
    inline static std::ofstream output;
    explicit FixtureCapture(const char* path) {
        if(path){output.exceptions(std::ios::badbit|std::ios::failbit);output.open(path,std::ios::binary|std::ios::trunc);}
    }
    static void bytes(std::span<const std::byte> data) {
        if(!output.is_open())return;
        const uint64_t length=data.size();output.write(reinterpret_cast<const char*>(&length),sizeof(length));
        if(length)output.write(reinterpret_cast<const char*>(data.data()),std::streamsize(length));
    }
    static void directory(const std::filesystem::path& directory) {
        if(!output.is_open())return;
        std::vector<std::filesystem::path> paths;
        for(const auto& file:std::filesystem::directory_iterator(directory))if(file.path().extension()==".png")paths.push_back(file.path());
        std::sort(paths.begin(),paths.end());
        for(const auto& path:paths){std::ifstream file(path,std::ios::binary);if(!file)throw std::runtime_error("cannot read L4 fixture PNG");file.exceptions(std::ios::badbit);std::vector<char> data{std::istreambuf_iterator<char>(file),{}};bytes(std::as_bytes(std::span(data)));}
    }
};
inline core::live::Image fixture_readback(core::live::Device& device,bool output) {
    auto image=device.readback(output);const uint32_t extent[]{image.width,image.height};
    FixtureCapture::bytes(std::as_bytes(std::span(extent)));FixtureCapture::bytes(std::as_bytes(std::span(image.bgra)));return image;
}
