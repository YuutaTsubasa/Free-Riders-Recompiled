// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <d3d12.h>
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace core::live {
// Ported from Free-Riders-Recompiled src/native_presentation.cpp:
// glyph, glyph_rectangles and NativePresentation::preparation_progress / finish_preparation (GPL-3.0).
inline const uint8_t* glyph(char c) {
    static constexpr uint8_t letters[26][5] = {
        {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
        {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
        {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
        {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
        {62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},
        {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
        {7,8,112,8,7},{97,81,73,69,67}};
    static constexpr uint8_t digits[10][5] = {
        {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},
        {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
        {54,73,73,73,54},{6,73,73,41,30}};
    static constexpr uint8_t percent[5] = {35,19,8,100,98};
    static constexpr uint8_t period[5] = {0,96,96,0,0};
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c == '%') return percent;
    if (c == '.') return period;
    return nullptr;
}

// The pixels of `text` at (x, y), each glyph pixel `scale` across, appended
// as rectangles; clipped to `width` x `height`.
inline void glyph_rectangles(std::vector<D3D12_RECT>& out, const std::string& text, int x, int y, int scale,
                      int width, int height) {
    for (char c : text) {
        if (const uint8_t* const columns = glyph(c))
            for (int col = 0; col < 5; ++col)
                for (int row = 0; row < 7; ++row)
                    if (columns[col] & (1 << row)) {
                        const D3D12_RECT rect{std::clamp(x + col * scale, 0, width), std::clamp(y + row * scale, 0, height),
                                                     std::clamp(x + (col + 1) * scale, 0, width),
                                                     std::clamp(y + (row + 1) * scale, 0, height)};
                        if (rect.left < rect.right && rect.top < rect.bottom) out.push_back(rect);
                    }
        x += 6 * scale;
    }
}
// interactive=false: the boot image left on screen after the boot wait (B10): no cancel hint, no empty counter.
template<class Clear> void draw_preparation(int w,int h,size_t completed,size_t total,bool cancelling,Clear clear,bool interactive=true) {
    const int scale = (std::max)(1, (std::min)(w / 200, h / 110));
    const auto rectangle = [&](int x, int y, int right, int bottom) -> D3D12_RECT {
        return {std::clamp(x,0,w), std::clamp(y,0,h), std::clamp(right,0,w), std::clamp(bottom,0,h)};
    };
    const auto text = [&](const std::string& value, int y, const std::array<float,4>& color) {
        std::vector<D3D12_RECT> pixels;
        glyph_rectangles(pixels, value, (w - int(value.size()) * 6 * scale) / 2, y, scale, w, h);
        // Keep clear batches small: some D3D12 drivers fail with hundreds of
        // rectangles in one ClearRenderTargetView call.
        for (size_t offset = 0; offset < pixels.size(); offset += 16)
            clear(color,
                  std::span(pixels).subspan(offset, (std::min)(size_t(16), pixels.size() - offset)));
    };
    clear({0.018f,0.025f,0.048f,1},{});
    text(cancelling ? "CANCELLING" : "PREPARING PIPELINES", h/2-20*scale,{0.90f,0.95f,1,1});
    const int left=w/6, right=w-w/6, top=h/2;
    auto background=rectangle(left,top,right,top+4*scale);
    if (background.left < background.right && background.top < background.bottom)
        clear({0.10f,0.15f,0.22f,1},std::span(&background,1));
    const int fill = total ? int(double(right-left)*double((std::min)(completed,total))/double(total)) : 0;
    auto bar=rectangle(left,top,left+fill,top+4*scale);
    if (bar.left < bar.right && bar.top < bar.bottom)
        clear({0.10f,0.72f,0.95f,1},std::span(&bar,1));
    if(interactive || total)text(std::to_string(completed)+" OF "+std::to_string(total),h/2+10*scale,{0.60f,0.78f,0.9f,1});
    if(interactive)text("ESC TO CANCEL",h/2+25*scale,{0.45f,0.55f,0.65f,1});
}
template<class Clear> void draw_loading_progress(int w,int h,size_t completed,size_t total,Clear clear) {
    const int scale=(std::max)(1,(std::min)(w/320,h/180));
    D3D12_RECT panel{0,(std::max)(0,h-24*scale),w,h};clear({0.018f,0.025f,0.048f,1},std::span(&panel,1));
    std::vector<D3D12_RECT> pixels;
    glyph_rectangles(pixels,"PREPARING",(w-54*scale)/2,h-20*scale,scale,w,h);
    for(size_t at=0;at<pixels.size();at+=16)clear({0.9f,0.95f,1,1},std::span(pixels).subspan(at,(std::min)(size_t(16),pixels.size()-at)));
    D3D12_RECT bar{w/6,(std::max)(0,h-7*scale),w-w/6,(std::max)(0,h-4*scale)};
    clear({0.1f,0.15f,0.22f,1},std::span(&bar,1));
    bar.right=bar.left+(total?int(double(bar.right-bar.left)*double((std::min)(completed,total))/double(total)):0);
    if(bar.right>bar.left)clear({0.1f,0.72f,0.95f,1},std::span(&bar,1));
}
}
