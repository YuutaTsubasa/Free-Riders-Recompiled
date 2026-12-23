#include "menu_cursor.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

static void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    try {
        namespace mc = sfr::menu_cursor;
        // The mouse: unset or "game" keeps the title's easing; numbers clamp to 0..100.
        require(!mc::parse_smoothing(nullptr) && !mc::parse_smoothing("") && !mc::parse_smoothing("game"),
                "the title's own easing by default");
        require(mc::parse_smoothing("0") == 0.0f && mc::parse_smoothing("30") == 30.0f && mc::parse_smoothing("250") == 100.0f,
                "a smoothing is 0..100");
        require(!mc::parse_smoothing("soft"), "text that is not a number is the default");
        require(mc::smoothing_step(0) == 1.0f && std::fabs(mc::smoothing_step(100) - 0.03f) < 1e-6f &&
                    mc::smoothing_step(30) < 1.0f && mc::smoothing_step(30) > mc::smoothing_step(60),
                "higher smoothing keeps less of the way an update");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Menu cursor checks passed\n";
}
