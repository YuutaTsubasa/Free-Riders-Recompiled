// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace core::logic_trace {
struct Config {
    std::string path;
    double speed=50;
    std::vector<std::array<double,2>> windows;
    bool contains(double seconds) const {
        for (const auto& w:windows) if (seconds>=w[0] && seconds<=w[1]) return true;
        return false;
    }
};
// One setting carries the file, absolute speed threshold (world units/s), and race-time windows.
inline Config parse(std::string_view text) {
    Config c;
    if (text.empty() || text=="0") return c;
    const auto invalid=[] { throw std::runtime_error("CORE_LOGIC_TRACE: expected file=<csv>;speed=<units/s>;windows=<start>-<end>[,<start>-<end>]"); };
    const auto number=[&](std::string_view v) {
        std::string s(v); char* end=nullptr;
        const double result=std::strtod(s.c_str(),&end);
        if (s.empty() || end!=s.c_str()+s.size() || !std::isfinite(result) || result<0) invalid();
        return result;
    };
    unsigned seen=0;
    while (!text.empty()) {
        const auto separator=text.find(';'); const auto part=text.substr(0,separator);
        const auto equal=part.find('='); if (equal==part.npos) invalid();
        const auto key=part.substr(0,equal), value=part.substr(equal+1);
        const unsigned bit=key=="file" ? 1 : key=="speed" ? 2 : key=="windows" ? 4 : 0;
        if (!bit || (seen&bit) || value.empty()) invalid();
        seen|=bit;
        if (bit==1) c.path=value;
        if (bit==2) c.speed=number(value);
        if (bit==4) {
            auto rest=value;
            while (!rest.empty()) {
                const auto comma=rest.find(','); const auto item=rest.substr(0,comma);
                const auto dash=item.find('-'); if (dash==item.npos) invalid();
                const std::array<double,2> w={number(item.substr(0,dash)),number(item.substr(dash+1))};
                if (w[0]>w[1] || (!c.windows.empty() && w[0]<=c.windows.back()[1])) invalid();
                c.windows.push_back(w);
                if (comma==rest.npos) break;
                rest.remove_prefix(comma+1); if (rest.empty()) invalid();
            }
        }
        if (separator==text.npos) break;
        text.remove_prefix(separator+1); if (text.empty()) invalid();
    }
    if ((seen&5)!=5) invalid();
    return c;
}
struct Frame {
    uint32_t function, caller, object, rider=0, old_rings=0;
    Frame* parent;
    Frame(uint32_t function,uint32_t caller,uint32_t object);
    ~Frame();
    Frame(const Frame&)=delete;
};
void initialize();
void speed_store(uint32_t pc,uint32_t address,uint32_t old_value,uint32_t value);
void ring_award(uint32_t rider,uint32_t requested);
void contact(uint32_t object,uint32_t rider,uint32_t collider,double distance);
}
