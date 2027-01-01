// SPDX-License-Identifier: GPL-3.0-or-later
// ACH2 tests: layout math, notification queue/timing, menu order, menu input (open gate, navigation, repeat, close,
// swallowing), the DirectWrite/WIC rasteriser on the real XDBF, and the live overlay drawn by a WARP device after
// the frame-dump copy. --private-image [png output directory] [background png] enables the private rendering check.
#include "achievement_ui.h"
#include "live/device.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string("line ") + std::to_string(__LINE__) + ": " #x); } while (0)
namespace fs = std::filesystem;
using namespace core;
using namespace core::ach_ui;

static uint64_t filetime_utc(int y, int mo, int d, int h, int mi) {
    SYSTEMTIME st{}; st.wYear = WORD(y); st.wMonth = WORD(mo); st.wDay = WORD(d); st.wHour = WORD(h); st.wMinute = WORD(mi);
    FILETIME ft{}; if (!SystemTimeToFileTime(&st, &ft)) throw std::runtime_error("SystemTimeToFileTime");
    return uint64_t(ft.dwHighDateTime) << 32 | ft.dwLowDateTime;
}
static std::shared_ptr<Catalog> synthetic(size_t count) {
    auto c = std::make_shared<Catalog>();
    for (size_t i = 0; i < count; ++i) {
        ach::Achievement a; a.id = uint32_t(100 + i); a.gamerscore = 10; a.flags = 0x9;
        a.label.by_language[1] = "A" + std::to_string(i); c->table.items.push_back(a);
    }
    return c;
}
struct FakePainter final : Painter {
    static std::shared_ptr<live::Image> blank(float w, float h, float ppu) {
        auto image = std::make_shared<live::Image>();
        image->width = uint32_t(std::lround(w * ppu)); image->height = uint32_t(std::lround(h * ppu));
        image->bgra.assign(size_t(image->width) * image->height * 4, 255);
        return image;
    }
    std::shared_ptr<live::Image> toast(const ToastContent&, float p) override { return blank(400, layout::toast_height, p); }
    std::shared_ptr<live::Image> row(const RowContent&, float p) override { return blank(layout::row_width, layout::row_inner, p); }
    std::shared_ptr<live::Image> panel(const PanelContent&, float p) override { return blank(layout::panel_width, layout::panel_height, p); }
    std::shared_ptr<live::Image> highlight(float p) override { return blank(layout::row_width, layout::row_height, p); }
    std::shared_ptr<live::Image> hint(const HintContent&, float p) override { return blank(200, layout::hint_height, p); }
};

static void pure_logic() {
    CHECK(parse_language("auto", 2) == 2u && parse_language("JA", 1) == 2u && parse_language("zh-TW", 1) == 8u);
    CHECK(parse_language("6", 1) == 6u && !parse_language("xx", 1) && !parse_language("9", 1));
    CHECK(format_unlock_time(filetime_utc(2026, 11, 2, 9, 5), true) == "2026/11/02 09:05");
    CHECK(trophy_for(0, 50) == Trophy::bronze && trophy_for(24, 50) == Trophy::bronze && trophy_for(25, 50) == Trophy::silver);
    CHECK(trophy_for(49, 50) == Trophy::silver && trophy_for(50, 50) == Trophy::gold);
    // Toast: expand + fade in, hold, fade out, done after 3.2 s.
    CHECK(toast_frame(-1).opacity == 0 && !toast_frame(-1).done);
    CHECK(toast_frame(0).opacity == 0 && toast_frame(0).reveal > 0.1f && toast_frame(0).reveal < 0.13f);
    CHECK(toast_frame(1.0).opacity == 1 && toast_frame(1.0).reveal == 1);
    CHECK(toast_frame(0.1).opacity > 0 && toast_frame(0.1).opacity < 1);
    CHECK(toast_frame(3.1).opacity < 1 && !toast_frame(3.1).done && toast_frame(3.2).done);
    // Scroll window keeps the selection visible.
    CHECK(scroll_first(0, 0, 50) == 0 && scroll_first(5, 0, 50) == 0 && scroll_first(6, 0, 50) == 1);
    CHECK(scroll_first(49, 0, 50) == 44 && scroll_first(10, 20, 50) == 10 && scroll_first(3, 0, 4) == 0);
    // Overlay placement: centred 16:9 area, height-scaled on 32:9.
    CHECK(live::overlay_scale(5120, 1440) == 2 && live::overlay_scale(1920, 1080) == 1.5f && live::overlay_scale(1280, 1024) == 1);
    live::OverlaySprite s; s.x = 640; s.y = 0; s.width = 100; s.height = 50;
    auto r = live::overlay_pixels(s, 5120, 1440);
    CHECK(r.left == 1280 + 1280 && r.top == 0 && r.right == 2560 + 200 && r.bottom == 100);
    r = live::overlay_pixels(s, 1280, 1024);  // letterboxed vertically
    CHECK(r.left == 640 && r.top == 152 && r.bottom == 202);
    s.full_screen = true; r = live::overlay_pixels(s, 5120, 1440);
    CHECK(r.left == 0 && r.right == 5120 && r.bottom == 1440);
    // Menu order: unlocked newest first (ties in table order), then locked in table order.
    auto c = synthetic(6);
    const std::map<uint32_t, uint64_t> unlocked{{103, 50}, {101, 90}, {104, 50}};
    const auto order = menu_order(c->table, unlocked);
    CHECK((order == std::vector<size_t>{1, 3, 4, 0, 2, 5}));
    CHECK(std::string(ui_text(2).title) != ui_text(1).title && std::string(ui_text(99).title) == "Achievements");
}

