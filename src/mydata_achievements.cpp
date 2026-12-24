// SPDX-License-Identifier: GPL-3.0-or-later
// The achievements page from the game's My Data menu (docs/achievements.md).
// Ported from knuckleslee's windows-core (PR #467, src/mydata_ach.cpp): the
// page record, the icon, the texts and the press are his findings.
//
// My Data (menu page 9) is built by 8245E938 from a static record at
// 82B00E2C that lists its buttons. For the page's rebuild only, the record
// lists a third button (action 'ACHV', the Grand Prix icon 104), which the
// title then lays out, draws and animates like its own two. Its name and
// description are two strings added to the menu font's string table, in the
// font's own glyphs; pressing it opens the port's achievements page
// (achievement_overlay.h) instead of anything of the title's.
#include "ppc_recomp_shared.h"
#include "diagnostic_hooks.h"
#include "guest_memory.h"
#include "achievement_overlay.h"
#include "font_text_patch.h"
#include "native_language.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr uint32_t page_id = 9, record = 0x82B00E2C, visual = 104, action = 0x41434856;  // 'ACHV'
// The menu font's strings: two are added after the last (900), and 772 is
// the description slot the draw reads, lent to ours while it draws.
constexpr uint32_t label = 901, description = 902, native_description = 772;
// A name the title does not prepare or draw (no custom text), for when the
// font cannot spell ours.
constexpr uint32_t unknown_label = 857;
constexpr uint32_t suppress_picture = 0x400000;  // button +308: both picture paths skip it
constexpr std::string_view icon_name = "icon\\icon_my_comp_gp";

sfr::GuestMemory& memory() { return *sfr::active_memory; }
bool readable(uint64_t address, uint32_t bytes) { return address && memory().readable(address, bytes); }
uint32_t word(uint32_t address) { return memory().load<uint32_t>(address); }
void put(uint32_t address, uint32_t value) { memory().store<uint32_t>(address, value); }

void report(int which, const char* text) {
    static std::array<std::once_flag, 4> reported;
    std::call_once(reported[which], [&] { std::cerr << "MYDATA_ACHIEVEMENTS " << text << '\n'; });
}

uint32_t call(PPCContext& ctx, uint8_t* base, void (*function)(PPCContext&, uint8_t*), uint32_t a, uint32_t b = 0) {
    const PPCContext saved = ctx;
    ctx.r3.u64 = a;
    ctx.r4.u64 = b;
    uint32_t result;
    try {
        function(ctx, base);
        result = ctx.r3.u32;
    } catch (...) {
        ctx = saved;
        throw;
    }
    ctx = saved;
    return result;
}

bool available() { return sfr::AchievementOverlay::instance().configured(); }

bool mydata_page(uint32_t page) {
    return readable(page, 492) && word(page) == 0x821A8EE0 && word(page + 336) == page_id && !(word(page + 320) & 16) &&
           readable(0x83E5312C, 4) && word(page + 316) == word(0x83E5312C);
}

bool our_button(uint32_t button) {
    if (!readable(button, 576) || word(button) != 0x821A8DB4 || word(button + 288) != visual || word(button + 312) != 0 ||
        word(button + 316) != action)
        return false;
    const uint32_t page = word(button + 284);
    if (!mydata_page(page) || word(button + 280) != word(page + 316)) return false;
    const uint32_t begin = word(page + 300), end = word(page + 304);
    if (end < begin || end - begin > 64 * 8 || (end - begin) % 8 || !readable(begin, end - begin)) return false;
    for (uint32_t at = begin; at < end; at += 8)
        if (word(at) == button) return true;
    return false;
}

