// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace sfr::shaders {
inline void replace_all(std::string& text, std::string_view from, std::string_view to) {
    size_t found=text.find(from);
    if(found==std::string::npos)return;
    // Expanding in place moves the remaining shader once per match (quadratic).
    std::string result;result.reserve(text.size());size_t at=0;
    do {
        result.append(text,at,found-at);result.append(to);
        at=found+from.size();found=text.find(from,at);
    } while(found!=std::string::npos);
    result.append(text,at);text.swap(result);
}
}
