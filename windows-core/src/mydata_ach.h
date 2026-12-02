// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string_view>

namespace core::mydata_ach {
constexpr uint32_t page_id=9, record=0x82B00E2C, visual=104, action=0x41434856;
constexpr uint32_t label=901, description=902, native_description=772;
constexpr uint32_t unknown_label=857, suppress_picture=0x400000;
constexpr std::string_view icon_name="icon\\icon_my_comp_gp";
constexpr std::string_view label_text="Achievements", description_text="View achievements.";
// Only available after the controller and its composed pad filter have been installed.
bool available();
bool open_menu();
}
