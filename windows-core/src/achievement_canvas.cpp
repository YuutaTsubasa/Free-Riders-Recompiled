// SPDX-License-Identifier: GPL-3.0-or-later
// Rasteriser for the achievement UI: Direct2D on a WIC bitmap (software, premultiplied BGRA), DirectWrite text
// with system fonts (per-language family plus DirectWrite font fallback for missing glyphs) and WIC PNG decode
// of the XDBF icons. Everything is drawn in 1280x720 design units under a pixels-per-unit transform.
#include "achievement_ui.h"
#include "live/device.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace core::ach_ui {
namespace {
using Microsoft::WRL::ComPtr;
void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(std::string("achievement canvas ") + what + " HRESULT " + std::to_string(uint32_t(hr)));
}
std::wstring wide(std::string_view text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
    return out;
}
struct Rgba { float r, g, b, a; };
D2D1_COLOR_F color(Rgba c) { return {c.r, c.g, c.b, c.a}; }
Rgba hex(uint32_t rgb, float a = 1) { return {float((rgb >> 16) & 255) / 255, float((rgb >> 8) & 255) / 255, float(rgb & 255) / 255, a}; }

const wchar_t* family_for(uint32_t language) {
    switch (language) {
    case lang_japanese: return L"Yu Gothic UI";
    case lang_tchinese: return L"Microsoft JhengHei UI";
    default: return L"Segoe UI";
    }
}
const wchar_t* locale_for(uint32_t language) {
    switch (language) {
    case lang_japanese: return L"ja-jp";
    case lang_german: return L"de-de";
    case lang_french: return L"fr-fr";
    case lang_spanish: return L"es-es";
    case lang_italian: return L"it-it";
    case lang_tchinese: return L"zh-tw";
    default: return L"en-us";
    }
}

// Palette (dark translucent panels, yellow accents).
const Rgba panel_fill = hex(0x0A0E18, 0.90f), panel_edge = hex(0xFFFFFF, 0.14f), accent = hex(0xFFD23C), launcher_blue = hex(0x66B8FF),
           text_main = hex(0xFFFFFF), text_sub = hex(0xC8CDD6), text_date = hex(0xA9B4C2), locked_main = hex(0x8A8F98),
           locked_sub = hex(0x6E737C), row_fill = hex(0xFFFFFF, 0.05f), locked_row_fill = hex(0xFFFFFF, 0.025f);

