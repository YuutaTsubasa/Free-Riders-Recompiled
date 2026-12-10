// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "shaders/container.h"
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

// Private rows: decimal offset, hexadecimal hash, loop|pixel|vertex|budget.
// Budget rows also carry decimal container and instruction byte counts.
struct PrivateShaderCase {
    size_t offset{};
    uint64_t hash{};
    std::string role;
    size_t bytes{},code_bytes{};
};
inline std::vector<PrivateShaderCase> parse_private_shader_cases(std::istream& input) {
    std::vector<PrivateShaderCase> out;
    std::set<size_t> offsets;
    std::set<uint64_t> hashes;
    const auto number=[](const std::string& text,int base) {
        uint64_t value{};
        const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value,base);
        if(error!=std::errc{} || end!=text.data()+text.size())throw std::runtime_error("invalid private shader case number");
        return value;
    };
    std::string line;
    while(std::getline(input,line)) {
        std::istringstream row(line);
        std::string offset,hash,extra;
        if(!(row>>offset) || offset.starts_with('#'))continue;
        PrivateShaderCase entry;
        if(!(row>>hash>>entry.role))throw std::runtime_error("short private shader case row");
        entry.offset=number(offset,10);entry.hash=number(hash,16);
        if(entry.role=="budget") {
            std::string bytes,code;
            if(!(row>>bytes>>code))throw std::runtime_error("private budget case requires extents");
            entry.bytes=number(bytes,10);entry.code_bytes=number(code,10);
            if(entry.bytes<36 || !entry.code_bytes || entry.code_bytes%4 || entry.code_bytes>entry.bytes)
                throw std::runtime_error("invalid private budget extents");
        } else if(entry.role!="loop" && entry.role!="pixel" && entry.role!="vertex")
            throw std::runtime_error("unknown private shader case role");
        if(row>>extra)throw std::runtime_error("private shader case trailing fields");
        if(!offsets.insert(entry.offset).second || !hashes.insert(entry.hash).second)
            throw std::runtime_error("duplicate private shader case");
        out.push_back(std::move(entry));
    }
    if(input.bad() || (!input.eof() && input.fail()))throw std::runtime_error("private shader cases read failed");
    if(out.empty())throw std::runtime_error("empty private shader cases");
    return out;
}
inline std::optional<std::vector<PrivateShaderCase>> read_private_shader_cases() {
    const auto* path=std::getenv("SFR_PRIVATE_SHADER_CASES");
    if(!path || !*path || !std::filesystem::exists(path))return {};
    if(!std::filesystem::is_regular_file(path))throw std::runtime_error("private shader cases is not a file");
    std::ifstream file(path);
    if(!file)throw std::runtime_error("cannot open private shader cases");
    return parse_private_shader_cases(file);
}
inline std::span<const uint8_t> private_shader_source(std::span<const uint8_t> image,const PrivateShaderCase& entry) {
    if(entry.offset>image.size() || image.size()-entry.offset<36)
        throw std::runtime_error("private shader header outside decoded image");
    const size_t size=size_t(sfr::shaders::be32(image,entry.offset+4))+sfr::shaders::be32(image,entry.offset+8);
    if(size>image.size()-entry.offset)throw std::runtime_error("private shader outside decoded image");
    return image.subspan(entry.offset,size);
}
