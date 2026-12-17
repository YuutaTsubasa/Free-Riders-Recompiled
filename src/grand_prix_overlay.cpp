#include "grand_prix_overlay.h"
#include "overlay_canvas.h"
#include "screen_overlay.h"
#include "font_text_patch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace sfr {
const GrandPrixTexts& grand_prix_texts(uint32_t xbox_language) {
    static const GrandPrixTexts texts[] = {
        {"World Grand Prix", "Standard Cup", "Expert Cup", "Race all 8 courses back to back.",
         "Race all 8 expert courses back to back.", "Race %u of %u", "Standings", "Final Standings", "pts", "YOU", "Choose",
         "Cancel", "Next race", "Finish"},
        {"ワールドグランプリ", "スタンダードカップ", "エキスパートカップ", "全8コースを続けて走ろう。",
         "全8エキスパートコースを続けて走ろう。", "第%uレース / 全%uレース", "順位", "最終順位", "pt", "YOU", "決定",
         "キャンセル", "次のレースへ", "終了"},
        {"Weltmeisterschaft", "Standard-Cup", "Experten-Cup", "Fahre alle 8 Strecken nacheinander.",
         "Fahre alle 8 Experten-Strecken nacheinander.", "Rennen %u von %u", "Wertung", "Endwertung", "Pkt.", "DU",
         "Auswählen", "Abbrechen", "Nächstes Rennen", "Beenden"},
        {"World Grand Prix", "Coupe standard", "Coupe expert", "Enchaînez les 8 circuits.",
         "Enchaînez les 8 circuits expert.", "Course %u sur %u", "Classement", "Classement final", "pts", "VOUS",
         "Choisir", "Annuler", "Course suivante", "Terminer"},
        {"World Grand Prix", "Copa estándar", "Copa experto", "Corre los 8 circuitos seguidos.",
         "Corre los 8 circuitos expertos seguidos.", "Carrera %u de %u", "Clasificación", "Clasificación final", "pts", "TÚ",
         "Elegir", "Cancelar", "Siguiente carrera", "Terminar"},
        {"Gran Premio Mondiale", "Coppa standard", "Coppa esperto", "Corri tutti gli 8 percorsi di fila.",
         "Corri tutti gli 8 percorsi esperto di fila.", "Gara %u di %u", "Classifica", "Classifica finale", "pt", "TU",
         "Scegli", "Annulla", "Gara successiva", "Fine"},
    };
    return texts[xbox_language >= 1 && xbox_language <= 6 ? xbox_language - 1 : 0];
}

const char* grand_prix_character_name(uint32_t character) {
    // Until the game has read its menu texts: the English names, in the
    // order the menu texts list them (grand_prix::name_text).
    static const char* const names[] = {"Sonic",  "Tails",  "Knuckles", "Jet",      "Wave",       "Storm",
                                        "Amy",    "Cream",  "Vector",   "Shadow",   "Rouge",      "E-10000G",
                                        "E-10000B", "Blaze", "Silver",  "Dr. Eggman", "Metal Sonic", "Avatar"};
    const auto text = grand_prix::name_text(character);
    return text && *text < std::size(names) ? names[*text] : "Rider";
}

std::string grand_prix_place_text(uint32_t place, uint32_t xbox_language) {
    const uint32_t n = place + 1;
    char text[16];
    if (xbox_language == 2) {
        std::snprintf(text, sizeof text, "%u位", unsigned(n));
    } else if (xbox_language <= 1 || xbox_language > 6) {
        const char* suffix = (n % 100 >= 11 && n % 100 <= 13) ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th";
        std::snprintf(text, sizeof text, "%u%s", unsigned(n), suffix);
    } else {
        std::snprintf(text, sizeof text, "%u.", unsigned(n));
    }
    return text;
}