class CanvasPainter final : public Painter {
    struct ComScope {
        bool owned;
        ComScope() { const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED); owned = SUCCEEDED(hr); }
        ~ComScope() { if (owned) CoUninitialize(); }
    } com_;
    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;

    struct Canvas {
        CanvasPainter& painter;
        ComPtr<IWICBitmap> bitmap;
        ComPtr<ID2D1RenderTarget> target;
        ComPtr<ID2D1DeviceContext> context;
        uint32_t width, height;
        float ppu;
        Canvas(CanvasPainter& owner, float units_w, float units_h, float pixels_per_unit)
            : painter(owner), width(uint32_t(std::lround(units_w * pixels_per_unit))),
              height(uint32_t(std::lround(units_h * pixels_per_unit))), ppu(pixels_per_unit) {
            if (!width || !height || width > 16384 || height > 16384) throw std::runtime_error("achievement canvas size");
            check(painter.wic_->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap), "bitmap");
            const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
            check(painter.d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), props, &target), "target");
            target.As(&context);
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            target->BeginDraw();
            target->Clear(D2D1::ColorF(0, 0, 0, 0));
            target->SetTransform(D2D1::Matrix3x2F::Scale(ppu, ppu));
        }
        ComPtr<ID2D1SolidColorBrush> brush(Rgba c) {
            ComPtr<ID2D1SolidColorBrush> b; check(target->CreateSolidColorBrush(color(c), &b), "brush"); return b;
        }
        void round_rect(D2D1_RECT_F r, float radius, Rgba fill, Rgba edge = {0, 0, 0, 0}, float edge_width = 1) {
            const D2D1_ROUNDED_RECT rr{r, radius, radius};
            if (fill.a > 0) target->FillRoundedRectangle(rr, brush(fill).Get());
            if (edge.a > 0) {
                const float h = edge_width / 2;
                const D2D1_ROUNDED_RECT inner{{r.left + h, r.top + h, r.right - h, r.bottom - h}, radius - h, radius - h};
                target->DrawRoundedRectangle(inner, brush(edge).Get(), edge_width);
            }
        }
        ComPtr<IDWriteTextLayout> layout(std::string_view text, float size, DWRITE_FONT_WEIGHT weight, uint32_t language,
                                         float max_width, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
            ComPtr<IDWriteTextFormat> format;
            check(painter.dwrite_->CreateTextFormat(family_for(language), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                     DWRITE_FONT_STRETCH_NORMAL, size, locale_for(language), &format), "format");
            format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            format->SetTextAlignment(align);
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ellipsis;
            check(painter.dwrite_->CreateEllipsisTrimmingSign(format.Get(), &ellipsis), "ellipsis");
            format->SetTrimming(&trimming, ellipsis.Get());
            const auto w = wide(text);
            ComPtr<IDWriteTextLayout> out;
            check(painter.dwrite_->CreateTextLayout(w.c_str(), UINT32(w.size()), format.Get(), max_width, size * 1.6f, &out), "layout");
            return out;
        }
        static float width_of(IDWriteTextLayout* l) {
            DWRITE_TEXT_METRICS m{}; l->GetMetrics(&m); return m.widthIncludingTrailingWhitespace;
        }
        void text(IDWriteTextLayout* l, float x, float y, Rgba c) {
            target->DrawTextLayout({x, y}, l, brush(c).Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        }
        void icon(std::span<const uint8_t> png, D2D1_RECT_F r, bool locked) {
            if (png.empty()) { round_rect(r, 6, hex(0x2A3040)); return; }
            ComPtr<IWICStream> stream; check(painter.wic_->CreateStream(&stream), "stream");
            check(stream->InitializeFromMemory(const_cast<BYTE*>(png.data()), DWORD(png.size())), "stream memory");
            ComPtr<IWICBitmapDecoder> decoder;
            check(painter.wic_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder), "decoder");
            ComPtr<IWICBitmapFrameDecode> frame; check(decoder->GetFrame(0, &frame), "frame");
            ComPtr<IWICFormatConverter> converter; check(painter.wic_->CreateFormatConverter(&converter), "converter");
            check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                        WICBitmapPaletteTypeCustom), "convert");
            UINT w = 0, h = 0; check(converter->GetSize(&w, &h), "size");
            std::vector<uint8_t> pixels(size_t(w) * h * 4);
            check(converter->CopyPixels(nullptr, w * 4, UINT(pixels.size()), pixels.data()), "pixels");
            if (locked)  // greyscale, half opacity (premultiplied)
                for (size_t i = 0; i < pixels.size(); i += 4) {
                    const auto y = uint8_t((pixels[i] * 29u + pixels[i + 1] * 150u + pixels[i + 2] * 77u) >> 8);
                    pixels[i] = pixels[i + 1] = pixels[i + 2] = uint8_t(y / 2); pixels[i + 3] = uint8_t(pixels[i + 3] / 2);
                }
            ComPtr<ID2D1Bitmap> bitmap;
            const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            check(target->CreateBitmap({w, h}, pixels.data(), w * 4, props, &bitmap), "icon bitmap");
            if (context) context->DrawBitmap(bitmap.Get(), &r, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            else target->DrawBitmap(bitmap.Get(), r, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        void trophy(float x, float y, float s, Trophy kind) {
            const Rgba fill = kind == Trophy::gold ? hex(0xFFC83D) : kind == Trophy::silver ? hex(0xC9D1DA) : hex(0xC8803F);
            const Rgba shade = kind == Trophy::gold ? hex(0xC7901A) : kind == Trophy::silver ? hex(0x8E99A6) : hex(0x8A5226);
            ComPtr<ID2D1PathGeometry> cup; check(painter.d2d_->CreatePathGeometry(&cup), "path");
            ComPtr<ID2D1GeometrySink> sink; check(cup->Open(&sink), "sink");
            const auto p = [&](float px, float py) { return D2D1::Point2F(x + px * s / 28, y + py * s / 28); };
            sink->BeginFigure(p(6, 3), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(p(22, 3)); sink->AddLine(p(22, 9));
            sink->AddBezier({p(22, 15), p(18.5f, 18), p(14, 18)});
            sink->AddBezier({p(9.5f, 18), p(6, 15), p(6, 9)});
            sink->EndFigure(D2D1_FIGURE_END_CLOSED); check(sink->Close(), "close");
            const auto edge = brush(shade);
            target->DrawEllipse(D2D1::Ellipse(p(5, 8), 3.2f * s / 28, 3.6f * s / 28), edge.Get(), 1.8f * s / 28);
            target->DrawEllipse(D2D1::Ellipse(p(23, 8), 3.2f * s / 28, 3.6f * s / 28), edge.Get(), 1.8f * s / 28);
            target->FillGeometry(cup.Get(), brush(fill).Get());
            target->FillRectangle({p(12.5f, 17).x, p(12.5f, 17).y, p(15.5f, 22).x, p(15.5f, 22).y}, brush(shade).Get());
            const D2D1_ROUNDED_RECT base{{p(8, 22).x, p(8, 22).y, p(20, 26).x, p(20, 26).y}, 1.2f * s / 28, 1.2f * s / 28};
            target->FillRoundedRectangle(base, brush(fill).Get());
            target->FillEllipse(D2D1::Ellipse(p(10.5f, 7), 1.6f * s / 28, 2.4f * s / 28), brush(hex(0xFFFFFF, 0.45f)).Get());
        }
        // Gamepad button glyph: coloured circle with a letter (B) or a rounded key cap (BACK).
        float button(float x, float y, float h, std::string_view label, Rgba fill, uint32_t language) {
            auto l = layout(label, h * 0.56f, DWRITE_FONT_WEIGHT_BOLD, language, 400);
            const float tw = width_of(l.Get());
            const float w = label.size() == 1 ? h : tw + h * 0.7f;
            round_rect({x, y, x + w, y + h}, h / 2, fill);
            DWRITE_TEXT_METRICS m{}; l->GetMetrics(&m);
            text(l.Get(), x + (w - tw) / 2, y + (h - m.height) / 2, text_main);
            return w;
        }
        std::shared_ptr<live::Image> finish() {
            check(target->EndDraw(), "end draw");
            auto image = std::make_shared<live::Image>();
            image->width = width; image->height = height; image->bgra.resize(size_t(width) * height * 4);
            check(bitmap->CopyPixels(nullptr, width * 4, UINT(image->bgra.size()), image->bgra.data()), "copy");
            return image;
        }
    };

public:
    CanvasPainter() {
        D2D1_FACTORY_OPTIONS options{};
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                reinterpret_cast<void**>(d2d_.GetAddressOf())), "d2d factory");
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())),
              "dwrite factory");
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_)), "wic factory");
    }
    std::shared_ptr<live::Image> toast(const ToastContent& c, float ppu) override {
        // Measure first: the panel grows with the longer of the two lines.
        Canvas probe(*this, 4, 4, 1);
        auto header = probe.layout(c.header, 18, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, 2000);
        auto name = probe.layout(c.name, 26, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, 2000);
        probe.target->EndDraw();
        constexpr float left = 96, right = 28;
        const float text_w = (std::max)(Canvas::width_of(header.Get()), Canvas::width_of(name.Get()));
        const float w = std::clamp(std::ceil(left + text_w + right), layout::toast_min_width, layout::toast_max_width);
        const float h = layout::toast_height;
        Canvas canvas(*this, w, h, ppu);
        canvas.round_rect({0, 0, w, h}, 14, panel_fill, panel_edge, 1.5f);
        canvas.round_rect({0, 0, 5, h}, 2.5f, accent);
        canvas.icon(c.icon, {20, 18, 80, 78}, false);
        auto header_l = canvas.layout(c.header, 18, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, w - left - right);
        auto name_l = canvas.layout(c.name, 26, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, w - left - right);
        canvas.text(header_l.Get(), left, 16, accent);
        canvas.text(name_l.Get(), left, 42, text_main);
        return canvas.finish();
    }
    std::shared_ptr<live::Image> row(const RowContent& c, float ppu) override {
        const float w = c.photo?448:layout::row_width, h = layout::row_inner;
        Canvas canvas(*this, w, h, ppu);
        canvas.round_rect({0, 0, w, h}, 8, c.unlocked ? row_fill : locked_row_fill);
        if(!c.photo)canvas.icon(c.icon, {10, 8, 66, 64}, !c.unlocked);
        const float x = c.photo?16:80;
        float date_w = 0;
        if (!c.date.empty()) {
            auto date = canvas.layout(c.date, 15, DWRITE_FONT_WEIGHT_NORMAL, lang_english, 220, DWRITE_TEXT_ALIGNMENT_TRAILING);
            canvas.text(date.Get(), w - 16 - 220, 10, text_date);
            date_w = Canvas::width_of(date.Get()) + 24;
        }
        auto name = canvas.layout(c.name, 21, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, w - x - 16 - date_w);
        auto description = canvas.layout(c.description, 16, DWRITE_FONT_WEIGHT_NORMAL, c.language, w - x - 16);
        canvas.text(name.Get(), x, 7, c.unlocked ? text_main : locked_main);
        canvas.text(description.Get(), x, 38, c.unlocked ? text_sub : locked_sub);
        if(c.slider>=0) {
            const float left=130,right=w-20,thumb=left+float(c.slider)*(right-left);
            canvas.round_rect({left,49,right,53},2,hex(0xFFFFFF,0.25f));
            canvas.round_rect({left,49,thumb,53},2,hex(0xFFD23C));
            canvas.round_rect({thumb-4,43,thumb+4,59},4,hex(0xFFD23C));
        }
        return canvas.finish();
    }
    std::shared_ptr<live::Image> panel(const PanelContent& c, float ppu) override {
        const float w = c.photo?480:layout::panel_width, h = c.photo?layout::panel_height+layout::row_height:layout::panel_height; // photo: seven rows
        Canvas canvas(*this, w, h, ppu);
        canvas.round_rect({0, 0, w, h}, 18, panel_fill, panel_edge, 1.5f);
        auto title = canvas.layout(c.title, 30, DWRITE_FONT_WEIGHT_BOLD, c.language, c.photo?240:w - 360);
        canvas.text(title.Get(), 30, 18, text_main);
        auto count = canvas.layout(c.count, 24, DWRITE_FONT_WEIGHT_SEMI_BOLD, lang_english, 200, DWRITE_TEXT_ALIGNMENT_TRAILING);
        canvas.text(count.Get(), w - 30 - 200, 24, text_main);
        if(!c.photo)canvas.trophy(w - 30 - Canvas::width_of(count.Get()) - 44, 20, 34, c.trophy);
        canvas.round_rect({24, 72, w - 24, 73.5f}, 0, hex(0xFFD23C, 0.55f));
        canvas.round_rect({24, h - 50, w - 24, h - 49}, 0, hex(0xFFFFFF, 0.10f));
        // Button guide (bottom right): B = back.
        if(!c.photo) {
        auto back = canvas.layout(c.back, 18, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, 300, DWRITE_TEXT_ALIGNMENT_TRAILING);
        const float back_w = Canvas::width_of(back.Get());
        canvas.text(back.Get(), w - 30 - 300, h - 39, text_main);
        canvas.button(w - 30 - back_w - 36, h - 38, 26, "B", hex(0xD8352A), lang_english);
        }
        return canvas.finish();
    }
    std::shared_ptr<live::Image> highlight(float ppu) override {
        const float w = layout::row_width, h = layout::row_height;
        Canvas canvas(*this, w, h, ppu);
        canvas.round_rect({0, 1, w, h - 1}, 10, hex(0xFFD23C, 0.16f), hex(0xFFD23C, 0.90f), 2);
        return canvas.finish();
    }
    std::shared_ptr<live::Image> hint(const HintContent& c, float ppu) override {
        const float h = layout::hint_height, cap_h = h - 12;
        Canvas probe(*this, 4, 4, 1);
        auto measure = probe.layout(c.text, 17, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, 600);
        auto cap_text = probe.layout(c.key, cap_h * 0.56f, DWRITE_FONT_WEIGHT_BOLD, lang_english, 400);
        const float text_w = Canvas::width_of(measure.Get()), cap = Canvas::width_of(cap_text.Get()) + cap_h * 0.7f;
        probe.target->EndDraw();
        const float w = std::ceil(8 + cap + 10 + text_w + 16);
        Canvas canvas(*this, w, h, ppu);
        canvas.round_rect({0, 0, w, h}, h / 2, panel_fill, panel_edge, 1);
        canvas.button(8, 6, cap_h, c.key, hex(0x3A4252), lang_english);
        auto l = canvas.layout(c.text, 17, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, 600);
        DWRITE_TEXT_METRICS m{}; l->GetMetrics(&m);
        canvas.text(l.Get(), 8 + cap + 10, (h - m.height) / 2, text_main);
        return canvas.finish();
    }
    std::shared_ptr<live::Image> boot_panel(const BootPanelContent& c, float ppu) override {
        Canvas canvas(*this, c.width, c.height, ppu);
        canvas.round_rect({0, 0, c.width, c.height}, 10, panel_fill, panel_edge, 1);
        canvas.round_rect({0, 0, 4, c.height}, 2, launcher_blue);
        auto l = canvas.layout(c.text, 18, DWRITE_FONT_WEIGHT_SEMI_BOLD, c.language, c.width - 32);
        DWRITE_TEXT_METRICS m{}; l->GetMetrics(&m);
        canvas.text(l.Get(), 16, (c.height - 10 - m.height) / 2, launcher_blue);
        return canvas.finish();
    }
};
}  // namespace

std::unique_ptr<Painter> make_painter() { return std::make_unique<CanvasPainter>(); }
}  // namespace core::ach_ui
