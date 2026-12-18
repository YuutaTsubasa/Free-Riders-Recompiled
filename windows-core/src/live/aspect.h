// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Widescreen (W1): the guest's logical back-buffer width and its presentation.
// Semantics follow the upstream launcher's aspect_ratio=auto (window/display shape, hor+), re-derived here.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace core::live {
inline constexpr uint32_t layout_width=1280,layout_height=720,race_layout=880,max_logical_width=8192;

// even(round(720 * shape_w / shape_h)); 1280 when the shape is 16:9 or narrower (within 8 px of rounding),
// capped at 8192 (a wider shape is letterboxed by the presentation).
constexpr uint32_t wide_width(uint64_t shape_width,uint64_t shape_height) {
    if(!shape_width || !shape_height)return layout_width;
    const uint64_t halves=(uint64_t(layout_height)*shape_width+shape_height)/(2*shape_height);
    const uint64_t width=std::min<uint64_t>(halves*2,max_logical_width);
    return width<=layout_width+8?layout_width:uint32_t(width);
}
// The race resets to 880x720, which the console's display scaler stretches to the 16:9 screen. A wide frame widens
// that layout by the same ratio so the stretched race fills it. A split half (width/2) is never exactly 880 or 1280,
// so later view-classification work (W3) can still tell the title's own 880/1280 views apart.
constexpr uint32_t race_width(uint32_t logical_width) {
    if(logical_width<=layout_width)return race_layout;
    uint32_t width=uint32_t((uint64_t(race_layout)*logical_width+layout_width)/(2*layout_width))*2;
    if(width/2==race_layout || width/2==layout_width)width+=2;
    return width;
}
// B4 wide resolve: in a race the title resolves its whole screen with its own 880x720 layout size from the native back
// buffer. In a wide frame that buffer is the widened layout (race_width(W)), so a 1:1 copy of the requested size keeps
// only its left part, and every composite sampling it (normalized coordinates) shows that part stretched over the whole
// view. The resolve then covers the whole buffer instead. A 1280x720 request is never widened: the menus' 1280 view
// really is the left part of the W-wide buffer, so its 1:1 copy is already right.
// Returns the guest width the resolved image should have, or 0 to keep the request (16:9, partial rectangles, other
// sizes, a buffer that is not the widened race layout).
constexpr uint32_t wide_resolve_width(uint32_t logical_width,uint32_t buffer_width,uint32_t width,uint32_t height,bool whole) {
    if(logical_width<=layout_width || !whole || width!=race_layout || height!=layout_height)return 0;
    return buffer_width==race_width(logical_width)?buffer_width:0;
}
// Nearest host column of a widened image for column `column` of the requested width (CPU readback of a wide resolve).
constexpr uint32_t wide_resolve_column(uint32_t column,uint32_t narrow,uint32_t wide) {
    if(!narrow || !wide)return 0;
    const uint64_t at=(uint64_t(column)*2+1)*wide/(uint64_t(narrow)*2);
    return uint32_t(at<wide?at:wide-1);
}
// A widened image's tightly packed rows, back at the requested width (nearest columns).
inline std::vector<std::byte> wide_resolve_squeeze(std::span<const std::byte> pixels,uint32_t narrow,uint32_t wide,uint32_t height,size_t pixel_bytes) {
    std::vector<std::byte> out(size_t(narrow)*height*pixel_bytes);
    if(pixels.size()<size_t(wide)*height*pixel_bytes)throw std::runtime_error("wide resolve readback extent");
    for(uint32_t y=0;y<height;++y)for(uint32_t column=0;column<narrow;++column)
        std::memcpy(out.data()+(size_t(y)*narrow+column)*pixel_bytes,pixels.data()+(size_t(y)*wide+wide_resolve_column(column,narrow,wide))*pixel_bytes,pixel_bytes);
    return out;
}
// "<w>:<h>", each 1..9999 in plain digits.
inline bool parse_ratio(std::string_view text,uint32_t& width,uint32_t& height) {
    const auto colon=text.find(':');
    if(colon==text.npos || !colon || colon+1>=text.size())return false;
    const auto number=[](std::string_view part,uint32_t& out) {
        if(part.empty() || part.size()>4)return false;
        const auto [end,error]=std::from_chars(part.data(),part.data()+part.size(),out);
        return error==std::errc{} && end==part.data()+part.size() && out>0;
    };
    uint32_t w{},h{};
    if(!number(text.substr(0,colon),w) || !number(text.substr(colon+1),h))return false;
    width=w;height=h;return true;
}
// "<w>x<h>" window client size, each 160..16384.
inline bool parse_size(std::string_view text,uint32_t& width,uint32_t& height) {
    const auto x=text.find('x');
    if(x==text.npos)return false;
    uint32_t w{},h{};
    const auto a=text.substr(0,x),b=text.substr(x+1);
    const auto [ea,ra]=std::from_chars(a.data(),a.data()+a.size(),w);
    const auto [eb,rb]=std::from_chars(b.data(),b.data()+b.size(),h);
    if(a.empty() || b.empty() || ra!=std::errc{} || rb!=std::errc{} || ea!=a.data()+a.size() || eb!=b.data()+b.size())return false;
    if(w<160 || h<160 || w>16384 || h>16384)return false;
    width=w;height=h;return true;
}
struct AspectChoice {
    bool wide=true;          // aspect_ratio: auto (true) or 16:9 (false)
    uint32_t ratio_width=0,ratio_height=0; // aspect_override, 0 when absent
    bool ui_center=false;    // ui_align: edge (false, default) or center
};
// The logical width for a presentation shape (window client, or the display when borderless).
constexpr uint32_t logical_width(const AspectChoice& choice,uint32_t shape_width,uint32_t shape_height) {
    if(!choice.wide)return layout_width;
    if(choice.ratio_width && choice.ratio_height)return wide_width(choice.ratio_width,choice.ratio_height);
    return wide_width(shape_width,shape_height);
}
// Shown-width flag (bit 31): the shown area is a 16:9 screen inside a wide buffer, presented centred at 16:9.
inline constexpr uint32_t centered_view=0x80000000u;
// Shown-width flag (bit 30, with bit 31): the 1280 view's backdrop was wrapped around it (W3, ui_layout.h wrap); the
// presenter shows left bar | centre | right bar from the wide buffer instead of black sides.
inline constexpr uint32_t wrapped_backdrop=0x40000000u;
// B3: with centered_view, the shown part is the middle of the buffer (a placed menu frame with nothing across the whole
// frame: movies and loading pictures keep black bars, whatever colour the title cleared the buffer to).
inline constexpr uint32_t middle_part=0x20000000u;
// The left edge of that part as a fraction of the buffer.
constexpr float middle_origin(uint32_t logical) { return logical>layout_width?float(logical-layout_width)/2/float(logical):0.0f; }
// The part of a W-wide frame a window shows (live crop): the output's own shape in logical pixels, between the 16:9
// layout and W. The buffer keeps its size; a narrower window shows its middle (hor+, so that is the narrower view).
constexpr uint32_t visible_width(uint32_t output_width,uint32_t output_height,uint32_t logical) {
    if(logical<=layout_width || !output_width || !output_height)return logical;
    return std::clamp(wide_width(output_width,output_height),layout_width,logical);
}
// Largest logical_width:720 rectangle centred in the output (letterbox or pillarbox when the shapes differ).
struct Placement {float x,y,width,height;};
inline Placement placement(uint32_t output_width,uint32_t output_height,uint32_t logical) {
    const float scale=std::min(float(output_width)/float(logical),float(output_height)/float(layout_height));
    return {(output_width-float(logical)*scale)/2,(output_height-float(layout_height)*scale)/2,float(logical)*scale,float(layout_height)*scale};
}
// The centred 16:9 area of that logical rectangle (pillarboxed 16:9 screens in a wide frame).
inline Placement centered_placement(uint32_t output_width,uint32_t output_height,uint32_t logical) {
    const auto wide=placement(output_width,output_height,logical);
    const float width=wide.height*float(layout_width)/float(layout_height);
    return {wide.x+(wide.width-width)/2,wide.y,width,wide.height};
}
}