namespace {
constexpr uint16_t pad_up = 0x0001, pad_down = 0x0002, pad_start = 0x0010, pad_back = 0x0020, pad_a = 0x1000, pad_b = 0x2000;
constexpr int key_enter = 0x0D, key_escape = 0x1B, key_up = 0x26, key_down = 0x28;

// The look of the game's menus: blue bars leaning right with a gloss on
// their upper half, white letters with a soft shadow, yellow for what is
// picked, gold / silver / bronze for the first three.
const OverlayColor bar_top = overlay_rgb(0x2C86EC, 0.94f), bar_bottom = overlay_rgb(0x0B3E9E, 0.94f);
const OverlayColor picked_top = overlay_rgb(0x52D0FF), picked_bottom = overlay_rgb(0x0A78D2);
const OverlayColor title_top = overlay_rgb(0x123A86, 0.96f), title_bottom = overlay_rgb(0x06194A, 0.96f);
const OverlayColor gloss = overlay_rgb(0xFFFFFF, 0.22f), gloss_clear = overlay_rgb(0xFFFFFF, 0.02f);
const OverlayColor sonic_yellow = overlay_rgb(0xFFD21E), white = overlay_rgb(0xFFFFFF), soft = overlay_rgb(0xCFE3FF);
const OverlayColor gold = overlay_rgb(0xFFD21E), silver = overlay_rgb(0xDCE6F2), bronze = overlay_rgb(0xF0A060);
const OverlayColor shadow = overlay_rgb(0x000A28, 0.55f);
constexpr float page_w = 1280, page_h = 720;  // the pages' own units; scaled to the screen's height
}  // namespace

struct GrandPrixOverlay::Impl {
    mutable std::mutex mutex;
    uint32_t language = 1;
    Host host;
    Page page = Page::none;
    bool closing = false;
    int selected = 0;  // the cup choice: 0 standard, 1 expert
    grand_prix::Standings standings;
    std::optional<Answer> answer;
    bool hint = false;  // the "RB World Grand Prix" tag on Free Race's course page
    std::shared_ptr<const OverlayImage> hint_image;
    float hint_scale = 0;
    std::shared_ptr<const font_text::GameFont> game_font;  // the game's own letters, once it has read them
    std::vector<std::string> racer_names;                  // the game's own names, by character number

    uint16_t previous_buttons = 0;
    std::map<int, bool> previous_keys;
    bool armed = false;  // every button was up once since the page opened
    double opened_at = -1;  // when the page now up opened (poll's clock), -1 not yet seen

    OverlayFonts fonts;
    bool fonts_loaded = false;
    uint64_t next_image = 1;
    std::shared_ptr<const OverlayImage> page_image, dim_image;
    std::string page_key;
    float scale = 0;

    void ensure_fonts() {
        if (fonts_loaded) return;
        fonts_loaded = true;
        fonts.load({}, {}, {});
        if (!fonts.any() && !game_font) std::cerr << "GRAND_PRIX_OVERLAY fonts=none (texts are not drawn)\n";
    }
    std::shared_ptr<OverlayImage> image_from(OverlayCanvas& canvas) {
        auto image = std::make_shared<OverlayImage>();
        image->width = canvas.width();
        image->height = canvas.height();
        image->rgba = canvas.take();
        image->id = next_image++;
        return image;
    }
    void open(Page which) {
        const bool was_open = page != Page::none || closing;
        page = which;
        closing = false;
        armed = false;
        answer.reset();
        page_key.clear();
        opened_at = -1;
        if (!was_open && host.page_shown) host.page_shown(true);
        set_screen_layers_shown(true, ScreenLayerOwner::grand_prix);
    }
    void finish(Answer a) {
        answer = a;
        page = Page::none;
        closing = true;  // input goes back once every button is up
        set_screen_layers_shown(hint, ScreenLayerOwner::grand_prix);
        std::cerr << "GRAND_PRIX_PAGE answer page=" << int(a.page) << " accepted=" << a.accepted << " cup=" << int(a.cup) << '\n';
    }

