// SPDX-License-Identifier: GPL-3.0-or-later
// BOOT2 tests: switch parsing, synthetic necessary-set files and rejections, their boot split, the
// opening-movie skip hold, the progress panel timeline/texts/language, the panel overlay source with a fake painter
// and the real DirectWrite painter through the WARP overlay pipeline.
//   live_boot2_test [<local boot2-order.log> [<png output directory> [background png]]]
// No input is needed; a supplied local order also checks membership in its adjacent shipped.manifest.
#include "boot_overlay.h"
#include "live/boot2.h"
#include "live/device.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string("line ") + std::to_string(__LINE__) + ": " #x); } while (0)
namespace fs = std::filesystem;
using namespace core;
using namespace core::live;

template <class F> static bool rejects(F f) { try { f(); } catch (const std::exception&) { return true; } return false; }

static void flags() {
    CHECK(boot2::parse_flags("all") == boot2::all && boot2::parse_flags("none") == 0 && boot2::parse_flags("off") == 0);
    CHECK(boot2::parse_flags("necessary") == boot2::necessary && boot2::parse_flags("movie_hold,necessary") == boot2::all);
    CHECK(rejects([] { boot2::parse_flags("necessary,"); }) && rejects([] { boot2::parse_flags("bogus"); }) && rejects([] { boot2::parse_flags(""); }));
}

static std::string key_hex(unsigned n) {
    // A valid draw key: topology 1, one sample, everything else zero apart from a distinguishing vs hash.
    PipelineKey k{}; k.vs = 0x1000 + n; k.ps = 0x2000 + n; k.topology = 1; k.samples = 1; k.vs_options = 9; k.ps_options = 9;
    return pso_hex(k);
}
static std::string order_line(uint64_t frame, unsigned n) {
    return "frame=" + std::to_string(frame) + " key=" + key_hex(n) + " id=pso-" + std::to_string(n) + " phase=boot source=draw\n";
}

static BootOrder listed_order(const BootOrder& order, const PsoManifest& manifest) {
    return boot_order_filter(order, [&](const BootOrderEntry& e) {
        return e.copy ? manifest.copies.contains(e.copy_key) : manifest.keys.contains(e.key);
    });
}