struct Harness {
    double t = 100;
    bool paused = false;
    std::shared_ptr<Controller> controller;
    Harness(std::shared_ptr<const Catalog> catalog, std::map<uint32_t, uint64_t> unlocked, Config config = {}, bool sound = false) {
        config.sound = sound;
        Controller::Options o; o.config = config; o.asynchronous = false;
        o.clock = [this] { return t; }; o.pause_active = [this] { return paused; };
        o.painter = [] { return std::make_unique<FakePainter>(); };
        controller = std::make_shared<Controller>(std::move(catalog), std::move(unlocked), std::move(o));
    }
    PadState pad(uint16_t buttons, int16_t ly = 0) { PadState p; p.connected = true; p.buttons = buttons; p.ly = ly; return p; }
    PadState step(uint16_t buttons, double dt = 1.0 / 60, int16_t ly = 0) { t += dt; return controller->filter(pad(buttons, ly)); }
    std::vector<live::OverlaySprite> frame(float ppu = 2) { std::vector<live::OverlaySprite> out; controller->frame(ppu, out); return out; }
};

static void notifications() {
    Harness h(synthetic(10), {});
    CHECK(h.frame().empty());
    h.controller->unlocked(103, 1000); h.controller->unlocked(105, 2000); h.controller->unlocked(999, 1);  // unknown ignored
    CHECK(h.controller->queued() == 2);
    auto f = h.frame();
    CHECK(f.size() == 1 && h.controller->showing() == 103u && h.controller->queued() == 1);
    CHECK(f[0].native && f[0].tint[3] == 0 && f[0].y == layout::toast_top);
    CHECK(std::abs(f[0].x + f[0].width / 2 - 640) < 0.01f && f[0].width == 400);  // centred
    h.t += 1.0; f = h.frame(); CHECK(f.size() == 1 && f[0].tint[3] == 1 && f[0].reveal == 1);
    h.t += 2.3; f = h.frame(); CHECK(f.empty() && !h.controller->showing());  // finished (one at a time)
    f = h.frame(); CHECK(f.size() == 1 && h.controller->showing() == 105u && h.controller->queued() == 0);
    // Opening the menu puts the visible toast back in the queue; it replays after closing.
    h.controller->open_menu();
    CHECK(h.controller->menu_open() && !h.controller->showing() && h.controller->queued() == 1);
    h.step(0); h.step(0x2000); CHECK(!h.controller->menu_open());
    h.step(0); f = h.frame(); CHECK(h.controller->showing() == 105u);
    // Notifications off: nothing shown, data still listed first in the menu.
    Config off; off.notifications = false;
    Harness q(synthetic(10), {}, off);
    q.controller->unlocked(107, 5000);
    CHECK(q.controller->queued() == 0 && q.frame().empty() && q.controller->menu_ids().front() == 107);
}