    // Text in the game's own letters (its font as its files carry it); a
    // letter the font lacks comes from the host's fonts. Too wide for
    // max_width, it is squeezed, as the game squeezes its labels. Returns the
    // width; with canvas null it only measures.
    float text(OverlayCanvas* canvas, std::string_view utf8, float x, float baseline, float pixels, OverlayColor color,
               float max_width = 0, bool with_shadow = true) {
        const std::u16string letters = font_text::utf16(utf8);
        const font_text::GameFont* font = game_font.get();
        const float k = pixels / font_text::GameFont::size;
        const auto advance_of = [&](char16_t c) -> float {
            if (c == u' ') return pixels * 0.3f;
            if (font)
                if (const auto* g = font->find(c); g && g->width > 0) return float(g->left + g->width + g->right) * k;
            return fonts.measure(font_text::utf8(std::u16string(1, c)), pixels, OverlayFonts::bold);
        };
        float total = 0;
        for (const char16_t c : letters) total += advance_of(c);
        if (!canvas) return max_width > 0 ? (std::min)(total, max_width) : total;
        const float squeeze = max_width > 0 && total > max_width ? max_width / total : 1.0f;
        const auto pass = [&](float dx, float dy, OverlayColor tint) {
            float pen = x + dx;
            for (const char16_t c : letters) {
                const float advance = advance_of(c) * squeeze;
                const auto* found = font ? font->find(c) : nullptr;
                const auto* g = found && found->width > 0 ? found : nullptr;  // an empty cell: the host's letter
                if (g) {
                    const uint32_t page = g->number / font->cells_per_page, cell = g->number % font->cells_per_page;
                    if (page < font->pages.size()) {
                        const auto& p = font->pages[page];
                        const float sx = float(cell % font_text::GameFont::per_row * font_text::GameFont::cell_w);
                        const float sy = float(cell / font_text::GameFont::per_row * font_text::GameFont::cell_h);
                        // Ink starts one texel into its cell, `left` after the pen.
                        const float cx = pen + float(g->left - 1) * k * squeeze;
                        const float cy = baseline + dy - font_text::GameFont::baseline * k;
                        canvas->draw_tinted(p.rgba.data(), font_text::GameFont::page_w, p.height, sx, sy,
                                            float(font_text::GameFont::cell_w), float(font_text::GameFont::cell_h), cx, cy,
                                            font_text::GameFont::cell_w * k * squeeze, font_text::GameFont::cell_h * k, tint);
                    }
                } else if (!g && c != u' ') {
                    canvas->text(fonts, font_text::utf8(std::u16string(1, c)), pen, baseline + dy, pixels, tint, OverlayFonts::bold);
                }
                pen += advance;
            }
        };
        if (with_shadow) pass(0.08f * pixels, 0.08f * pixels, shadow);
        pass(0, 0, color);
        return total * squeeze;
    }

