#include "grand_prix_overlay.h"
#include "overlay_canvas.h"
#include "screen_overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
        {"Welt-Grand-Prix", "Standard-Cup", "Experten-Cup", "Fahre alle 8 Strecken nacheinander.",
         "Fahre alle 8 Experten-Strecken nacheinander.", "Rennen %u von %u", "Wertung", "Endwertung", "Pkt.", "DU",
         "Auswählen", "Abbrechen", "Nächstes Rennen", "Beenden"},
        {"Grand Prix mondial", "Coupe standard", "Coupe expert", "Enchaînez les 8 circuits.",
         "Enchaînez les 8 circuits expert.", "Course %u sur %u", "Classement", "Classement final", "pts", "VOUS",
         "Choisir", "Annuler", "Course suivante", "Terminer"},
        {"Gran Premio Mundial", "Copa estándar", "Copa experto", "Corre los 8 circuitos seguidos.",
         "Corre los 8 circuitos expertos seguidos.", "Carrera %u de %u", "Clasificación", "Clasificación final", "pts", "TÚ",
         "Elegir", "Cancelar", "Siguiente carrera", "Terminar"},
        {"Gran Premio Mondiale", "Coppa standard", "Coppa esperto", "Corri tutti gli 8 percorsi di fila.",
         "Corri tutti gli 8 percorsi esperto di fila.", "Gara %u di %u", "Classifica", "Classifica finale", "pt", "TU",
         "Scegli", "Annulla", "Gara successiva", "Fine"},
    };
    return texts[xbox_language >= 1 && xbox_language <= 6 ? xbox_language - 1 : 0];
}