// ACH-PAUSE: packed guest 8222FA18 (bank, cue) requests, values read from the guest dialog 823EF348.
static void sounds() {
    using namespace core::ach_hooks;
    CHECK(pack_sound(16, 1) == 0x00100001u && sound_bank(pack_sound(16, 8)) == 16 && sound_cue(pack_sound(16, 8)) == 8);
    CHECK(pack_sound(18, 0) != 0 && sound_cue(pack_sound(18, 0)) == 0);  // cue 0 is representable
    const Config defaults;
    CHECK(defaults.sound_open == pack_sound(16, 1) && defaults.sound_unlock == pack_sound(16, 1));
    CHECK(defaults.sound_close == pack_sound(16, 8));
    take_sound();
    Config hot; hot.menu=MenuMode::hotkey;
    Harness h(synthetic(10), {}, hot, true);
    h.step(0x20);
    CHECK(h.controller->menu_open() && take_sound() == pack_sound(16, 1));
    h.step(0); h.step(0x2000);
    CHECK(!h.controller->menu_open() && take_sound() == pack_sound(16, 8));
    h.step(0);
    h.controller->unlocked(103, 1000); h.frame();
    CHECK(h.controller->showing() == 103u && take_sound() == pack_sound(16, 1));
    CHECK(take_sound() == 0);
    request_sound(0); CHECK(take_sound() == 0);
}

static void menu_input() {
    Harness defaults(synthetic(3), {});
    defaults.paused=true;
    CHECK(defaults.step(0x20).buttons==0x20 && !defaults.controller->menu_open());
    CHECK(defaults.frame().empty()); // The race pause no longer has a Back entry.
    Config hot; hot.menu=MenuMode::hotkey;
    Harness h(synthetic(20), {{110, 10}}, hot);
    // Back in the pause reaches the game even when achievement hotkeys are enabled.
    h.paused=true;
    auto out = h.step(0x20); CHECK(!h.controller->menu_open() && out.buttons == 0x20);
    h.step(0);
    CHECK(h.frame().empty());  // no pause screen prompt
    h.paused = false;
    out = h.step(0x20); CHECK(h.controller->menu_open() && out.buttons == 0 && out.connected);
    CHECK(h.controller->menu_ids().front() == 110 && h.controller->selection() == 0);
    // Everything is swallowed while open, including Start and A.
    out = h.step(0x10 | 0x1000); CHECK(out.buttons == 0 && h.controller->menu_open());
    h.step(0);
    // D-pad down: one step per press; held: repeat after 0.4 s then every 0.1 s.
    h.step(0x2); CHECK(h.controller->selection() == 1);
    h.step(0x2, 0.3); CHECK(h.controller->selection() == 1);
    h.step(0x2, 0.11); CHECK(h.controller->selection() == 2);
    h.step(0x2, 0.05); CHECK(h.controller->selection() == 2);
    h.step(0x2, 0.06); CHECK(h.controller->selection() == 3);
    h.step(0);
    // Left stick down also moves; up returns; clamped at the ends.
    h.step(0, 1.0 / 60, -30000); CHECK(h.controller->selection() == 4);
    h.step(0); h.step(0x1); h.step(0); h.step(0x1); CHECK(h.controller->selection() == 2);
    for (int i = 0; i < 5; ++i) { h.step(0x1); h.step(0); }
    CHECK(h.controller->selection() == 0);
    // RB pages down six rows and scrolls.
    h.step(0x200); h.step(0); CHECK(h.controller->selection() == 6 && h.controller->first_row() == 1);
    for (int i = 0; i < 30; ++i) { h.step(0x200); h.step(0); }
    CHECK(h.controller->selection() == 19 && h.controller->first_row() == 14);
    // Menu sprites: dim, panel, highlight on the selected row, six rows, scrollbar track and thumb.
    auto f = h.frame();
    CHECK(f.size() == 1 + 1 + 1 + 6 + 2);
    CHECK(f[0].full_screen && f[1].x == layout::panel_x && f[2].y == layout::list_top + 5 * layout::row_height);
    // B closes; the held B stays hidden from the game until released.
    out = h.step(0x2000); CHECK(!h.controller->menu_open() && out.buttons == 0);
    out = h.step(0x2000); CHECK(out.buttons == 0);
    out = h.step(0x2000 | 0x1000); CHECK(out.buttons == 0x1000);
    out = h.step(0); out = h.step(0x2000); CHECK(out.buttons == 0x2000);
    h.step(0);
    // Back also closes; a disconnected pad stays disconnected.
    h.step(0x20); CHECK(h.controller->menu_open()); h.step(0); h.step(0x20); CHECK(!h.controller->menu_open());
    PadState gone; out = h.controller->filter(gone); CHECK(!out.connected);
    // Hotkey mode opens anywhere; off never opens.
    Harness k(synthetic(3), {}, hot);
    k.step(0x20); CHECK(k.controller->menu_open());
    k.step(0); k.step(0x2); k.step(0); k.step(0x2); k.step(0); k.step(0x2); CHECK(k.controller->selection() == 2);
    auto kf = k.frame(); CHECK(kf.size() == 1 + 1 + 1 + 3);  // no scrollbar for three rows
    Config none; none.menu = MenuMode::off;
    Harness n(synthetic(3), {}, none); n.paused = true;
    out = n.step(0x20); CHECK(!n.controller->menu_open() && out.buttons == 0x20 && n.frame().empty());
}