    // A bar of the game's menus: leaning, gloss on its upper half.
    void bar(OverlayCanvas& c, float x, float y, float w, float h, float s, bool picked) {
        const float slant = h * 0.36f;
        if (picked) c.fill_slanted((x - 3) * s, (y - 3) * s, (w + 6) * s, (h + 6) * s, (slant + 2) * s, sonic_yellow, sonic_yellow);
        c.fill_slanted(x * s, y * s, w * s, h * s, slant * s, picked ? picked_top : bar_top, picked ? picked_bottom : bar_bottom);
        const float gh = h * 0.46f;
        c.fill_slanted((x + slant * (1 - gh / h) + 2) * s, (y + 2) * s, (w - slant * (1 - gh / h) - 4) * s, gh * s,
                       (slant * gh / h) * s, gloss, gloss_clear);
        // A thin light line along the top edge.
        c.fill_slanted((x + slant) * s, y * s, (w - slant) * s, 2 * s, 0.7f * s, overlay_rgb(0xFFFFFF, 0.55f),
                       overlay_rgb(0xFFFFFF, 0.25f));
    }
    // The page's title: a dark bar from the left edge with a yellow tab, as
    // the game's page names.
    void title(OverlayCanvas& c, float s, const std::string& left, const std::string& right) {
        c.fill_slanted(-20 * s, 34 * s, 760 * s, 64 * s, 24 * s, title_top, title_bottom);
        c.fill_slanted(-20 * s, 34 * s, 760 * s, 3 * s, 1 * s, overlay_rgb(0x5FD2FF), overlay_rgb(0x5FD2FF));
        c.fill_slanted(48 * s, 46 * s, 12 * s, 40 * s, 14 * s, sonic_yellow, overlay_rgb(0xF0A000));
        text(&c, left, 78 * s, 80 * s, 34 * s, white, 620 * s);
        if (!right.empty()) {
            const float w = text(nullptr, right, 0, 0, 28 * s, white) / s + 70;
            c.fill_slanted((page_w - w + 20) * s, 44 * s, (w + 10) * s, 46 * s, 16 * s, bar_top, bar_bottom);
            text(&c, right, (page_w - w + 50) * s, 77 * s, 28 * s, sonic_yellow);
        }
    }
    // A controller button as the game draws its prompts: a coloured disc.
    void button(OverlayCanvas& c, float x, float baseline, float s, const char* letter, OverlayColor color) {
        const float r = 17 * s, cy = baseline - 10 * s;
        c.fill_circle(x + r, cy, r + 2 * s, white);
        c.fill_circle(x + r, cy, r, color);
        c.fill_circle(x + r, cy - r * 0.35f, r * 0.6f, overlay_rgb(0xFFFFFF, 0.25f));
        const float lw = text(nullptr, letter, 0, 0, 22 * s, white);
        text(&c, letter, x + r - lw / 2, cy + 8 * s, 22 * s, white);
    }
    void prompts(OverlayCanvas& c, float s, const char* a_text, const char* b_text) {
        const float y = page_h - 34;
        float x = 70;
        c.fill_slanted(-20 * s, (y - 36) * s, 560 * s, 52 * s, 18 * s, title_top, title_bottom);
        button(c, x * s, y * s, s, "A", overlay_rgb(0x3FAE2A));
        x += 44;
        x += text(&c, a_text, x * s, y * s, 26 * s, white) / s + 36;
        if (b_text) {
            button(c, x * s, y * s, s, "B", overlay_rgb(0xD83030));
            x += 44;
            text(&c, b_text, x * s, y * s, 26 * s, white);
        }
    }
    // A ring bubble of the game's menus: a glossy disc in a white rim.
    void bubble(OverlayCanvas& c, float cx, float cy, float r, float s, OverlayColor fill, OverlayColor rim, const char* mark) {
        c.fill_circle(cx * s, (cy + 4) * s, (r + 6) * s, overlay_rgb(0x000A28, 0.35f));
        c.fill_circle(cx * s, cy * s, (r + 6) * s, rim);
        c.fill_circle(cx * s, cy * s, r * s, fill);
        c.fill_circle(cx * s, (cy - r * 0.38f) * s, r * 0.62f * s, overlay_rgb(0xFFFFFF, 0.28f));
        const float px = r * 0.8f;
        const float mw = text(nullptr, mark, 0, 0, px * s, white);
        text(&c, mark, cx * s - mw / 2, (cy + px * 0.36f) * s, px * s, white);
    }

    std::shared_ptr<const OverlayImage> compose_choice(float s) {
        ensure_fonts();
        const GrandPrixTexts& t = grand_prix_texts(language);
        OverlayCanvas c(uint32_t(std::ceil(page_w * s)), uint32_t(std::ceil(page_h * s)));
        title(c, s, t.title, "");
        // The description box, as the game's own at the top left of a page.
        c.fill_round_rect(64 * s, 132 * s, 560 * s, 120 * s, 16 * s, overlay_rgb(0xFFFFFF));
        c.fill_round_rect(70 * s, 138 * s, 548 * s, 108 * s, 12 * s, overlay_rgb(0x1E6AE0), overlay_rgb(0x0C3FA8));
        const char* about = selected ? t.expert_about : t.standard_about;
        text(&c, about, 96 * s, 200 * s, 26 * s, white, 500 * s);
        const char* names[] = {t.standard_cup, t.expert_cup};
        const OverlayColor fills[] = {overlay_rgb(0xF2B400), overlay_rgb(0xE23A3A)};
        for (int k = 0; k < 2; ++k) {
            const bool on = k == selected;
            const float cy = 330 + float(k) * 170, cx = 760, r = on ? 74.0f : 56.0f;
            // Its label: a bar leaning from under the bubble, as the ring's.
            bar(c, cx + r - 20, cy + 6, 400, 50, s, on);
            text(&c, names[k], (cx + r + 30) * s, (cy + 44) * s, 30 * s, on ? white : soft, 330 * s);
            bubble(c, cx, cy, r, s, fills[k], on ? sonic_yellow : white, k == 0 ? "8" : "EX");
        }
        prompts(c, s, t.choose, t.cancel);
        return image_from(c);
    }