// The Grand Prix icon's texture in resource 53000's pointer pool (474 of
// them), once the pool that named it as icon_my_comp_gp was loaded.
std::atomic<uint32_t> named_texture{0};
uint32_t icon_texture() {
    const uint32_t root = readable(0x83E52E20, 4) ? word(0x83E52E20) : 0;
    if (!readable(root, 128)) return 0;
    const uint32_t begin = word(root + 116), end = word(root + 120);
    if (end < begin || end - begin != 474 * 4 || !readable(begin, 474 * 4)) return 0;
    const uint32_t texture = word(begin + visual * 4);
    return readable(texture, 40) && word(texture + 36) ? texture : 0;
}
bool icon_ready() {
    const uint32_t texture = icon_texture();
    return texture && texture == named_texture.load();
}
bool icon_named(uint32_t asset, uint32_t sections) {
    if (!readable(sections, 12)) return false;
    const uint64_t bundle = uint64_t(asset) + word(sections + 8);
    constexpr uint32_t names_offset = 4 + 474 * 9;
    if (!asset || !readable(bundle, names_offset) || memory().load<uint16_t>(bundle) != 474 ||
        memory().load<uint16_t>(bundle + 2) != 1)
        return false;
    const uint32_t first = word(uint32_t(bundle) + 4);
    if (first < names_offset || first > 65536 || !readable(bundle, first)) return false;
    uint64_t name = bundle + names_offset;
    const uint64_t end = bundle + first;
    for (uint32_t slot = 0; slot <= visual; ++slot) {
        const uint64_t start = name;
        while (name < end && memory().load<uint8_t>(name)) ++name;
        if (name == end) return false;
        if (slot == visual) {
            if (name - start != icon_name.size()) return false;
            for (size_t i = 0; i < icon_name.size(); ++i)
                if (memory().load<uint8_t>(start + i) != uint8_t(icon_name[i])) return false;
            return true;
        }
        ++name;
    }
    return false;
}

// The menu font ([[[[83E52EF8]+4]+4]+4]): +8 its glyphs (FONTDATF), +16 its
// string table (+8 count, +12..+20 a vector of string pointers, the strings
// after them).
uint32_t font_table() {
    const uint32_t manager = readable(0x83E52EF8, 4) ? word(0x83E52EF8) : 0;
    const uint32_t banks = readable(manager, 8) ? word(manager + 4) : 0;
    const uint32_t bank = readable(banks, 8) ? word(banks + 4) : 0;
    const uint32_t font = readable(bank, 8) ? word(bank + 4) : 0;
    return readable(font, 24) ? font : 0;
}

// Our two texts in the game's language, then in English.
struct Texts {
    std::u16string name, description;
};
std::array<Texts, 2> wanted_texts() {
    static const uint32_t language = sfr::query_native_language().xbox_language;
    static constexpr std::array<const char*, 6> descriptions = {
        "View achievements.", "実績を見る。", "Erfolge ansehen.", "Voir les succès.", "Ver los logros.",
        "Vedi gli obiettivi."};
    const uint32_t index = language >= 1 && language <= 6 ? language - 1 : 0;
    return {Texts{sfr::font_text::utf16(sfr::achievement_texts(language).title),
                  sfr::font_text::utf16(descriptions[index])},
            Texts{u"Achievements", u"View achievements."}};
}

// The strings vector's start once ours are in it (0 before).
uint32_t strings() {
    const uint32_t font = font_table(), table = font ? word(font + 16) : 0;
    if (!readable(table, 24) || word(table + 8) != description + 1) return 0;
    const uint32_t begin = word(table + 12);
    if (!readable(begin, (description + 1) * 4)) return 0;
    const uint32_t text = word(begin + label * 4);
    if (word(table + 16) != text || !readable(text, 8)) return 0;
    return begin;
}

