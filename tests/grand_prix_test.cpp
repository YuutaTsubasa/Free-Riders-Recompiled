#include "grand_prix.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

using namespace sfr::grand_prix;

// Eight racers: the player in slot 0 and seven computers, placed as given
// (places[slot] = place).
std::vector<Finish> race(const std::vector<uint32_t>& places) {
    std::vector<Finish> out;
    for (uint32_t slot = 0; slot < places.size(); ++slot) out.push_back({slot, 100 + slot, places[slot], slot == 0});
    return out;
}

}  // namespace

int main() try {
    require(points_for(0) == 10 && points_for(1) == 8 && points_for(7) == 1 && points_for(8) == 0,
            "points: 10, 8, 6, 5, 4, 3, 2, 1, then none");
    require(course_kind(Cup::standard) == 1 && course_kind(Cup::expert) == 2, "standard and expert courses");

    Standings none;
    require(none.next_course() == 0 && !none.finished(), "no cup: no course");
    none.add_race(race({0, 1, 2, 3, 4, 5, 6, 7}));
    require(none.races() == 0 && none.table().empty(), "no cup records nothing");

    Standings cup;
    cup.reset(Cup::standard);
    require(cup.next_course() == course_order[0], "a cup starts on its first course");
    // Race 1: the player wins; race 2: slot 3 wins and the player is 2nd.
    cup.add_race(race({0, 1, 2, 3, 4, 5, 6, 7}));
    require(cup.races() == 1 && cup.next_course() == course_order[1], "the next course follows");
    cup.add_race(race({1, 2, 3, 0, 4, 5, 6, 7}));
    auto table = cup.table();
    require(table.size() == 8, "every racer is in the table");
    require(table[0].slot == 0 && table[0].points == 18 && table[0].wins == 1, "the player leads with 10 + 8");
    require(table[1].slot == 3 && table[1].points == 15, "slot 3 is second with 5 + 10");
    require(table[0].last_place == 1 && table[0].last_points == 8, "the latest race is kept");
    require(table[0].player && !table[1].player, "the player is marked");

    // Ties: same points, more wins first; then the better place in the latest race.
    Standings tie;
    tie.reset(Cup::expert);
    tie.add_race(race({0, 1, 2, 3, 4, 5, 6, 7}));  // slot 0: 10, slot 1: 8
    tie.add_race(race({1, 0, 2, 3, 4, 5, 6, 7}));  // slot 0: 18, slot 1: 18, one win each
    table = tie.table();
    require(table[0].points == 18 && table[1].points == 18, "a tie on points");
    require(table[0].slot == 1, "same points and wins: the better latest place first");

    // The cup ends after every course.
    Standings full;
    full.reset(Cup::standard);
    for (uint32_t i = 0; i < full.race_count(); ++i) {
        require(!full.finished() && full.next_course() == course_order[i], "each course in order");
        full.add_race(race({0, 1, 2, 3, 4, 5, 6, 7}));
    }
    require(full.finished() && full.next_course() == 0, "the cup is over");
    full.add_race(race({7, 6, 5, 4, 3, 2, 1, 0}));
    require(full.races() == full.race_count() && full.table()[0].points == 80, "no race counts after the last");

    require(full.race_count() == 8, "a cup has all eight courses");

    // A shortened cup (the test switch) ends after its own count.
    Standings short_cup;
    short_cup.reset(Cup::expert, 2);
    short_cup.add_race(race({0, 1}));
    require(!short_cup.finished() && short_cup.next_course() == course_order[1], "two races: one more");
    short_cup.add_race(race({1, 0}));
    require(short_cup.finished() && short_cup.race_count() == 2, "two races: over");
    Standings clamped;
    clamped.reset(Cup::standard, 0);
    require(clamped.race_count() == 1, "at least one race");
    clamped.reset(Cup::standard, 99);
    require(clamped.race_count() == 8, "at most every course");

    // The RB tag (Issue #485): only while the course page's input ran in one of
    // the last few presents, never in a race or under a cup page, and not at
    // all once the menus have left for a race (seen = 0).
    require(hint_shown(100, 101, false, false) && hint_shown(100 + hint_presents - 1, 101, false, false),
            "the course page shows the tag");
    require(!hint_shown(100 + hint_presents, 101, false, false) && !hint_shown(5000, 101, false, false),
            "the tag goes when the page stops being updated");
    require(!hint_shown(100, 101, true, false), "never in a race");
    require(!hint_shown(100, 101, false, true), "never under a cup page");
    require(!hint_shown(0, 0, false, false) && !hint_shown(5000, 0, false, false), "not after the menus left");

    const auto ordered = by_place({{2, 0, 1, false}, {0, 0, 0, true}, {1, 0, 1, false}});
    require(ordered[0].slot == 0 && ordered[1].slot == 1 && ordered[2].slot == 2, "by place, ties by slot");

    // Character numbers to the menu texts' names (SONIC, TAILS, KNUCKLES,
    // JET, WAVE, STORM, AMY, CREAM, VECTOR, SHADOW, ROUGE, E-10000 G,
    // E-10000 B, BLAZE, SILVER, DR. EGGMAN, METAL SONIC, AVATAR), as seen on
    // the results screen: 7 is Eggman, 4 Jet, 6 Wave, 10 Shadow, 11 Metal Sonic.
    require(name_text(0) == 0u && name_text(4) == 3u && name_text(6) == 4u && name_text(7) == 15u &&
                name_text(10) == 9u && name_text(11) == 16u && name_text(17) == 17u,
            "character numbers name the right racers");
    require(!name_text(18) && !name_text(0xFFFFFFFFu), "unknown characters have no name");
    {
        std::array<bool, 18> seen{};
        for (uint32_t c = 0; c < 18; ++c) seen.at(*name_text(c)) = true;
        for (const bool b : seen) require(b, "every name belongs to one character");
    }

    std::cout << "grand_prix: ok\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "grand_prix: " << e.what() << '\n';
    return 1;
}