const char* grand_prix_character_name(uint32_t character) {
    // The game's character numbers (the racers' settings +12), in the order
    // of its character select.
    static const char* const names[] = {"Sonic", "Tails",  "Knuckles", "Amy",    "Shadow", "Rouge",  "Blaze",
                                        "Silver", "Jet",   "Wave",     "Storm",  "Vector", "Espio",  "Cream",
                                        "Big",   "Dr. Eggman", "E-10000G", "E-10000R", "Ulala"};
    return character < std::size(names) ? names[character] : "Rider";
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

// The look of the achievements page: the game's deep blue panels with light
// cyan edges, white text and yellow for what is picked.
const OverlayColor panel_top = overlay_rgb(0x0E4AAE, 0.97f), panel_bottom = overlay_rgb(0x061E5C, 0.97f);
const OverlayColor panel_edge = overlay_rgb(0x5FD2FF), header_top = overlay_rgb(0x2C8CF0), header_bottom = overlay_rgb(0x0F55BE);
const OverlayColor row_fill = overlay_rgb(0xFFFFFF, 0.07f), row_picked_top = overlay_rgb(0x34B8F5),
                   row_picked_bottom = overlay_rgb(0x0A6FC4), sonic_yellow = overlay_rgb(0xFFD21E);
const OverlayColor text_white = overlay_rgb(0xFFFFFF), text_soft = overlay_rgb(0xCFE3FF), text_dim = overlay_rgb(0x8FA9D6);
const OverlayColor gold = overlay_rgb(0xFFD21E), silver = overlay_rgb(0xD8E2EE), bronze = overlay_rgb(0xE59A52);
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

    uint16_t previous_buttons = 0;
    std::map<int, bool> previous_keys;
    bool armed = false;  // every button was up once since the page opened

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
        if (!fonts.any()) std::cerr << "GRAND_PRIX_OVERLAY fonts=none (texts are not drawn)\n";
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

    void button_glyph(OverlayCanvas& canvas, float x, float baseline, float s, const char* letter, OverlayColor color) {
        const float r = 13 * s;
        canvas.fill_circle(x + r, baseline - 8 * s, r, color);
        canvas.fill_circle(x + r, baseline - 8 * s, r - 2 * s, overlay_rgb(0x0A1F4D));
        const float lw = fonts.measure(letter, 15 * s, OverlayFonts::bold);
        canvas.text(fonts, letter, x + r - lw / 2, baseline - 2.5f * s, 15 * s, color, OverlayFonts::bold);
    }
    // The panel with its header band; returns the canvas.
    OverlayCanvas panel(float W, float H, float s, const std::string& title, const std::string& right) {
        OverlayCanvas canvas(uint32_t(std::ceil(W * s)), uint32_t(std::ceil(H * s)));
        canvas.fill_round_rect(0, 0, W * s, H * s, 22 * s, panel_top, panel_bottom);
        canvas.stroke_round_rect(0, 0, W * s, H * s, 22 * s, 4 * s, panel_edge);
        canvas.stroke_round_rect(6 * s, 6 * s, (W - 12) * s, (H - 12) * s, 17 * s, 1.5f * s, overlay_rgb(0xFFFFFF, 0.25f));
        canvas.fill_round_rect(14 * s, 14 * s, (W - 28) * s, 66 * s, 14 * s, header_top, header_bottom);
        canvas.fill_round_rect(26 * s, 26 * s, 10 * s, 42 * s, 4 * s, sonic_yellow);
        const float rw = right.empty() ? 0.0f : fonts.measure(right, 26 * s, OverlayFonts::bold);
        canvas.text(fonts, title, 50 * s, 60 * s, 32 * s, text_white, OverlayFonts::bold, (W - 110) * s - rw);
        if (!right.empty()) canvas.text(fonts, right, (W - 36) * s - rw, 58 * s, 26 * s, sonic_yellow, OverlayFonts::bold);
        return canvas;
    }
    void footer(OverlayCanvas& canvas, float H, float s, const char* a_text, const char* b_text) {
        const float fy = H - 22;
        float fx = 34;
        button_glyph(canvas, fx * s, fy * s, s, "A", overlay_rgb(0x5BD13B));
        fx += 34;
        fx += canvas.text(fonts, a_text, fx * s, fy * s, 19 * s, text_white) / s + 28;
        if (b_text) {
            button_glyph(canvas, fx * s, fy * s, s, "B", overlay_rgb(0xF04040));
            fx += 34;
            canvas.text(fonts, b_text, fx * s, fy * s, 19 * s, text_white);
        }
    }

    static constexpr float choice_w = 760, choice_h = 380;
    std::shared_ptr<const OverlayImage> compose_choice(float s) {
        ensure_fonts();
        const GrandPrixTexts& t = grand_prix_texts(language);
        OverlayCanvas canvas = panel(choice_w, choice_h, s, t.title, "");
        const char* names[] = {t.standard_cup, t.expert_cup};
        const char* about[] = {t.standard_about, t.expert_about};
        for (int k = 0; k < 2; ++k) {
            const float x = 22, y = 100 + float(k) * 112, w = choice_w - 44, h = 100;
            if (k == selected) {
                canvas.fill_round_rect(x * s, y * s, w * s, h * s, 14 * s, row_picked_top, row_picked_bottom);
                canvas.stroke_round_rect(x * s, y * s, w * s, h * s, 14 * s, 3 * s, sonic_yellow);
            } else {
                canvas.fill_round_rect(x * s, y * s, w * s, h * s, 14 * s, row_fill);
            }
            // A cup: a yellow disc for standard, a red one for expert.
            const float cx = x + 52, cy = y + h / 2;
            canvas.fill_circle(cx * s, cy * s, 32 * s, overlay_rgb(0x03123A, 0.9f));
            canvas.fill_circle(cx * s, cy * s, 26 * s, k == 0 ? gold : overlay_rgb(0xF04848));
            const char* mark = k == 0 ? "8" : "EX";
            const float mw = fonts.measure(mark, 24 * s, OverlayFonts::bold);
            canvas.text(fonts, mark, cx * s - mw / 2, (cy + 9) * s, 24 * s, overlay_rgb(0x0A1F4D), OverlayFonts::bold);
            canvas.text(fonts, names[k], (x + 104) * s, (y + 44) * s, 30 * s, k == selected ? text_white : text_soft,
                        OverlayFonts::bold, (w - 124) * s);
            canvas.text(fonts, about[k], (x + 104) * s, (y + 78) * s, 19 * s, k == selected ? text_soft : text_dim,
                        OverlayFonts::regular, (w - 124) * s);
        }
        footer(canvas, choice_h, s, t.choose, t.cancel);
        return image_from(canvas);
    }

    static constexpr float table_w = 1040, table_h = 640;
    std::shared_ptr<const OverlayImage> compose_standings(float s, bool final) {
        ensure_fonts();
        const GrandPrixTexts& t = grand_prix_texts(language);
        const std::string cup = standings.cup() == grand_prix::Cup::expert ? t.expert_cup : t.standard_cup;
        char race[64];
        std::snprintf(race, sizeof race, t.race_of, unsigned(standings.races()), unsigned(standings.race_count()));
        OverlayCanvas canvas = panel(table_w, table_h, s, std::string(t.title) + "  -  " + cup, final ? t.final_standings : race);
        // The column heads.
        const float heads = 106;
        canvas.text(fonts, final ? t.final_standings : t.standings, 40 * s, heads * s, 20 * s, text_dim, OverlayFonts::bold);
        const auto table = standings.table();
        const float rows_top = 118, row_h = 54, gap = 4;
        // The first eight (those a race gives points), and the player in the
        // last row when further down.
        std::vector<size_t> rows;
        for (size_t i = 0; i < table.size() && i < 8; ++i) rows.push_back(i);
        for (size_t i = 8; i < table.size(); ++i)
            if (table[i].player && !rows.empty()) rows.back() = i;
        for (size_t row = 0; row < rows.size(); ++row) {
            const size_t i = rows[row];
            const grand_prix::Standing& r = table[i];
            const float x = 22, y = rows_top + float(row) * (row_h + gap), w = table_w - 44;
            if (r.player) {
                canvas.fill_round_rect(x * s, y * s, w * s, row_h * s, 12 * s, row_picked_top, row_picked_bottom);
                canvas.stroke_round_rect(x * s, y * s, w * s, row_h * s, 12 * s, 3 * s, sonic_yellow);
            } else {
                canvas.fill_round_rect(x * s, y * s, w * s, row_h * s, 12 * s, row_fill);
            }
            // Rank in a disc: gold, silver, bronze for the first three.
            const OverlayColor medal = i == 0 ? gold : i == 1 ? silver : i == 2 ? bronze : overlay_rgb(0x03123A, 0.9f);
            const float cx = x + 34, cy = y + row_h / 2;
            canvas.fill_circle(cx * s, cy * s, 20 * s, medal);
            char rank[8];
            std::snprintf(rank, sizeof rank, "%u", unsigned(i + 1));
            const float rw = fonts.measure(rank, 22 * s, OverlayFonts::bold);
            canvas.text(fonts, rank, cx * s - rw / 2, (cy + 8) * s, 22 * s, i < 3 ? overlay_rgb(0x0A1F4D) : text_white,
                        OverlayFonts::bold);
            // Name, and the player's tag.
            const float nx = x + 72;
            const float nw = canvas.text(fonts, grand_prix_character_name(r.character), nx * s, (cy + 9) * s, 26 * s, text_white,
                                         OverlayFonts::bold, 330 * s);
            if (r.player) {
                const float tw = fonts.measure(t.you, 15 * s, OverlayFonts::bold);
                const float tx = nx * s + nw + 12 * s;
                canvas.fill_round_rect(tx, (cy - 12) * s, tw + 14 * s, 24 * s, 8 * s, sonic_yellow);
                canvas.text(fonts, t.you, tx + 7 * s, (cy + 6) * s, 15 * s, overlay_rgb(0x0A1F4D), OverlayFonts::bold);
            }
            // The latest race: its place and points.
            const std::string place = grand_prix_place_text(r.last_place, language);
            canvas.text(fonts, place, 560 * s, (cy + 8) * s, 22 * s, text_soft, OverlayFonts::regular);
            char gained[32];
            std::snprintf(gained, sizeof gained, "+%u", unsigned(r.last_points));
            canvas.text(fonts, gained, 680 * s, (cy + 8) * s, 22 * s, r.last_points ? sonic_yellow : text_dim, OverlayFonts::bold);
            // The total.
            char total[32];
            std::snprintf(total, sizeof total, "%u", unsigned(r.points));
            const float pw = fonts.measure(t.points, 18 * s, OverlayFonts::regular);
            const float right = (x + w - 22) * s;
            canvas.text(fonts, t.points, right - pw, (cy + 8) * s, 18 * s, text_soft, OverlayFonts::regular);
            const float tw = fonts.measure(total, 30 * s, OverlayFonts::bold);
            canvas.text(fonts, total, right - pw - 8 * s - tw, (cy + 10) * s, 30 * s, text_white, OverlayFonts::bold);
        }
        footer(canvas, table_h, s, final ? t.finish : t.next_race, nullptr);
        return image_from(canvas);
    }

    static constexpr float hint_w = 330, hint_h = 52;
    std::shared_ptr<const OverlayImage> compose_hint(float s) {
        ensure_fonts();
        OverlayCanvas canvas(uint32_t(std::ceil(hint_w * s)), uint32_t(std::ceil(hint_h * s)));
        canvas.fill_round_rect(0, 0, hint_w * s, hint_h * s, 16 * s, panel_top, panel_bottom);
        canvas.stroke_round_rect(0, 0, hint_w * s, hint_h * s, 16 * s, 3 * s, panel_edge);
        // The RB button: a rounded tab, as the controller's.
        canvas.fill_round_rect(14 * s, 12 * s, 48 * s, 28 * s, 10 * s, overlay_rgb(0xDDE6F2));
        const float bw = fonts.measure("RB", 17 * s, OverlayFonts::bold);
        canvas.text(fonts, "RB", (38 * s) - bw / 2, 32 * s, 17 * s, overlay_rgb(0x0A1F4D), OverlayFonts::bold);
        canvas.text(fonts, grand_prix_texts(language).title, 74 * s, 34 * s, 22 * s, text_white, OverlayFonts::bold, (hint_w - 88) * s);
        return image_from(canvas);
    }

    std::vector<ScreenLayer> layers(float vw, float vh) {
        std::vector<ScreenLayer> out;
        if (vw <= 0 || vh <= 0) return out;
        const float u = vh / 720.0f;
        const float wanted = std::clamp(std::round(u * 4.0f) / 4.0f, 0.5f, 2.0f);
        if (wanted > scale) scale = wanted;
        if (page == Page::none) {
            if (!hint) return out;
            if (!hint_image || hint_scale != scale) {
                hint_scale = scale;
                hint_image = compose_hint(scale);
            }
            // Bottom left, clear of the ring and of the description box.
            out.push_back({hint_image, 40 * u, vh - (hint_h + 34) * u, hint_w * u, hint_h * u, 1.0f});
            return out;
        }
        if (!dim_image) {
            auto dim = std::make_shared<OverlayImage>();
            dim->width = dim->height = 1;
            dim->rgba = {0, 0, 0, 150};
            dim->id = next_image++;
            dim_image = dim;
        }
        out.push_back({dim_image, 0, 0, vw, vh, 1.0f});
        std::ostringstream key;
        key << scale << ':' << int(page) << ':' << selected << ':' << standings.races();
        if (!page_image || key.str() != page_key) {
            page_key = key.str();
            page_image = page == Page::choose_cup ? compose_choice(scale) : compose_standings(scale, page == Page::final_standings);
        }
        const float w = (page == Page::choose_cup ? choice_w : table_w) * u, h = (page == Page::choose_cup ? choice_h : table_h) * u;
        out.push_back({page_image, (vw - w) / 2, (vh - h) / 2, w, h, 1.0f});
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

void GrandPrixOverlay::show_hint(bool shown) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->hint == shown) return;
    impl_->hint = shown;
    if (impl_->page == Page::none) set_screen_layers_shown(shown, ScreenLayerOwner::grand_prix);
}

GrandPrixOverlay::Page GrandPrixOverlay::page() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->page;
}

std::optional<GrandPrixOverlay::Answer> GrandPrixOverlay::poll(double) {
    std::lock_guard lock(impl_->mutex);
    Impl& m = *impl_;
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
        } else if (accept) {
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
