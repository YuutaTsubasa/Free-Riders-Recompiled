// SPDX-License-Identifier: GPL-3.0-or-later
#include "local_profile.h"
#include "settings.h"
#include <cstdio>

namespace core {
LocalProfile make_local_profile(std::string_view enabled, std::string_view name) {
    LocalProfile result{enabled=="1",std::string((name.empty() ? std::string_view("Player") : name).substr(0,15)),0};
    uint64_t hash=0xcbf29ce484222325ull;
    for (unsigned char c:result.name) hash=(hash^c)*0x100000001b3ull;
    result.xuid=0xe000000000000000ull|(hash&0x0000ffffffffffffull);
    return result;
}
const LocalProfile& local_profile() {
    static const auto profile=[] {
        auto result=make_local_profile(setting("CORE_PROFILE","profile","0"),setting("CORE_PROFILE_NAME","profile_name","Player"));
        if (result.enabled) std::fprintf(stderr,"PROFILE name=%s xuid=%016llX state=local\n",result.name.c_str(),result.xuid);
        return result;
    }();
    return profile;
}
std::filesystem::path save_directory() {
    const auto value=setting("CORE_SAVE_DIRECTORY","save_directory","save");
    if (value.empty() || value=="off") throw std::runtime_error("profile requires a save directory");
    const std::filesystem::path path(value);
    return path.is_absolute() ? path : executable_directory()/path;
}
}