    std::shared_ptr<const OverlayImage> compose_standings(float s, bool final) {
        ensure_fonts();
        const GrandPrixTexts& t = grand_prix_texts(language);
        OverlayCanvas c(uint32_t(std::ceil(page_w * s)), uint32_t(std::ceil(page_h * s)));
        const std::string cup = standings.cup() == grand_prix::Cup::expert ? t.expert_cup : t.standard_cup;
        char race[64];
        std::snprintf(race, sizeof race, t.race_of, unsigned(standings.races()), unsigned(standings.race_count()));
        title(c, s, std::string(t.title) + "  " + cup, final ? t.final_standings : race);
        const auto table = standings.table();
        // The first eight (those a race gives points), and the player in a
        // ninth row when further down.
        std::vector<size_t> rows;
        for (size_t i = 0; i < table.size() && i < 8; ++i) rows.push_back(i);
        for (size_t i = 8; i < table.size(); ++i)
            if (table[i].player) rows.push_back(i);
        // Nine rows (the player below the first eight) sit a little tighter.
        const bool nine = rows.size() > 8;
        const float top = nine ? 118 : 128, row_h = nine ? 50 : 56, gap = nine ? 6 : 7;
        for (size_t row = 0; row < rows.size(); ++row) {
            const size_t i = rows[row];
            const grand_prix::Standing& r = table[i];
            // Each row a step further right, as the game's lists lean.
            const float y = top + float(row) * (row_h + gap), x = 150 - float(row) * 8, w = 1000;
            bar(c, x, y, w, row_h, s, r.player);
            const float base = y + row_h * 0.74f;
            // The rank, large, in medal colours.
            const OverlayColor medal = i == 0 ? gold : i == 1 ? silver : i == 2 ? bronze : white;
            text(&c, grand_prix_place_text(uint32_t(i), language), (x + 34) * s, (base + 4) * s, 40 * s, medal, 96 * s);
            // The name, and the player's tag.
            const float nx = x + 160;
            const float nw = text(&c, racer_name(r.character), nx * s, base * s, 30 * s, white, 300 * s);
            if (r.player) {
                const float tw = text(nullptr, t.you, 0, 0, 20 * s, white);
                const float tx = nx * s + nw + 14 * s;
                c.fill_slanted(tx, (y + 14) * s, tw + 26 * s, 28 * s, 8 * s, sonic_yellow, overlay_rgb(0xF0A000));
                text(&c, t.you, tx + 12 * s, (y + 35) * s, 20 * s, overlay_rgb(0x0A1F4D), 0, false);
            }
            // The latest race: its place and points.
            text(&c, grand_prix_place_text(r.last_place, language), (x + 520) * s, base * s, 24 * s, soft);
            char gained[32];
            std::snprintf(gained, sizeof gained, "+%u", unsigned(r.last_points));
            text(&c, gained, (x + 630) * s, base * s, 26 * s, r.last_points ? sonic_yellow : soft);
            // The total.
            char total[32];
            std::snprintf(total, sizeof total, "%u", unsigned(r.points));
            const float pw = text(nullptr, t.points, 0, 0, 20 * s, soft);
            const float right = (x + w - 50) * s;
            text(&c, t.points, right - pw, base * s, 20 * s, soft);
            const float tw = text(nullptr, total, 0, 0, 38 * s, white);
            text(&c, total, right - pw - 10 * s - tw, (base + 2) * s, 38 * s, white);
        }
        prompts(c, s, final ? t.finish : t.next_race, nullptr);
        return image_from(c);
    }

    std::string racer_name(uint32_t character) const {
        const auto text = grand_prix::name_text(character);
        if (text && *text < racer_names.size() && !racer_names[*text].empty()) return racer_names[*text];
        return grand_prix_character_name(character);
    }