// ---- real XDBF, real painter, WARP device ----
static std::shared_ptr<Catalog> real_catalog() {
    fs::path directory = CORE_ACH_IMAGE_DIR;
    if (const char* override_path = std::getenv("CORE_ACH_IMAGE_DIR")) directory = override_path;
    if (directory.empty() || !fs::is_regular_file(directory / "image.bin") ||
        !fs::is_regular_file(directory / "image.tsv") || !fs::is_regular_file(directory / "xex_header.bin")) return nullptr;
    auto xdbf = ach::read_title_xdbf_from_directory(directory);
    CHECK(xdbf);
    auto c = std::make_shared<Catalog>();
    c->table = ach::parse_achievements(*xdbf);
    c->xdbf = std::move(*xdbf);
    return c;
}
static std::shared_ptr<live::Image> load_png(const fs::path& path) {
    using Microsoft::WRL::ComPtr;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return nullptr;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) return nullptr;
    ComPtr<IWICBitmapFrameDecode> frame; decoder->GetFrame(0, &frame);
    ComPtr<IWICFormatConverter> converter; wic->CreateFormatConverter(&converter);
    converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    auto image = std::make_shared<live::Image>();
    converter->GetSize(&image->width, &image->height);
    image->bgra.resize(size_t(image->width) * image->height * 4);
    converter->CopyPixels(nullptr, image->width * 4, UINT(image->bgra.size()), image->bgra.data());
    return image;
}
struct Backdrop final : live::OverlaySource {
    std::shared_ptr<const live::Image> background;
    std::shared_ptr<Controller> controller;
    void frame(float ppu, std::vector<live::OverlaySprite>& out, float width) override {
        if (background) { live::OverlaySprite s; s.image = background; s.full_screen = true; out.push_back(s); }
        controller->frame(ppu, out, width);
    }
};
static live::Image render(std::shared_ptr<live::OverlaySource> source, uint32_t w, uint32_t h, bool dump_check = false) {
    live::Options options; options.warp = true; options.window = false; options.vsync = false; options.width = w; options.height = h;
    options.overlay = std::move(source);
    live::Device device(options);
    device.end_frame(1, 0, 0, dump_check); device.drain(); device.poll();
    auto out = device.readback(true);
    if (dump_check) {
        // The frame dump is taken before the overlay: it must not contain any overlay pixel (black frame here).
        auto dumps = device.take_dumps();
        CHECK(dumps.size() == 1);
        uint64_t lit = 0; for (size_t i = 0; i < dumps[0].second.bgra.size(); i += 4) lit += dumps[0].second.bgra[i + 2] > 8;
        CHECK(lit == 0);
    }
    return out;
}
static uint64_t lit_pixels(const live::Image& image) {
    uint64_t lit = 0; for (size_t i = 0; i < image.bgra.size(); i += 4) lit += (image.bgra[i] | image.bgra[i + 1] | image.bgra[i + 2]) > 24;
    return lit;
}