static void order() {
    // Invented keys/times exercise disk input, manifest membership and head/tail order without game records.
    const auto order_path = fs::temp_directory_path() / ("boot2-synthetic-" + std::to_string(GetCurrentProcessId()) + ".log");
    auto manifest_path = order_path; manifest_path.replace_extension(".manifest");
    CHECK(!fs::exists(order_path) && !fs::exists(manifest_path));
    const CopyKey copy{28, 0};
    const auto text = "# sfr boot2 order v1 first_race_frame=500 movie_frame=140 head=2 entries=4\n"
        + order_line(10, 17) + order_line(90, 4)
        + "frame=180 key=" + pso_hex(copy_log_key(copy)) + " id=copy-28-0 phase=boot source=blit\n"
        + order_line(450, 29);
    PsoManifest fixture;
    for (unsigned n : {17u, 4u, 29u}) fixture.add(pso_unhex(key_hex(n)), pso_boot);
    fixture.add(copy, pso_boot);
    write_pso_file(order_path, {reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    write_pso_file(manifest_path, encode_manifest(fixture));
    const auto disk_order = read_boot_order(order_path);
    auto manifest = read_manifest(manifest_path);
    CHECK(fs::remove(order_path) && fs::remove(manifest_path));
    CHECK(disk_order.entries.size() == 4 && disk_order.head == 2 && disk_order.first_race_frame == 500 && disk_order.movie_frame == 140);
    CHECK(disk_order.entries[0].key.vs == 0x1011 && disk_order.entries[1].key.vs == 0x1004);
    CHECK(disk_order.entries[2].copy && disk_order.entries[2].copy_key == copy && disk_order.entries[3].key.vs == 0x101d);
    CHECK(disk_order.entries.front().frame == 10 && disk_order.entries.back().frame == 450);
    for (size_t i = 1; i < disk_order.entries.size(); ++i) CHECK(disk_order.entries[i - 1].frame <= disk_order.entries[i].frame);
    CHECK(disk_order.entries[disk_order.head - 1].frame < disk_order.movie_frame + 30 && disk_order.entries[disk_order.head].frame >= disk_order.movie_frame + 30);
    CHECK(disk_order.entries.back().frame < disk_order.first_race_frame);
    const auto listed = listed_order(disk_order, manifest);
    CHECK(listed.entries.size() == disk_order.entries.size() && listed.head == disk_order.head);
    manifest.keys.erase(pso_unhex(key_hex(17))); manifest.copies.erase(copy);
    const auto missing = listed_order(disk_order, manifest);
    CHECK(missing.entries.size() == 2 && missing.head == 1 && missing.entries[0].key.vs == 0x1004 && missing.entries[1].key.vs == 0x101d);
    // Synthetic: order is kept exactly (not the manifest's sorted set order).
    const std::string header = "# sfr boot2 order v1 first_race_frame=900 movie_frame=600 head=2 entries=3\n";
    const auto o = parse_boot_order(header + order_line(1, 9) + order_line(5, 3) + "# note\n" + order_line(700, 1));
    CHECK(o.entries.size() == 3 && o.head == 2 && o.entries[0].key.vs == 0x1009 && o.entries[1].key.vs == 0x1003 && o.entries[2].key.vs == 0x1001);
    {
        PipelineKey c = copy_log_key(CopyKey{41, 1});
        const auto line = "frame=800 key=" + pso_hex(c) + " id=copy-41-1 phase=boot source=blit\n";
        const auto with_copy = parse_boot_order(header + order_line(1, 9) + order_line(5, 3) + line);
        CHECK(with_copy.entries[2].copy && with_copy.entries[2].copy_key == (CopyKey{41, 1}));
    }
    CHECK(rejects([&] { parse_boot_order(order_line(1, 1)); }));                                        // no header
    CHECK(rejects([&] { parse_boot_order(header + order_line(5, 1) + order_line(1, 2)); }));            // not first-use order
    CHECK(rejects([&] { parse_boot_order(header + order_line(1, 1) + order_line(2, 1)); }));            // duplicate
    CHECK(rejects([&] { parse_boot_order(header + order_line(1, 1)); }));                               // head > entries
    CHECK(rejects([&] { parse_boot_order(header + header + order_line(1, 1) + order_line(2, 2)); }));   // two headers
    CHECK(rejects([&] { parse_boot_order(header + "frame=1 key=00 id=x phase=boot source=draw\n" + order_line(2, 2)); }));
    // Split: boot waits for the order's head with the movie hold on; CORE_BOOT2_HEAD sets another head, "off" the whole set;
    // necessary alone always waits for everything; off waits for nothing new.
    auto split = boot_split(o, boot2::all);
    CHECK(split.wait.size() == 3 && split.tail.empty());
    split = boot_split(o, boot2::all, 2);
    CHECK(split.wait.size() == 2 && split.tail.size() == 1 && split.tail[0].key.vs == 0x1001);
    split = boot_split(o, boot2::all, 99);
    CHECK(split.wait.size() == 3 && split.tail.empty());
    split = boot_split(o, boot2::all, 0);
    CHECK(split.wait.empty() && split.tail.size() == 3);
    split = boot_split(o, boot2::necessary);
    CHECK(split.wait.size() == 3 && split.tail.empty());
    split = boot_split(o, boot2::necessary, 2);
    CHECK(split.wait.size() == 3 && split.tail.empty());
    split = boot_split(o, boot2::movie_hold);
    CHECK(split.wait.empty() && split.tail.empty());
    _putenv_s("CORE_BOOT2_HEAD", "7"); CHECK(boot2_head_config(3) == size_t(7));
    _putenv_s("CORE_BOOT2_HEAD", "off"); CHECK(!boot2_head_config(3));
    _putenv_s("CORE_BOOT2_HEAD", "x"); CHECK(rejects([] { boot2_head_config(3); }));
    _putenv_s("CORE_BOOT2_HEAD", ""); CHECK(boot2_head_config(3) == size_t(3));
    // Filter: only manifest-listed entries remain; the head shrinks with them; nothing listed -> empty.
    const auto f = boot_order_filter(o, [](const BootOrderEntry& e) { return e.key.vs != 0x1009; });
    CHECK(f.entries.size() == 2 && f.head == 1 && f.entries[0].key.vs == 0x1003);
    CHECK(boot_order_filter(o, [](const BootOrderEntry&) { return false; }).entries.empty());
}

static void movie_hold() {
    using boot2::MovieSkipGate;
    constexpr uint16_t start = 0x10, a = 0x1000, up = 0x1;
    {
        MovieSkipGate g;
        CHECK(g.filter(start | up, 0, true, true, false) == (start | up));  // no movie playing: untouched
        g.movie_call(1.0);
        CHECK(g.filter(start | a | up, 1.1, true, true, false) == up);       // held: skip buttons masked, D-pad kept
        CHECK(g.holding() && g.blocked() == 1);
        CHECK(g.filter(start | up, 1.5, true, true, false) == up);           // movie calls stopped (> 0.3 s): hold over, START still held
        CHECK(g.filter(0, 1.6, true, true, false) == 0 && g.filter(start, 1.7, true, true, false) == start);  // released, new press passes
        bool expired = true; CHECK(g.take_release(expired) && !expired);
    }
    {
        MovieSkipGate g; g.movie_call(0);
        CHECK(g.filter(start, 0.1, true, true, false) == 0);
        g.movie_call(0.2);
        CHECK(g.filter(start, 0.25, true, true, true) == 0);   // ready, but START still held from the hold: stays masked
        g.movie_call(0.3);
        CHECK(g.filter(0, 0.35, true, true, true) == 0);       // released
        g.movie_call(0.4);
        CHECK(g.filter(start, 0.45, true, true, true) == start);  // a fresh press skips
        bool expired = true; CHECK(g.take_release(expired) && !expired && !g.take_release(expired));
    }
    {
        MovieSkipGate g; g.movie_call(0);
        CHECK(g.filter(start, 0.1, false, true, false) == start);  // movie_hold off
        CHECK(g.filter(start, 0.1, true, false, false) == start);  // not armed (warm launch, no tail)
        CHECK(g.filter(start, 0.1, true, true, true) == start);    // already ready
    }
    {
        MovieSkipGate g; double t = 0;
        for (; t < MovieSkipGate::max_hold_s - 0.05; t += 0.1) { g.movie_call(t); CHECK(g.filter(start, t, true, true, false) == 0); }
        g.movie_call(MovieSkipGate::max_hold_s + 0.1);
        CHECK(g.filter(0, MovieSkipGate::max_hold_s + 0.1, true, true, false) == 0);
        bool expired = false; CHECK(g.take_release(expired) && expired);  // the safety limit ends the hold
        CHECK(g.filter(start, MovieSkipGate::max_hold_s + 0.2, true, true, false) == start);
    }
}

static void timeline_and_text() {
    using boot2::PanelTimeline;
    { // The total grows as shaders are queued; the percentage shown never goes back.
        PanelTimeline t; t.update(0, 100, 50);
        CHECK(t.update(1, 100, 50).percent == 50 && t.update(2, 200, 60).percent == 50 && t.update(3, 200, 150).percent == 75);
    }
    { // Only real compiles show the panel: a warm launch that loads everything from the library never does.
        boot2::Progress p; p.total = 100; p.done = 30;
        CHECK(boot2::panel_progress(p) == (std::pair<uint32_t, uint32_t>{0, 0}));
        p.compiling = true;
        CHECK(boot2::panel_progress(p) == (std::pair<uint32_t, uint32_t>{100, 30}));
    }
    {   // Warm launch: everything settles before the appear delay: never shown.
        PanelTimeline t;
        CHECK(!t.update(0, 100, 10).visible && !t.update(0.3, 100, 100).visible && t.finished() && !t.update(5, 100, 100).visible);
    }
    {   // Nothing to do: never shown.
        PanelTimeline t; CHECK(!t.update(0, 0, 0).visible && !t.update(10, 0, 0).visible);
    }
    {
        PanelTimeline t;
        CHECK(!t.update(0, 200, 0).visible);
        CHECK(!t.update(0.09, 200, 10).visible);
        auto v = t.update(0.1, 200, 20); CHECK(v.visible && v.opacity == 0 && v.percent == 10 && !v.complete);
        v = t.update(0.225, 200, 126); CHECK(std::fabs(v.opacity - 0.5f) < 1e-4f && v.percent == 63);
        v = t.update(2, 200, 199); CHECK(v.opacity == 1 && v.percent == 99);  // never 100 % before done
        v = t.update(3, 200, 200); CHECK(v.visible && v.complete && v.opacity == 1 && v.percent == 100);
        v = t.update(4.49, 200, 200); CHECK(v.visible && v.opacity == 1);
        v = t.update(4.7, 200, 200); CHECK(v.visible && v.opacity > 0.4f && v.opacity < 0.6f);
        v = t.update(4.91, 200, 200); CHECK(!v.visible && t.finished());
        CHECK(!t.update(9, 300, 0).visible);  // later work (course loads use the gate overlay) does not reopen it
    }
    CHECK(PanelTimeline::percent(3, 1) == 33 && PanelTimeline::percent(1000, 999) == 99 && PanelTimeline::percent(0, 0) == 100);
    boot2::PanelView running; running.visible = true; running.percent = 63;
    boot2::PanelView complete; complete.visible = true; complete.complete = true;
    CHECK(boot2::panel_text(boot2::Language::zh_tw, running) == "\xE6\xBA\x96\xE5\x82\x99\xE4\xB8\xAD 63%");           // 準備中 63%
    CHECK(boot2::panel_text(boot2::Language::zh_tw, complete) == "\xE7\xB7\xA8\xE8\xAD\xAF\xE5\xAE\x8C\xE6\x88\x90");  // 編譯完成
    CHECK(boot2::panel_text(boot2::Language::ja, running) == "\xE6\xBA\x96\xE5\x82\x99\xE4\xB8\xAD 63%");
    CHECK(boot2::panel_text(boot2::Language::en, running) == "Preparing 63%" && boot2::panel_text(boot2::Language::en, complete) == "Compilation complete");
    for (auto l : {boot2::Language::en, boot2::Language::ja, boot2::Language::zh_tw})
        CHECK(boot2::panel_text(l, running).find("skip") == std::string::npos);  // no "can skip" hint
    // Language: Windows display language, override.
    using boot2::Language;
    CHECK(boot2::language_from_langid(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL)) == Language::zh_tw);
    CHECK(boot2::language_from_langid(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG)) == Language::zh_tw);
    CHECK(boot2::language_from_langid(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED)) == Language::en);
    CHECK(boot2::language_from_langid(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT)) == Language::ja);
    CHECK(boot2::language_from_langid(MAKELANGID(LANG_GERMAN, SUBLANG_DEFAULT)) == Language::en);
    Language l{};
    CHECK(boot2::parse_language("auto", MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT), l) && l == Language::ja);
    CHECK(boot2::parse_language("ZH-TW", MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT), l) && l == Language::zh_tw);
    CHECK(boot2::parse_language("en", MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT), l) && l == Language::en);
    CHECK(!boot2::parse_language("fr", 0, l));
    // Layout: top right inside the 16:9 title-safe area.
    using namespace boot2::layout;
    CHECK(panel_x + panel_width <= 1280 - 64 && panel_y >= 36 && bar_x >= panel_x && bar_x + bar_width <= panel_x + panel_width);
    CHECK(bar_y + bar_height <= panel_y + panel_height);
}

