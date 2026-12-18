// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Windows.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <stdexcept>

namespace core {
inline std::filesystem::path executable_directory() {
    wchar_t path[32768]{};
    const auto length=GetModuleFileNameW(nullptr,path,32768);
    if (!length || length==32768) throw std::runtime_error("cannot locate executable directory");
    return std::filesystem::path(path).parent_path();
}
// settings.ini beside the executable ("key=value", '#' or ';' comments), read once.
inline const std::map<std::string,std::string,std::less<>>& settings_file() {
    static const auto values=[] {
        std::map<std::string,std::string,std::less<>> out;
        wchar_t path[MAX_PATH]{}; const auto length=GetModuleFileNameW(nullptr,path,MAX_PATH);
        if (!length || length==MAX_PATH) return out;
        std::ifstream in(std::filesystem::path(path).parent_path()/"settings.ini");
        const auto trim=[](std::string_view s) {
            while (!s.empty() && (s.front()==' ' || s.front()=='\t')) s.remove_prefix(1);
            while (!s.empty() && (s.back()==' ' || s.back()=='\t' || s.back()=='\r')) s.remove_suffix(1);
            return s;
        };
        for (std::string line;std::getline(in,line);) {
            const auto text=trim(line);
            if (text.empty() || text[0]=='#' || text[0]==';') continue;
            const auto equal=text.find('='); if (equal==std::string_view::npos) continue;
            out[std::string(trim(text.substr(0,equal)))]=std::string(trim(text.substr(equal+1)));
        }
        return out;
    }();
    return values;
}
// Environment overrides settings.ini beside the executable, including for headless runs.
inline std::string_view setting(const char* name, std::string_view key, std::string_view fallback) {
    if (const char* value=std::getenv(name)) return value;
    const auto& values=settings_file();
    const auto found=values.find(key);
    return found==values.end() ? fallback : std::string_view(found->second);
}
}