    static constexpr float hint_w = 360, hint_h = 56;
    std::shared_ptr<const OverlayImage> compose_hint(float s) {
        ensure_fonts();
        OverlayCanvas c(uint32_t(std::ceil(hint_w * s)), uint32_t(std::ceil(hint_h * s)));
        c.fill_slanted(0, 4 * s, hint_w * s, (hint_h - 8) * s, 16 * s, title_top, title_bottom);
        c.fill_slanted(0, 4 * s, hint_w * s, 2 * s, 1 * s, overlay_rgb(0x5FD2FF), overlay_rgb(0x5FD2FF));
        // The RB button: a rounded tab, as the controller's.
        c.fill_round_rect(22 * s, 14 * s, 54 * s, 30 * s, 11 * s, white);
        c.fill_round_rect(24 * s, 16 * s, 50 * s, 26 * s, 9 * s, overlay_rgb(0x5A6878), overlay_rgb(0x2A3440));
        const float bw = text(nullptr, "RB", 0, 0, 20 * s, white);
        text(&c, "RB", 49 * s - bw / 2, 37 * s, 20 * s, white);
        text(&c, grand_prix_texts(language).title, 90 * s, 39 * s, 26 * s, white, (hint_w - 120) * s);
        return image_from(c);
    }

    std::vector<ScreenLayer> layers(float vw, float vh) {
        std::vector<ScreenLayer> out;
        if (vw <= 0 || vh <= 0) return out;
        const float u = vh / page_h;
        const float wanted = std::clamp(std::round(u * 4.0f) / 4.0f, 0.5f, 2.0f);
        if (wanted > scale) scale = wanted;
        if (page == Page::none) {
            if (!hint) return out;
            if (!hint_image || hint_scale != scale) {
                hint_scale = scale;
                hint_image = compose_hint(scale);
            }
            // Bottom left, clear of the ring and of the description box.
            out.push_back({hint_image, 0, vh - (hint_h + 30) * u, hint_w * u, hint_h * u, 1.0f});
            return out;
        }
        if (!dim_image) {
            auto dim = std::make_shared<OverlayImage>();
            // The game's menu blue, deep at the bottom, and opaque: nothing of
            // the page underneath (the course page's records, its course
            // names) shows through the cup's pages.
            constexpr uint32_t rows = 64;
            constexpr uint32_t alpha = 255;
            dim->width = 1;
            dim->height = rows;
            dim->rgba.resize(4 * rows);
            for (uint32_t y = 0; y < rows; ++y) {
                const float t = float(y) / float(rows - 1);
                const float rgb[3] = {12 + (2 - 12) * t, 44 + (8 - 44) * t, 120 + (34 - 120) * t};
                for (int k = 0; k < 3; ++k) dim->rgba[4 * y + k] = uint8_t(rgb[k] * alpha / 255.0f + 0.5f);
                dim->rgba[4 * y + 3] = uint8_t(alpha);  // premultiplied
            }
            dim->id = next_image++;
            dim_image = dim;
        }
        out.push_back({dim_image, 0, 0, vw, vh, 1.0f});
        std::ostringstream key;
        key << scale << ':' << int(page) << ':' << selected << ':' << standings.races() << ':' << (game_font ? 1 : 0);
        if (!page_image || key.str() != page_key) {
            page_key = key.str();
            page_image = page == Page::choose_cup ? compose_choice(scale) : compose_standings(scale, page == Page::final_standings);
        }
        // The page keeps its 16:9 shape, centred (wider screens show more menu at the sides).
        const float w = page_w * u, h = page_h * u;
        out.push_back({page_image, (vw - w) / 2, 0, w, h, 1.0f});
        return out;
    }
};

GrandPrixOverlay& GrandPrixOverlay::instance() {
    static GrandPrixOverlay* const overlay = new GrandPrixOverlay();  // never destroyed: any thread may end the game
    return *overlay;
}
GrandPrixOverlay::GrandPrixOverlay() : impl_(new Impl()) {}

void GrandPrixOverlay::configure(uint32_t xbox_language, Host host) {
    std::lock_guard lock(impl_->mutex);
    impl_->language = xbox_language;
    impl_->host = std::move(host);
    set_screen_layer_source(
        [this](float w, float h) {
            std::lock_guard inner(impl_->mutex);
            return impl_->layers(w, h);
        },
        ScreenLayerOwner::grand_prix);
}

void GrandPrixOverlay::show_cup_choice() {
    std::lock_guard lock(impl_->mutex);
    impl_->selected = 0;
    impl_->open(Page::choose_cup);
    std::cerr << "GRAND_PRIX_PAGE open page=cup_choice\n";
}

