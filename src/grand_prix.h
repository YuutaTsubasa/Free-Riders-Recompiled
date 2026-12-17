#pragma once

#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

// World Grand Prix cups (Issue #479): every course of one kind raced back to
// back, with points for each place and standings over the whole cup, as the
// Grand Prix of Sonic Riders and Zero Gravity. The cup is a chain of the
// game's own Free Races (Normal Race): the game draws and runs every race and
// its result screen; the port only picks the next course, keeps the points and
// shows the standings (docs/grand-prix-mode.md). This header is the cup's
// bookkeeping, apart from the game (tested on its own).
namespace sfr::grand_prix {

// A character number (a rider's +100; 17 the Avatar) to where the game's menu
// texts name it, counted from their first name (text 276, SONIC). The game
// keeps the same in two tables of its own: 32-byte records at 0x8217C7B4
// whose first word is the text (276 + this), and halfwords at 0x82198940.
inline constexpr uint8_t name_text_of_character[] = {0, 1, 2, 6, 3, 5, 4, 15, 7, 10, 9, 16, 14, 13, 8, 11, 12, 17};
inline std::optional<uint32_t> name_text(uint32_t character) {
    if (character >= std::size(name_text_of_character)) return std::nullopt;
    return name_text_of_character[character];
}

enum class Cup : uint8_t { none, standard, expert };

// The "RB World Grand Prix" tag belongs to Free Race's course page alone
// (Issue #485: it was seen in races). The menus' input update notes the
// present it last saw that page in, as `seen` = present + 1 (0: not since the
// menus last left). Each present keeps the tag only while that was one of the
// last few presents (the page's input runs once a frame), no race is running
// and no cup page is up.
inline constexpr uint32_t hint_presents = 3;
constexpr bool hint_shown(uint32_t present, uint32_t seen, bool racing, bool page_open) {
    return seen != 0 && !racing && !page_open && present + 1 - seen < hint_presents;
}

// The game's course numbers (race +0x80, scene manager +0x2228): 1..8, raced
// in this order. Its standard / expert switch (race +0xA0) is 1 / 2.
inline constexpr std::array<uint8_t, 8> course_order = {1, 2, 3, 4, 5, 6, 7, 8};
constexpr uint8_t course_kind(Cup cup) { return cup == Cup::expert ? 2 : 1; }

// Points for 1st .. 8th place (Sonic Riders: Zero Gravity's World Grand Prix
// table); racers below 8th get none.
inline constexpr std::array<uint32_t, 8> place_points = {10, 8, 6, 5, 4, 3, 2, 1};
constexpr uint32_t points_for(uint32_t place) { return place < place_points.size() ? place_points[place] : 0; }

// One racer's finish: `slot` is its index in the race's racer list (the same
// racer every race of a cup: the player in slot 0, the computers after), its
// character as the game numbers them, and its place (0 for the winner).
struct Finish {
    uint32_t slot = 0;
    uint32_t character = 0;
    uint32_t place = 0;
    bool player = false;
};

struct Standing {
    uint32_t slot = 0;
    uint32_t character = 0;
    bool player = false;
    uint32_t points = 0;
    uint32_t wins = 0;           // first places
    uint32_t last_points = 0;    // points from the latest race
    uint32_t last_place = 0;     // place in the latest race
    uint32_t best_place = ~0u;   // best place of the cup
};

class Standings {
public:
    // A cup has every course; a test may run fewer (the first `races`).
    void reset(Cup cup, uint32_t races = uint32_t(course_order.size()));
    Cup cup() const { return cup_; }
    // The races recorded so far, and how many the cup has.
    uint32_t races() const { return races_; }
    uint32_t race_count() const { return count_; }
    bool finished() const { return cup_ != Cup::none && races_ >= race_count(); }
    // The course of the next race, 0 when the cup is over (or there is none).
    uint8_t next_course() const;
    // Records a race. A racer seen for the first time joins the table.
    void add_race(const std::vector<Finish>& finishes);
    // The table, best first: most points, then most wins, then the better
    // place in the latest race.
    std::vector<Standing> table() const;

private:
    Cup cup_ = Cup::none;
    uint32_t races_ = 0;
    uint32_t count_ = uint32_t(course_order.size());
    std::vector<Standing> racers_;
};

// The places of a race's racers, as the game ranks them, in order: the
// finishes sorted by place, ties (which the game should not make) by slot.
std::vector<Finish> by_place(std::vector<Finish> finishes);

}  // namespace sfr::grand_prix
