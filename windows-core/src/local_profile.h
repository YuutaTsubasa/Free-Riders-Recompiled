// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace core {
struct LocalProfile { bool enabled; std::string name; uint64_t xuid; };
LocalProfile make_local_profile(std::string_view enabled, std::string_view name);
const LocalProfile& local_profile();
inline bool profile_for(uint32_t user) { return user==0 && local_profile().enabled; }
std::filesystem::path save_directory();
// Console language reported to the title (ExGetXConfigSetting 3/9; XDBF language id, 1 = English).
constexpr uint32_t console_language=1;
}