static int real_rendering(const fs::path& out_dir, const fs::path& background_png) {
    auto catalog = real_catalog();
    if (!catalog) { std::cout << "SKIP achievement_ui private image: set CORE_ACH_IMAGE_DIR to a prepared image directory\n"; return 77; }
    CHECK(catalog->table.items.size() == 50 && !catalog->icon(catalog->table.items[0].image_id).empty());
    // Painter smoke test: sizes follow the pixel scale; text and icons put pixels down.
    auto painter = make_painter();
    const auto& first = catalog->table.items[0];
    auto toast = painter->toast({ui_text(1).unlocked, first.label.get(1), catalog->icon(first.image_id), 1}, 2);
    CHECK(toast->height == uint32_t(layout::toast_height * 2) && toast->width >= uint32_t(layout::toast_min_width * 2));
    uint64_t opaque = 0; for (size_t i = 3; i < toast->bgra.size(); i += 4) opaque += toast->bgra[i] > 200;
    CHECK(opaque > toast->bgra.size() / 4 / 2);
    auto row = painter->row({"Name", "Description", "2026/11/02 12:00", catalog->icon(first.image_id), true, 1}, 1.5f);
    CHECK(row->width == uint32_t(std::lround(layout::row_width * 1.5f)) && row->height == uint32_t(layout::row_inner * 1.5f));
    auto ja = painter->toast({ui_text(2).unlocked, first.label.get(2), catalog->icon(first.image_id), 2}, 1);
    CHECK(ja->width >= uint32_t(layout::toast_min_width));

    // Scenes through the real overlay pipeline (WARP device, overlay after the dump point).
    std::map<uint32_t, uint64_t> unlocked;
    const uint32_t ids[] = {6, 11, 12, 15, 20, 31, 40, 59};
    for (size_t i = 0; i < std::size(ids); ++i) unlocked[ids[i]] = filetime_utc(2026, 10, 20 + int(i), 18, int(10 + i * 5));
    auto background = background_png.empty() ? nullptr : load_png(background_png);
    struct Scene { const char* name; uint32_t language; int kind; };  // kind 0 toast, 1 menu, 2 pause prompt
    const Scene scenes[] = {{"notification-en", 1, 0}, {"menu-en", 1, 1}, {"notification-ja", 2, 0}, {"menu-ja", 2, 1}};
    for (const auto& scene : scenes) {
        double t = 50;
        bool paused = scene.kind != 0;
        Controller::Options o; o.config.language = scene.language; o.config.sound = false; o.asynchronous = false;
        o.clock = [&t] { return t; }; o.pause_active = [&paused] { return paused; };
        auto controller = std::make_shared<Controller>(catalog, unlocked, std::move(o));
        if (scene.kind == 0) {
            controller->unlocked(13, filetime_utc(2026, 11, 2, 9, 30));
            std::vector<live::OverlaySprite> warm; controller->frame(background ? 2.0f : 1.5f, warm);  // starts the toast
            t += 1.0;
        } else if (scene.kind == 1) {
            controller->open_menu();
            PadState p; p.connected = true;
            p.buttons = 0; controller->filter(p);
            for (int i = 0; i < 10; ++i) { p.buttons = 0x2; controller->filter(p); p.buttons = 0; controller->filter(p); }
            t += 1.0;
        }
        auto source = std::make_shared<Backdrop>(); source->background = background; source->controller = controller;
        const uint32_t w = background ? background->width : 1920, h = background ? background->height : 1080;
        auto image = render(source, w, h, scene.kind == 0);
        CHECK(lit_pixels(image) > 1000);
        if (!out_dir.empty()) {
            fs::create_directories(out_dir);
            const auto file = out_dir / (std::string(scene.name) + ".png");
            live::write_png(file, image);
            std::cout << "wrote " << file.string() << " " << image.width << "x" << image.height << "\n";
        }
    }
    std::cout << "achievement_ui private image passed\n";
    return 0;
}

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) != "--logic-only") {
            const int first = std::string_view(argv[1]) == "--private-image" ? 2 : 1;
            CHECK(argc <= first + 2);
            return real_rendering(argc > first ? fs::path(argv[first]) : fs::path(),
                                  argc > first + 1 ? fs::path(argv[first + 1]) : fs::path());
        }
        CHECK(argc <= 2);
        pure_logic();
        notifications();
        menu_input();
        sounds();
        std::cout << "achievement_ui passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "achievement_ui FAILED: " << error.what() << "\n";
        return 1;
    }
}