// Adds our two strings to the menu font's table, spelled with its glyphs.
bool install_texts(PPCContext& ctx, uint8_t* base) {
    if (strings()) return true;
    const uint32_t font = font_table(), table = font ? word(font + 16) : 0, glyphs = font ? word(font + 8) : 0;
    if (!readable(table, 24) || !readable(glyphs, 68) || word(table + 8) != label) return false;
    const uint32_t begin = word(table + 12), count = word(glyphs + 16);
    if (!readable(begin, label * 4) || word(table + 16) != begin + label * 4 || word(glyphs) != 0x464F4E54 ||
        word(glyphs + 4) != 0x44415446 || count > 65535 || !readable(glyphs, 68 + count * 16))
        return false;
    const auto glyph = [&](char16_t ch) -> std::optional<uint32_t> {
        for (uint32_t g = 0; g < count; ++g) {
            const uint32_t entry = glyphs + 68 + g * 16;
            if (memory().load<uint16_t>(entry) == ch) return memory().load<uint16_t>(entry + 2);
        }
        return std::nullopt;
    };
    std::vector<uint32_t> tokens;
    uint32_t name_length = 0;
    for (const Texts& texts : wanted_texts()) {
        tokens.clear();
        bool spelled = true;
        for (const std::u16string* text : {&texts.name, &texts.description}) {
            for (const char16_t ch : *text) {
                const auto number = glyph(ch);
                if (!number) {
                    spelled = false;
                    break;
                }
                tokens.push_back(*number);
            }
            if (!spelled) break;
            tokens.push_back(sfr::font_text::end_of_string);
            if (text == &texts.name) name_length = uint32_t(tokens.size());
        }
        if (spelled) break;
        tokens.clear();
    }
    if (tokens.empty()) return false;
    const uint32_t replacement = call(ctx, base, sub_82497D68, uint32_t((description + 1 + tokens.size()) * 4));
    if (!replacement) return false;
    for (uint32_t i = 0; i < label; ++i) put(replacement + i * 4, word(begin + i * 4));
    const uint32_t text = replacement + (description + 1) * 4;
    for (uint32_t i = 0; i < tokens.size(); ++i) put(text + i * 4, tokens[i]);
    put(replacement + label * 4, text);
    put(replacement + description * 4, text + name_length * 4);
    // The table owns the new block, both strings included; the old one goes.
    put(table + 12, replacement);
    put(table + 16, text);
    put(table + 20, text);
    put(table + 8, description + 1);
    call(ctx, base, sub_82497DF8, begin);
    return true;
}

// The record as the title ships it: two buttons (Profile, Options).
bool stock_record() {
    constexpr std::array<uint32_t, 19> expected = {4, 2, 0, 0, 1, 0, 0, 0, 0, 19, 0, 101, 1, 0, 20, 0, 103, 1, 0};
    if (!readable(record, 96)) return false;
    for (uint32_t i = 0; i < expected.size(); ++i)
        if (word(record + i * 4) != expected[i]) return false;
    return true;
}
}  // namespace

PPC_FUNC_IMPL(__imp__sub_8245E938);
// A menu page's rebuild (r3 the page): My Data's lists our button too.
SFR_MENU_HOOK(sub_8245E938) {
    const uint32_t page = ctx.r3.u32;
    if (!mydata_page(page) || !available()) {
        __imp__sub_8245E938(ctx, base);
        return;
    }
    if (!stock_record()) {
        report(0, "unavailable reason=page_record");
        __imp__sub_8245E938(ctx, base);
        return;
    }
    if (!icon_ready()) report(1, "fallback reason=icon picture=none");
    if (!install_texts(ctx, base)) report(2, "fallback reason=menu_font name=none description=none");
    std::array<uint32_t, 5> saved{};
    constexpr std::array<uint32_t, 5> entry = {action, 0, visual, 1, 0};
    for (uint32_t i = 0; i < 5; ++i) {
        saved[i] = word(record + 76 + i * 4);
        put(record + 76 + i * 4, entry[i]);
    }
    put(record + 4, 3);
    const auto restore = [&] {
        put(record + 4, 2);
        for (uint32_t i = 0; i < 5; ++i) put(record + 76 + i * 4, saved[i]);
    };
    // The record is lent only for this rebuild, on the menus' thread.
    try {
        __imp__sub_8245E938(ctx, base);
    } catch (...) {
        restore();
        throw;
    }
    restore();
    static bool told = false;
    if (!told) {
        told = true;
        std::cerr << "MYDATA_ACHIEVEMENTS button page=0x" << std::hex << page << std::dec
                  << " texts=" << (strings() != 0) << " icon=" << icon_ready() << '\n';
    }
}

