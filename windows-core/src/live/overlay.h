// SPDX-License-Identifier: GPL-3.0-or-later
// Host overlay layer of the live renderer (achievement toast and menu). Drawn by Device::end_frame onto the
// presented output after the frame-dump copy and before Present, so frame dumps and live taps never contain it.
// Sprites are premultiplied BGRA images in 1280x720 design units; x may extend beyond the centred 16:9 origin.
#pragma once
#include <d3d12.h>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace core::live {
struct Image;

struct OverlaySprite {
    std::shared_ptr<const Image> image;  // premultiplied BGRA; null = solid tint
    float x = 0, y = 0, width = 0, height = 0;  // design units (1280x720), ignored when full_screen
    std::array<float, 4> tint{1, 1, 1, 1};      // straight RGBA multiplier; alpha is the opacity
    float reveal = 1;                           // centred horizontal fraction shown (expand animation)
    bool native = false;                        // image was rasterised at the frame's pixel scale: place 1:1
    bool full_screen = false;                   // covers the whole output, outside the 16:9 area too
    bool output_pixels = false;                 // x, y are output pixels, the image is placed 1:1, whatever the 16:9 area
};

// Implemented by the achievement UI. frame() runs on the render thread once per present and must be cheap.
class OverlaySource {
public:
    virtual ~OverlaySource() = default;
    // pixels_per_unit: min(width/1280, height/720); width: the whole output width in design units.
    virtual void frame(float pixels_per_unit, std::vector<OverlaySprite>& out, float width = 1280) = 0;
};

// Process-wide registration (set by core before the graphics backend is created; null = no overlay).
void set_overlay_source(std::shared_ptr<OverlaySource> source);
// BOOT2: further sources (the boot progress panel). They are drawn before the primary source, so the achievement
// UI stays on top. overlay_source() returns one composite when more than one source is registered.
void add_overlay_source(std::shared_ptr<OverlaySource> source);
std::shared_ptr<OverlaySource> overlay_source();

// Pixel placement of a design rectangle inside the centred 16:9 area of an output.
struct OverlayRect { float left, top, right, bottom; };
OverlayRect overlay_pixels(const OverlaySprite& sprite, uint32_t output_width, uint32_t output_height);
float overlay_scale(uint32_t output_width, uint32_t output_height);

// D3D12 part, owned by Device (render thread only).
class OverlayRenderer {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    OverlayRenderer(ID3D12Device* device, std::shared_ptr<OverlaySource> source);
    ~OverlayRenderer();
    // Collects this frame's sprites; returns false (and records nothing) when there are none.
    bool prepare(uint32_t output_width, uint32_t output_height);
    // Records uploads and draws. The output must already be a render target. completed is the device fence's
    // completed value, submit the value the list will signal (resources stay alive until it completes).
    void draw(ID3D12GraphicsCommandList* list, const D3D12_CPU_DESCRIPTOR_HANDLE& target, uint64_t completed,
              uint64_t submit);
};
}  // namespace core::live
