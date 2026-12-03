// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace core::live {
struct Scale {
    uint32_t numerator=1,denominator=1;
    constexpr Scale(uint32_t n=1,uint32_t d=1):numerator(n),denominator(d) {
        if(!n || !d)throw std::runtime_error("invalid live rational scale");
        const auto divisor=std::gcd(n,d);numerator/=divisor;denominator/=divisor;
        if(numerator>65535 || denominator>65535)throw std::runtime_error("invalid live rational scale");
    }
    constexpr bool operator==(const Scale&) const = default;
    constexpr int64_t edge(int64_t coordinate) const {
        const auto product=coordinate*numerator;
        if(denominator==1)return product;
        return product>=0?product/denominator:-((-product+denominator-1)/denominator);
    }
    constexpr uint32_t extent(uint32_t size) const {return uint32_t(edge(size));}
    constexpr float factor() const {return denominator==1?float(numerator):float(numerator)/float(denominator);}
    float position(float coordinate) const {
        return denominator==1?coordinate*numerator:float(std::floor(double(coordinate)*numerator/denominator));
    }
    float span(float origin,float length) const {
        return denominator==1?length*numerator:position(origin+length)-position(origin);
    }
    // Invert the floored edges: select the guest cell covering this pixel's centre.
    constexpr uint32_t guest(uint32_t pixel) const {
        if(denominator==1)return pixel/numerator;
        return uint32_t(((uint64_t(pixel)+1)*denominator+numerator-1)/numerator-1);
    }
    // Guest readback keeps the first replica at integer scales, as the original renderer did.
    constexpr uint32_t sample(uint32_t texel,uint32_t size) const {
        if(denominator==1)return texel*numerator;
        const auto pixel=(uint64_t(texel)*2+1)*numerator/(uint64_t(denominator)*2);
        return uint32_t(std::min(pixel,uint64_t(extent(size)-1)));
    }
    constexpr Scale fitted(uint32_t size) const {
        if(!size || size>16384)throw std::runtime_error("invalid live guest extent");
        if(uint64_t(size)*numerator>uint64_t(16384)*denominator)return {16384,size};
        if(!extent(size))return {1,size};
        return *this;
    }
};
inline uint32_t resolution_percent(std::string_view value,bool& valid) {
    uint32_t percent{};const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),percent);
    valid=error==std::errc{} && end==value.data()+value.size() && (percent==0 || (percent<=300 && percent%25==0));
    return valid?percent:0;
}
constexpr Scale output_scale(uint32_t output,uint32_t percent,uint32_t logical) {
    if(!percent)return {};
    // logical: the guest back-buffer side (720 high; 1280 wide, or the widescreen width up to 8192).
    if(!output || output>16384 || percent>300 || percent%25 || logical<720 || logical>8192)
        throw std::runtime_error("invalid live resolution scale");
    // Cancel 25 before constructing the bounded wire representation.
    if(uint64_t(output)*percent>1638400)return Scale(16384,logical);
    return Scale(output*(percent/25),logical*4).fitted(logical);
}
}
