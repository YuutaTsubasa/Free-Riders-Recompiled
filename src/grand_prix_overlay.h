#pragma once

#include "grand_prix.h"

#include <memory>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace sfr {
namespace font_text { struct GameFont; }
// The World Grand Prix pages (Issue #479), drawn by the port over the game
// like the achievements page (screen_overlay.h): the cup choice, the
// standings after each race of a cup and the final standings. grand_prix.h
// keeps the points; grand_prix_hooks.cpp runs the cup in the game.
//
// While a page is up the game reads no input (as for the achievements page);
// the page answers the first controller's A / B and the D-pad, and the
// keyboard's Enter / Escape and arrow keys.

// The pages' texts in the game's language (Xbox language ids, 1 English ...
// 6 Italian; anything else is English).
struct GrandPrixTexts {
    const char* title;          // "World Grand Prix"
    const char* standard_cup;   // "Standard Cup"
    const char* expert_cup;     // "Expert Cup"
    const char* standard_about; // what the standard cup is
    const char* expert_about;
    const char* race_of;        // "Race %u of %u"
    const char* standings;      // "Standings"
    const char* final_standings;
    const char* points;         // "pts"
    const char* you;            // the player's tag
    const char* choose;
    const char* cancel;
    const char* next_race;
    const char* finish;         // closes the final standings
};
const GrandPrixTexts& grand_prix_texts(uint32_t xbox_language);

// A racer's name as the standings show it (the game's character numbers).
const char* grand_prix_character_name(uint32_t character);
// "1st", "2nd", ... in English, "1位" in Japanese, "1." elsewhere.
std::string grand_prix_place_text(uint32_t place, uint32_t xbox_language);

class GrandPrixOverlay {
public:
    struct Host {
        // Buttons of every controller, read even while the game's input is held.
        std::function<uint16_t()> pad_buttons;
        // A key held on the keyboard (Windows virtual-key numbers), in focus.
        std::function<bool(int)> key_down;
        // A page opened (true) or closed: hold the game's input.
        std::function<void(bool)> page_shown;
    };
    enum class Page : uint8_t { none, choose_cup, standings, final_standings };
    // What the player did on a page (poll returns it once).
    struct Answer {
        Page page = Page::none;
        bool accepted = false;  // A (a cup was chosen, or the standings closed with A)
        grand_prix::Cup cup = grand_prix::Cup::none;
    };

    static GrandPrixOverlay& instance();
    void configure(uint32_t xbox_language, Host host);
    // Opens a page (any thread). The standings pages show `standings`.
    void show_cup_choice();
    void show_standings(const grand_prix::Standings& standings, bool final);
    void close();
    // The small "RB World Grand Prix" tag that says how to open the cup
    // choice, drawn while no page is up (Free Race's course page).
    void show_hint(bool shown);
    // The game's own font, read from its text files as it loads them
    // (font_text_patch.h): the pages draw their letters with it, and with the
    // host's fonts until it comes or for a letter it lacks. The one with the
    // most letters is kept.
    void offer_font(std::shared_ptr<const font_text::GameFont> font);
    size_t font_glyphs() const;
    // The racers' names as the game's texts have them, by character number.
    void set_racer_names(std::vector<std::string> names);
    Page page() const;
    // Once a present, on the game's thread: input. Returns what was chosen.
    std::optional<Answer> poll(double now);

    struct Impl;
private:
    GrandPrixOverlay();
    Impl* impl_;
};
}  // namespace sfr