void GrandPrixOverlay::show_standings(const grand_prix::Standings& standings, bool final) {
    std::lock_guard lock(impl_->mutex);
    impl_->standings = standings;
    impl_->open(final ? Page::final_standings : Page::standings);
    std::cerr << "GRAND_PRIX_PAGE open page=" << (final ? "final" : "standings") << " races=" << standings.races() << '\n';
}

void GrandPrixOverlay::close() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->page == Page::none) return;
    impl_->finish({impl_->page, false, grand_prix::Cup::none});
    impl_->answer.reset();
}

size_t GrandPrixOverlay::font_glyphs() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->game_font ? impl_->game_font->glyphs.size() : 0;
}

void GrandPrixOverlay::offer_font(std::shared_ptr<const font_text::GameFont> font) {
    std::lock_guard lock(impl_->mutex);
    if (!font || (impl_->game_font && impl_->game_font->glyphs.size() >= font->glyphs.size())) return;
    impl_->game_font = std::move(font);
    impl_->hint_image.reset();
    impl_->page_key.clear();
    std::cerr << "GRAND_PRIX_OVERLAY game_font glyphs=" << impl_->game_font->glyphs.size() << " pages=" << impl_->game_font->pages.size() << '\n';
}

void GrandPrixOverlay::set_racer_names(std::vector<std::string> names) {
    std::lock_guard lock(impl_->mutex);
    impl_->racer_names = std::move(names);
    impl_->page_key.clear();
}

void GrandPrixOverlay::show_hint(bool shown) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->hint == shown) return;
    impl_->hint = shown;
    std::cerr << "GRAND_PRIX_HINT shown=" << shown << '\n';
    if (impl_->page == Page::none) set_screen_layers_shown(shown, ScreenLayerOwner::grand_prix);
}

GrandPrixOverlay::Page GrandPrixOverlay::page() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->page;
}

std::optional<GrandPrixOverlay::Answer> GrandPrixOverlay::poll(double now) {
    std::lock_guard lock(impl_->mutex);
    Impl& m = *impl_;
    // SFR_GRAND_PRIX_AUTO_NEXT=<seconds> (testing): the standings close as with
    // A once they have been up that long, so an unattended run can play a
    // whole cup.
    static const double auto_next = [] {
        const char* t = std::getenv("SFR_GRAND_PRIX_AUTO_NEXT");
        return t && *t ? std::strtod(t, nullptr) : 0.0;
    }();
    if (m.page != Page::none && m.opened_at < 0) m.opened_at = now;
    const uint16_t buttons = m.host.pad_buttons ? m.host.pad_buttons() : 0;
    std::map<int, bool> keys;
    for (const int k : {key_enter, key_escape, key_up, key_down}) keys[k] = m.host.key_down && m.host.key_down(k);
    const bool any_key = std::any_of(keys.begin(), keys.end(), [](const auto& k) { return k.second; });
    if (m.page != Page::none) {
        // A page answers only presses made after it opened: the button that
        // led to it (or a held one) does not count.
        if (!m.armed && !buttons && !any_key) m.armed = true;
        const auto pressed = [&](uint16_t b) { return m.armed && (buttons & b) && !(m.previous_buttons & b); };
        const auto pressed_key = [&](int k) { return m.armed && keys[k] && !m.previous_keys[k]; };
        const bool accept = pressed(pad_a) || pressed(pad_start) || pressed_key(key_enter);
        const bool cancel = pressed(pad_b) || pressed(pad_back) || pressed_key(key_escape);
        if (m.page == Page::choose_cup) {
            if (pressed(pad_up) || pressed_key(key_up)) m.selected = 0;
            if (pressed(pad_down) || pressed_key(key_down)) m.selected = 1;
            if (accept) m.finish({Page::choose_cup, true, m.selected ? grand_prix::Cup::expert : grand_prix::Cup::standard});
            else if (cancel) m.finish({Page::choose_cup, false, grand_prix::Cup::none});
        } else if (accept || (auto_next > 0 && now - m.opened_at >= auto_next)) {
            m.finish({m.page, true, m.standings.cup()});
        }
    }
    if (m.closing && !buttons && !any_key) {
        m.closing = false;
        if (m.host.page_shown) m.host.page_shown(false);
    }
    m.previous_buttons = buttons;
    m.previous_keys = keys;
    std::optional<Answer> out;
    out.swap(m.answer);
    return out;
}
}  // namespace sfr
