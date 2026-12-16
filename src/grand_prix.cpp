#include "grand_prix.h"

#include <algorithm>

namespace sfr::grand_prix {

void Standings::reset(Cup cup, uint32_t races) {
    cup_ = cup;
    count_ = std::clamp<uint32_t>(races, 1, uint32_t(course_order.size()));
    races_ = 0;
    racers_.clear();
}

uint8_t Standings::next_course() const {
    if (cup_ == Cup::none || races_ >= race_count()) return 0;
    return course_order[races_];
}

void Standings::add_race(const std::vector<Finish>& finishes) {
    if (cup_ == Cup::none || races_ >= race_count()) return;
    for (const Finish& finish : finishes) {
        auto found = std::find_if(racers_.begin(), racers_.end(), [&](const Standing& s) { return s.slot == finish.slot; });
        if (found == racers_.end()) {
            racers_.push_back({});
            found = racers_.end() - 1;
            found->slot = finish.slot;
        }
        found->character = finish.character;
        found->player = finish.player;
        found->last_place = finish.place;
        found->last_points = points_for(finish.place);
        found->points += found->last_points;
        if (finish.place == 0) ++found->wins;
        found->best_place = std::min(found->best_place, finish.place);
    }
    ++races_;
}

std::vector<Standing> Standings::table() const {
    std::vector<Standing> out = racers_;
    std::stable_sort(out.begin(), out.end(), [](const Standing& a, const Standing& b) {
        if (a.points != b.points) return a.points > b.points;
        if (a.wins != b.wins) return a.wins > b.wins;
        if (a.last_place != b.last_place) return a.last_place < b.last_place;
        return a.slot < b.slot;
    });
    return out;
}

std::vector<Finish> by_place(std::vector<Finish> finishes) {
    std::stable_sort(finishes.begin(), finishes.end(), [](const Finish& a, const Finish& b) {
        if (a.place != b.place) return a.place < b.place;
        return a.slot < b.slot;
    });
    return finishes;
}

}  // namespace sfr::grand_prix