struct FakePainter final : ach_ui::Painter {
    std::vector<std::string>* texts;
    explicit FakePainter(std::vector<std::string>* t) : texts(t) {}
    static std::shared_ptr<live::Image> blank(float w, float h, float ppu) {
        auto image = std::make_shared<live::Image>();
        image->width = uint32_t(std::lround(w * ppu)); image->height = uint32_t(std::lround(h * ppu));
        image->bgra.assign(size_t(image->width) * image->height * 4, 255);
        return image;
    }
    std::shared_ptr<live::Image> toast(const ach_ui::ToastContent&, float p) override { return blank(1, 1, p); }
    std::shared_ptr<live::Image> row(const ach_ui::RowContent&, float p) override { return blank(1, 1, p); }
    std::shared_ptr<live::Image> panel(const ach_ui::PanelContent&, float p) override { return blank(1, 1, p); }
    std::shared_ptr<live::Image> highlight(float p) override { return blank(1, 1, p); }
    std::shared_ptr<live::Image> hint(const ach_ui::HintContent&, float p) override { return blank(1, 1, p); }
    std::shared_ptr<live::Image> boot_panel(const ach_ui::BootPanelContent& c, float p) override {
        texts->push_back(c.text); return blank(c.width, c.height, p);
    }
};

static void panel_source() {
    std::vector<std::string> texts;
    double t = 0; uint32_t total = 100, done = 0;
    boot_ui::BootOverlay::Options o;
    o.language = boot2::Language::zh_tw; o.asynchronous = false;
    o.clock = [&] { return t; }; o.progress = [&] { return std::pair{total, done}; };
    o.painter = [&] { return std::make_unique<FakePainter>(&texts); };
    boot_ui::BootOverlay overlay(std::move(o));
    std::vector<OverlaySprite> out;
    overlay.frame(2, out); CHECK(out.empty());
    t = 2; done = 63; overlay.frame(2, out);
    CHECK(out.size() == 3 && overlay.last_text() == "\xE6\xBA\x96\xE5\x82\x99\xE4\xB8\xAD 63%");
    CHECK(out[0].native && out[0].image && out[0].image->width == uint32_t(boot2::layout::panel_width * 2));
    CHECK(out[0].x == boot2::layout::panel_x && out[0].y == boot2::layout::panel_y);
    CHECK(!out[1].image && out[1].width == boot2::layout::bar_width && std::fabs(out[2].width - boot2::layout::bar_width * 0.63f) < 1e-3f);
    // The same text is not rasterised again; a new percentage is.
    out.clear(); overlay.frame(2, out); CHECK(texts.size() == 1);
    done = 64; out.clear(); overlay.frame(2, out); CHECK(texts.size() == 2);
    done = 100; out.clear(); overlay.frame(2, out);
    CHECK(overlay.last_view().complete && overlay.last_text() == "\xE7\xB7\xA8\xE8\xAD\xAF\xE5\xAE\x8C\xE6\x88\x90" && out.size() == 3);
    CHECK(out[2].width == boot2::layout::bar_width);
    t = 2 + boot2::PanelTimeline::complete_hold + boot2::PanelTimeline::fade_out + 0.01;
    out.clear(); overlay.frame(2, out); CHECK(out.empty());
    // Composite registry: extra sources are drawn before the primary one.
    struct Mark final : OverlaySource {
        float id; explicit Mark(float i) : id(i) {}
        void frame(float, std::vector<OverlaySprite>& o, float width) override { OverlaySprite s; s.x = id; s.width = width; o.push_back(s); }
    };
    set_overlay_source(std::make_shared<Mark>(1.0f));
    add_overlay_source(std::make_shared<Mark>(2.0f));
    std::vector<OverlaySprite> both; live::overlay_source()->frame(1, both, 3840);
    CHECK(both.size() == 2 && both[0].x == 2.0f && both[1].x == 1.0f);
    CHECK(both[0].width == 3840 && both[1].width == 3840);
    set_overlay_source(nullptr);
    both.clear(); live::overlay_source()->frame(1, both); CHECK(both.size() == 1 && both[0].x == 2.0f);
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
struct Backdrop final : OverlaySource {
    std::shared_ptr<const live::Image> background;
    std::shared_ptr<boot_ui::BootOverlay> panel;
    void frame(float ppu, std::vector<OverlaySprite>& out, float width) override {
        if (background) { OverlaySprite s; s.image = background; s.full_screen = true; out.push_back(s); }
        else { OverlaySprite s; s.full_screen = true; s.tint = {0.05f, 0.08f, 0.14f, 1}; out.push_back(s); }
        panel->frame(ppu, out, width);
    }
};
static live::Image render(std::shared_ptr<OverlaySource> source, uint32_t w, uint32_t h) {
    live::Options options; options.warp = true; options.window = false; options.vsync = false; options.width = w; options.height = h;
    options.overlay = std::move(source);
    live::Device device(options);
    device.end_frame(1, 0, 0, false); device.drain(); device.poll();
    return device.readback(true);
}

// Real DirectWrite painter through the WARP overlay pipeline; optional PNG mock-ups.
static void real_rendering(const fs::path& out_dir, const fs::path& background_png) {
    auto painter = ach_ui::make_painter();
    for (auto l : {boot2::Language::en, boot2::Language::ja, boot2::Language::zh_tw}) {
        boot2::PanelView v; v.visible = true; v.percent = 63;
        auto image = painter->boot_panel({boot2::panel_text(l, v), boot_ui::painter_language(l), false, boot2::layout::panel_width,
                                          boot2::layout::panel_height}, 2);
        CHECK(image && image->width == uint32_t(boot2::layout::panel_width * 2) && image->height == uint32_t(boot2::layout::panel_height * 2));
        uint64_t bright = 0; for (size_t i = 0; i < image->bgra.size(); i += 4) bright += image->bgra[i] > 200;
        CHECK(bright > 200);  // text pixels
    }
    auto background = background_png.empty() ? nullptr : load_png(background_png);
    struct Scene { const char* name; boot2::Language language; uint32_t done; uint32_t width, height; };
    const Scene scenes[] = {
        {"boot2-panel-zh-tw-63", boot2::Language::zh_tw, 63, 1920, 1080}, {"boot2-panel-zh-tw-complete", boot2::Language::zh_tw, 100, 1920, 1080},
        {"boot2-panel-ja-63", boot2::Language::ja, 63, 1920, 1080},       {"boot2-panel-en-63", boot2::Language::en, 63, 1920, 1080},
        {"boot2-panel-zh-tw-63-ultrawide", boot2::Language::zh_tw, 63, 5120, 1440},
    };
    for (const auto& scene : scenes) {
        double t = 0; uint32_t done = 0;
        boot_ui::BootOverlay::Options o; o.language = scene.language; o.asynchronous = false;
        o.clock = [&] { return t; }; o.progress = [&] { return std::pair<uint32_t, uint32_t>{100, done}; };
        auto panel = std::make_shared<boot_ui::BootOverlay>(std::move(o));
        std::vector<OverlaySprite> warm; panel->frame(1, warm);  // start the timeline
        t = 0.2; done = 50; panel->frame(1, warm);                // appears after the 0.1 s delay
        if (scene.done == 100) { t = 2; done = 100; panel->frame(1, warm); t = 2.5; }  // inside the 1.5 s "complete" hold
        else { done = scene.done; t = 3; }
        auto source = std::make_shared<Backdrop>(); source->background = background; source->panel = panel;
        const uint32_t w = background && scene.width == 1920 ? background->width : scene.width;
        const uint32_t h = background && scene.width == 1920 ? background->height : scene.height;
        auto image = render(source, w, h);
        // The panel sits in the top-right of the centred 16:9 area.
        const float s = overlay_scale(w, h), ox = (float(w) - 1280 * s) / 2;
        const auto px = uint32_t(ox + (boot2::layout::panel_x + boot2::layout::panel_width - 12) * s);
        const auto py = uint32_t((boot2::layout::panel_y + 6) * s);
        const auto* pixel = &image.bgra[(size_t(py) * w + px) * 4];
        CHECK(pixel[0] < 60 && pixel[1] < 60);  // dark panel fill over the backdrop
        if (!out_dir.empty()) {
            fs::create_directories(out_dir);
            const auto file = out_dir / (std::string(scene.name) + ".png");
            live::write_png(file, image);
            std::cout << "wrote " << file.string() << " " << image.width << "x" << image.height << "\n";
        }
    }
}

static void metadata_absent() {
    const auto root = fs::temp_directory_path() / ("boot2-absent-" + std::to_string(GetCurrentProcessId()));
    CHECK(fs::create_directory(root));
    for (const auto& [name, file] : {
        std::pair{"CORE_PSO_MANIFEST_SHIPPED", "shipped.manifest"}, {"CORE_PSO_MANIFEST", "local.manifest"},
        {"CORE_BOOT2_ORDER", "boot2-order.log"}, {"CORE_SHADER_ASSET_INDEX_SHIPPED", "shader-assets.index"},
        {"CORE_SHADER_ASSET_INDEX_LOCAL", "assets.index"}, {"CORE_SHADER_CACHE", "shader.cache"},
        {"CORE_PSO_LIBRARY", "live.psolib"}, {"CORE_PSO_GAP_FILE", "gaps.log"}})
        CHECK(_putenv_s(name, (root / file).string().c_str()) == 0);
    for (const auto& [name, value] : {
        std::pair{"CORE_LIVE_L4B", "all"}, {"CORE_LIVE_BOOT1", "all"}, {"CORE_LIVE_PSO1", "all"},
        {"CORE_LIVE_BOOT2", "all"}, {"CORE_LIVE_PSO_WARM", "on"}, {"CORE_LIVE_LOADHOOK", "on"},
        {"CORE_SHADER_ASSET_INDEX", "on"}, {"CORE_LIVE_BOOT_TRANSLATE", "1"}, {"CORE_LIVE_PSO_RECORD", "off"}})
        CHECK(_putenv_s(name, value) == 0);
    {
        Options options; options.warp = true; options.window = options.vsync = false;
        options.width = 128; options.height = 72; options.debug = 0; options.asset_root = root / "missing-game-files";
        Device device(options);
        size_t calls = 0;
        device.prepare([&](size_t done, size_t total, double) { CHECK(done == 0 && total == 0); ++calls; });
        CHECK(calls > 0);
        const auto& progress = boot2::progress();
        CHECK(progress.total == 0 && progress.done == 0 && progress.necessary_total == 0 && !progress.armed && progress.necessary_ready);
        device.pso_phase(2);
        const auto status = device.pso_status();
        CHECK(status && status->total == 0 && status->pending == 0 && status->failed == 0);
    }
    CHECK(!fs::exists(root / "assets.index") && !fs::exists(root / "shader-assets.index"));
    const auto saved = read_manifest(root / "local.manifest");
    CHECK(saved.keys.empty() && saved.copies.empty());
    fs::remove_all(root); // This test created the previously absent directory above.
}

int main(int argc, char** argv) {
    try {
        flags();
        order();
        if (argc > 1) {
            const fs::path local_order = argv[1], local_manifest = local_order.parent_path() / "shipped.manifest";
            if (!fs::exists(local_order) || !fs::exists(local_manifest)) {
                std::cout << "SKIP: local boot order and adjacent shipped.manifest are required for the supplied input\n";
                return 77;
            }
            const auto local = read_boot_order(local_order);
            const auto listed = listed_order(local, read_manifest(local_manifest));
            std::cout << "boot2 local order listed in manifest: " << listed.entries.size() << "/" << local.entries.size() << " head " << listed.head << std::endl;
            CHECK(!local.entries.empty() && listed.entries.size() == local.entries.size());
        }
        movie_hold();
        timeline_and_text();
        panel_source();
        real_rendering(argc > 2 ? fs::path(argv[2]) : fs::path(), argc > 3 ? fs::path(argv[3]) : fs::path());
        metadata_absent(); // Last: its cache paths and feature settings belong only to this test process.
        std::cout << "live_boot2 passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "live_boot2 FAILED: " << error.what() << "\n";
        return 1;
    }
}