PPC_FUNC_IMPL(__imp__sub_8246F2B8);
// A button's title (r3 the title object, r4 the button): ours is named by
// our string, and has no voice line (0xAFC91, the title's "none").
SFR_MENU_HOOK(sub_8246F2B8) {
    const uint32_t object = ctx.r3.u32, button = ctx.r4.u32;
    __imp__sub_8246F2B8(ctx, base);
    if (!our_button(button) || !readable(object, 72)) return;
    const bool installed = strings() != 0;
    if (!installed) report(2, "fallback reason=menu_font name=none description=none");
    put(object + 36, installed ? label : unknown_label);
    put(object + 40, 0);
    put(object + 56, 0xAFC91);
}

PPC_FUNC_IMPL(__imp__sub_82470AF8);
// The description under the page (r3 the object, +24 the button): ours is
// drawn from string 772's slot, lent to it during the call.
SFR_MENU_HOOK(sub_82470AF8) {
    const uint32_t object = ctx.r3.u32;
    if (!readable(object, 240) || !our_button(word(object + 24))) {
        __imp__sub_82470AF8(ctx, base);
        return;
    }
    const uint32_t begin = strings();
    if (!begin) return;
    const uint32_t slot = begin + native_description * 4, saved = word(slot);
    put(slot, word(begin + description * 4));
    try {
        __imp__sub_82470AF8(ctx, base);
    } catch (...) {
        put(slot, saved);
        throw;
    }
    put(slot, saved);
}

PPC_FUNC_IMPL(__imp__sub_8244D650);
// A resource's pointer pool loaded: note whether it named our icon. (A
// loader, not the menus: it reads guest memory and sets an atomic, so it
// takes no lock of the menus'.)
SFR_HOOK(sub_8244D650) {
    named_texture = 0;
    const bool named = icon_named(ctx.r4.u32, uint32_t(ctx.r5.u64 >> 32));
    __imp__sub_8244D650(ctx, base);
    if (named) named_texture = icon_texture();
}

PPC_FUNC_IMPL(__imp__sub_82467DD0);
// A button's picture: ours is left out while its icon is not there.
SFR_MENU_HOOK(sub_82467DD0) {
    const uint32_t button = ctx.r3.u32;
    if (!our_button(button) || icon_ready()) {
        __imp__sub_82467DD0(ctx, base);
        return;
    }
    report(1, "fallback reason=icon picture=none");
    const uint32_t saved = word(button + 308) & suppress_picture;
    put(button + 308, word(button + 308) | suppress_picture);
    const auto restore = [&] { put(button + 308, (word(button + 308) & ~suppress_picture) | saved); };
    try {
        __imp__sub_82467DD0(ctx, base);
    } catch (...) {
        restore();
        throw;
    }
    restore();
}

PPC_FUNC_IMPL(__imp__sub_82460668);
// A button pressed (r3 the menu manager, r4 the button, r5 the player).
// Ours, by the first player on the page in front, opens the achievements
// page: the press is taken here, before the title starts a page change, a
// confirm animation or a sound. While the page is open nothing is pressed.
SFR_MENU_HOOK(sub_82460668) {
    const uint32_t manager = ctx.r3.u32, button = ctx.r4.u32;
    auto& overlay = sfr::AchievementOverlay::instance();
    if (overlay.page_open()) {
        ctx.r3.u64 = 1;
        return;
    }
    if (!our_button(button) || manager != word(button + 280)) {
        __imp__sub_82460668(ctx, base);
        return;
    }
    const bool active = ctx.r5.u32 == 0 && readable(manager, 504) &&
                        call(ctx, base, sub_82457348, manager, 0) == word(button + 284);
    if (active) {
        // The hands let go of the button, as when they leave it.
        for (uint32_t player = 0; player < 2; ++player) call(ctx, base, sub_824574D0, manager, player);
        overlay.open_page(true);
        std::cerr << "MYDATA_ACHIEVEMENTS open\n";
    }
    ctx.r3.u64 = 1;
}
