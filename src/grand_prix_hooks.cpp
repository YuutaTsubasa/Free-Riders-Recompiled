#include "ppc_recomp_shared.h"
#include "diagnostic_hooks.h"
#include "guest_memory.h"
#include "grand_prix.h"
#include "native_input.h"
#include "grand_prix_overlay.h"
#include "font_text_patch.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string_view>
#include <vector>

// World Grand Prix cups (Issue #479; grand_prix.h, docs/grand-prix-mode.md).
namespace {
constexpr uint32_t scene_manager_at = 0x83E52E24;  // the scene manager: +8740 the scene asked for, +8744.. its settings
constexpr uint32_t race_at = 0x83E52F8C;           // the race, 0 outside one
constexpr uint32_t racers_at = 0x83E52FDC;         // +4 the racers' settings (48 bytes each), +36..+40 the racers

uint32_t load32(const sfr::GuestMemory& memory, uint32_t address) {
    return memory.readable(address, 4) ? memory.load<uint32_t>(address) : 0;
}

std::string scene_request(const sfr::GuestMemory& memory) {
    const uint32_t manager = load32(memory, scene_manager_at);
    std::ostringstream text;
    if (!manager || !memory.readable(manager + 8740, 32)) return "none";
    text << "scene=" << memory.load<uint32_t>(manager + 8740) << " settings=";
    for (uint32_t at = 8744; at <= 8752; ++at) text << int(int8_t(memory.load<uint8_t>(manager + at))) << ',';
    text << " 8764=" << int32_t(memory.load<uint32_t>(manager + 8764)) << " 8768=" << memory.load<uint32_t>(manager + 8768);
    return text.str();
}

// A racer's entry in its progress list (as game_patches.cpp's race_progress_entry):
// +0x34C its lap counter (4 once it finished), +0x358 its place, 0 for the leader.
uint32_t progress_entry(const sfr::GuestMemory& memory, uint32_t racer) {
    const uint32_t lists = load32(memory, 0x83E52F84);
    if (!racer || !lists || !memory.readable(lists + 4, 8) || !memory.readable(racer + 0xCFC, 4) ||
        !memory.readable(racer + 0x99C, 4))
        return 0;
    const uint32_t first = memory.load<uint32_t>(lists + 4), last = memory.load<uint32_t>(lists + 8);
    const uint32_t which = memory.load<uint32_t>(racer + 0xCFC), id = memory.load<uint32_t>(racer + 0x99C);
    const uint32_t list = first && last > first && which < (last - first) / 4 ? memory.load<uint32_t>(first + which * 4) : 0;
    if (!list || !memory.readable(list + 0x4C, 8)) return 0;
    for (uint32_t entry = memory.load<uint32_t>(list + 0x4C), end = memory.load<uint32_t>(list + 0x50);
         entry && entry + 0x370 <= end && memory.readable(entry, 0x370); entry += 0x370)
        if (memory.load<uint32_t>(entry) == id) return entry;
    return 0;
}

// DEV probe (Issue #479): racer fields (words, halfwords and bytes, directly
// and one pointer down) that differ for every racer, are small, and are not
// just the racer's slot.
std::string character_candidates(const sfr::GuestMemory& memory) {
    std::ostringstream text;
    const uint32_t team = load32(memory, racers_at);
    if (!team) return "none";
    const uint32_t begin = load32(memory, team + 36), end = load32(memory, team + 40);
    const uint32_t count = end > begin && end - begin <= 64 ? (end - begin) / 4 : 0;
    std::vector<uint32_t> racers;
    for (uint32_t i = 0; i < count; ++i) racers.push_back(load32(memory, begin + 4 * i));
    int found = 0;
    const auto check = [&](const char* kind, uint32_t ptr, uint32_t off, auto read) {
        if (found > 60) return;
        std::vector<uint32_t> values;
        for (const uint32_t r : racers) values.push_back(read(r));
        std::vector<bool> seen(64, false);
        bool identity = true;
        for (size_t i = 0; i < values.size(); ++i) {
            const uint32_t v = values[i];
            if (v >= 64 || seen[v]) return;
            seen[v] = true;
            identity = identity && v == i;
        }
        if (identity) return;
        ++found;
        text << ' ' << kind << std::hex << ptr << ':' << off << std::dec << '=';
        for (const uint32_t v : values) text << v << ',';
    };
    const auto word = [&](uint32_t a) { return memory.readable(a, 4) ? load32(memory, a) : 999u; };
    const auto half = [&](uint32_t a) { return memory.readable(a, 2) ? uint32_t(memory.load<uint16_t>(a)) : 999u; };
    const auto byte = [&](uint32_t a) { return memory.readable(a, 1) ? uint32_t(memory.load<uint8_t>(a)) : 999u; };
    for (uint32_t off = 0; off < 0x3000; off += 4) check("w", 0, off, [&](uint32_t r) { return word(r + off); });
    for (uint32_t off = 0; off < 0x3000; off += 2) check("h", 0, off, [&](uint32_t r) { return half(r + off); });
    for (uint32_t off = 0; off < 0x3000; ++off) check("b", 0, off, [&](uint32_t r) { return byte(r + off); });
    for (uint32_t ptr = 0; ptr < 0x1000; ptr += 4) {
        bool pointers = true;
        for (const uint32_t r : racers) {
            const uint32_t p = word(r + ptr);
            pointers = pointers && p >= 0x40000000 && p != 999u && memory.readable(p, 0x400);
        }
        if (!pointers) continue;
        for (uint32_t off = 0; off < 0x400; off += 4) check("pw", ptr, off, [&](uint32_t r) { return word(word(r + ptr) + off); });
        for (uint32_t off = 0; off < 0x400; ++off) check("pb", ptr, off, [&](uint32_t r) { return byte(word(r + ptr) + off); });
    }
    return text.str();
}
std::string racers_text(const sfr::GuestMemory& memory) {
    std::ostringstream text;
    const uint32_t team = load32(memory, racers_at);
    if (!team) return "none";
    const uint32_t begin = load32(memory, team + 36), end = load32(memory, team + 40);
    const uint32_t count = end > begin && end - begin <= 64 ? (end - begin) / 4 : 0;
    const uint32_t settings = load32(memory, team + 4);
    text << "count=" << count;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t racer = load32(memory, begin + 4 * i);
        const uint32_t entry = progress_entry(memory, racer);
        text << " r" << i << "=[id=" << load32(memory, racer + 0x99C) << " cpu=" << load32(memory, racer + 0x74)
             << " lap=" << (entry ? load32(memory, entry + 0x34C) : 99) << " place=" << (entry ? load32(memory, entry + 0x358) : 99)
             << " set=";
        for (uint32_t at = 0; at < 48; at += 4) text << std::hex << load32(memory, settings + 48 * i + at) << std::dec << ',';
        text << ']';
    }
    return text.str();
}
}  // namespace

PPC_FUNC_IMPL(__imp__sub_824D3B10);
// The decompressing file read: its request (r4) has the destination at +24,
// the file offset at +36 and the size at +40. A pack's first 0x1000 bytes are
// read on their own first (to learn its size) and the rest in pieces of at
// most 2 MiB to one buffer, which then holds the whole file from its start
// 0x1000 bytes before the first piece. Once the last piece is in, a text file's
// "World Grand Prix" becomes "Story Mode" (font_text_patch.h).
SFR_CONCURRENT_HOOK(sub_824D3B10) {
    auto& memory = *sfr::active_memory;
    const uint32_t request = ctx.r4.u32;
    const uint32_t dest = load32(memory, request + 24), offset = load32(memory, request + 36), size = load32(memory, request + 40);
    __imp__sub_824D3B10(ctx, base);
    if (offset < 0x1000 || !size || dest < offset) return;
    const uint32_t start = dest - offset, end = offset + size;
    if (!memory.readable(start, 0x1000) || memory.load<uint32_t>(start) != 0x7061636B) return;  // "pack"
    uint8_t head[0x1000];
    std::memcpy(head, memory.base() + start, sizeof head);
    const size_t whole = sfr::font_text::pack_size(head);
    // Only once its last piece is in, and only text files (a font's packs are small).
    if (whole == 0 || whole > end || end - whole >= 0x200000 || whole > 0x1000000 || !memory.readable(start, whole)) return;
    std::vector<uint8_t> pack(whole);
    std::memcpy(pack.data(), memory.base() + start, whole);
    sfr::font_text::PackFont font;
    if (!sfr::font_text::find_pack_font(pack, font)) return;
    // The game's letters for the port's pages (the file with the most).
    if (font.glyph_count > sfr::GrandPrixOverlay::instance().font_glyphs()) {
        auto letters = std::make_shared<sfr::font_text::GameFont>();
        if (sfr::font_text::read_font(pack, *letters)) sfr::GrandPrixOverlay::instance().offer_font(std::move(letters));
    }
    // SFR_GRAND_PRIX_TEXTS=1 lists the texts that name the mode (to find each
    // language's), =all every text of the file.
    static const int trace = [] {
        const char* t = std::getenv("SFR_GRAND_PRIX_TEXTS");
        return !t ? 0 : std::string_view(t) == "all" ? 2 : *t == '1' ? 1 : 0;
    }();
    if (trace) {
        const auto texts = sfr::font_text::strings(pack);
        for (size_t i = 0; i < texts.size(); ++i) {
            const std::string line = sfr::font_text::utf8(texts[i]);
            if (trace == 2 || line.find("rix") != std::string::npos || line.find("RIX") != std::string::npos ||
                line.find("remio") != std::string::npos || line.find("REMIO") != std::string::npos ||
                line.find("\xE3\x83\xA9\xE3\x83\xB3\xE3\x83\x97\xE3\x83\xAA") != std::string::npos)  // "ranpuri" in katakana
                std::cerr << "GRAND_PRIX_TEXT pack=0x" << std::hex << start << std::dec << " index=" << i << " text=" << line << '\n';
        }
    }
    // The menu texts (adv?, 901 strings) name the racers in roster order at
    // 276.. (SONIC, TAILS, ..., METAL SONIC): the standings use them.
    {
        constexpr size_t first_name = 276, names = 17, menu_strings = 901;
        const auto texts = sfr::font_text::strings(pack);
        if (texts.size() == menu_strings) {
            std::vector<std::string> list;
            for (size_t i = 0; i < names; ++i) {
                std::string name = sfr::font_text::utf8(texts[first_name + i]);
                while (!name.empty() && name.back() == ' ') name.pop_back();
                list.push_back(name);
            }
            std::cerr << "GRAND_PRIX_NAMES first=" << list.front() << " last=" << list.back() << '\n';
            sfr::GrandPrixOverlay::instance().set_racer_names(std::move(list));
        }
    }
    const size_t changed = sfr::font_text::replace(pack, sfr::font_text::story_mode_replacements());
    if (changed) memory.write_bytes(start, pack);
    if (changed) std::cerr << "GRAND_PRIX_RENAMED pack=0x" << std::hex << start << std::dec << " size=" << whole << " strings=" << changed << '\n';
}

// ---------------------------------------------------------------- the cup
namespace {
using sfr::grand_prix::Cup;

// The scene manager's settings for the race asked for.
constexpr uint32_t course_byte = 8744, type_byte = 8749, kind_byte = 8750;

struct CupRun {
    Cup armed = Cup::none;  // chosen on the course page, starts with the next Free Race
    bool active = false;    // a cup is under way
    sfr::grand_prix::Standings standings;
    uint32_t counted_race = 0;  // the race whose finish was counted
    // The standings were closed with A: the course page, once it is up, is
    // told "ok" (its course is replaced by the cup's next anyway).
    std::atomic<bool> advance{false};
    // Standings to show once the menus are up (not over the black loading
    // screen): 1 between races, 2 the final ones.
    std::atomic<int> pending{0};
};
CupRun cup;


// The finishes of the race now running, as the progress lists place them.
std::vector<sfr::grand_prix::Finish> finishes(const sfr::GuestMemory& memory) {
    std::vector<sfr::grand_prix::Finish> out;
    const uint32_t team = load32(memory, racers_at);
    if (!team) return out;
    const uint32_t begin = load32(memory, team + 36), end = load32(memory, team + 40);
    const uint32_t count = end > begin && end - begin <= 64 ? (end - begin) / 4 : 0;
    const uint32_t settings = load32(memory, team + 4);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t racer = load32(memory, begin + 4 * i);
        const uint32_t entry = progress_entry(memory, racer);
        if (!racer || !entry) continue;
        sfr::grand_prix::Finish f;
        f.slot = i;
        f.place = load32(memory, entry + 0x358);
        f.character = settings ? load32(memory, settings + 48 * i + 12) : 0;
        f.player = load32(memory, racer + 0x74) != 1;
        out.push_back(f);
    }
    return out;
}

}  // namespace

namespace sfr {
// Free Race's course page: its course buttons are types 204.. (the
// character page's start at 252).
bool course_page(const GuestMemory& memory, uint32_t page) {
    if (!page) return false;
    const uint32_t b0 = load32(memory, page + 300), b1 = load32(memory, page + 304);
    for (uint32_t slot = b0; slot < b1 && slot - b0 < 8 * 64; slot += 8)
        if (const uint32_t b = load32(memory, slot)) {
            const uint32_t type = load32(memory, b + 288);
            if (type >= 204 && type < 252) return true;
        }
    return false;
}

std::atomic<uint32_t> menu_seen_present{0};  // when the course page was last updated

bool grand_prix_menu_input(uint16_t pressed, uint32_t, uint32_t page) {
    auto& memory = *active_memory;
    const bool course = !load32(memory, race_at) && course_page(memory, page);
    auto& overlay = GrandPrixOverlay::instance();
    if (course) menu_seen_present = present_count.load();
    // The standings come up over the first menu page after a cup's race.
    if (page && !load32(memory, race_at) && overlay.page() == GrandPrixOverlay::Page::none)
        if (const int pending = cup.pending.exchange(0)) overlay.show_standings(cup.standings, pending == 2);
    if (course && cup.active && overlay.page() == GrandPrixOverlay::Page::none && cup.advance.exchange(false)) {
        std::cerr << "GRAND_PRIX_NEXT_COURSE course=" << int(cup.standings.next_course()) << '\n';
        nui_say_soon("ok");
    }
    overlay.show_hint(course && overlay.page() == GrandPrixOverlay::Page::none);
    if (!course || !(pressed & gamepad_button::right_shoulder)) return false;
    if (overlay.page() != GrandPrixOverlay::Page::none) return true;
    std::cerr << "GRAND_PRIX_MENU_RB page=0x" << std::hex << page << std::dec << '\n';
    overlay.show_cup_choice();
    return true;
}

void grand_prix_present(double now) {
    // The tag goes with the course page (the menus stop updating it in a race).
    if (present_count.load() - menu_seen_present.load() > 10) GrandPrixOverlay::instance().show_hint(false);
    auto answer = GrandPrixOverlay::instance().poll(now);
    if (!answer) return;
    if (answer->page == GrandPrixOverlay::Page::choose_cup && answer->accepted) {
        cup.armed = answer->cup;
        std::cerr << "GRAND_PRIX_ARMED cup=" << int(cup.armed) << '\n';
        nui_say_soon("ok");
    }
    // A on the standings between two races goes on to the next course.
    if (answer->page == GrandPrixOverlay::Page::standings && answer->accepted && cup.active) cup.advance = true;
}
}  // namespace sfr

PPC_FUNC_IMPL(__imp__sub_8245E6B0);
// The menu's way out (the menu manager's last state): asks the scene manager
// for the scene the menus chose, with its settings (+8740 the scene, 2 a race;
// +8744 the course, +8749 the race type, 0 a Free Race; +8750 1 standard or
// 2 expert). A cup chosen on the course page starts here, and each of its
// races after: the cup's course and kind replace the ones picked.
SFR_HOOK(sub_8245E6B0) {
    __imp__sub_8245E6B0(ctx, base);
    auto& memory = *sfr::active_memory;
    const uint32_t manager = load32(memory, scene_manager_at);
    std::cerr << "GRAND_PRIX_MENU_LEAVE " << scene_request(memory) << '\n';
    if (!manager) return;
    const bool free_race = memory.load<uint32_t>(manager + 8740) == 2 && memory.load<uint8_t>(manager + type_byte) == 0;
    if (cup.armed != Cup::none) {
        const Cup chosen = cup.armed;
        cup.armed = Cup::none;
        cup.active = false;
        if (free_race) {
            // SFR_GRAND_PRIX_RACES=<n> (testing): a cup of the first n courses.
            static const uint32_t races = [] {
                const char* t = std::getenv("SFR_GRAND_PRIX_RACES");
                return t && *t ? uint32_t(std::strtoul(t, nullptr, 10)) : 8u;
            }();
            cup.standings.reset(chosen, races);
            cup.active = true;
            cup.counted_race = 0;
            std::cerr << "GRAND_PRIX_CUP start cup=" << int(chosen) << '\n';
        }
    } else if (cup.active && !free_race) {
        cup.active = false;
        std::cerr << "GRAND_PRIX_CUP abandoned races=" << cup.standings.races() << '\n';
    }
    if (!cup.active || !free_race) return;
    cup.advance = false;
    memory.store<uint8_t>(manager + course_byte, cup.standings.next_course());
    memory.store<uint8_t>(manager + kind_byte, sfr::grand_prix::course_kind(cup.standings.cup()));
    std::cerr << "GRAND_PRIX_CUP race=" << cup.standings.races() + 1 << ' ' << scene_request(memory) << '\n';
}

PPC_FUNC_IMPL(__imp__sub_82247528);
// The race scene's update (the scene is the race, [83E52F8C]): +20 its state
// (3 running), +164 how the race is left: 1 the story's next scene, 2 the
// menus from the results ring, 3 the main menu. A cup's race left for the
// menus from its results counts; the standings come up over the way back to
// the menus (the final standings after the last race). Retry and Replay stay
// in the race and count nothing.
SFR_HOOK(sub_82247528) {
    auto& memory = *sfr::active_memory;
    const uint32_t scene = ctx.r3.u32;
    const uint32_t state = load32(memory, scene + 20), leave = load32(memory, scene + 164);
    static uint32_t told_leave = 0;
    const bool leaving = state == 3 && leave != 0;
    if (leaving && leave != told_leave) std::cerr << "GRAND_PRIX_CHARACTER_PROBE" << character_candidates(memory) << '\n';
    if (leaving && leave != told_leave)
        std::cerr << "GRAND_PRIX_RACE_LEAVE leave=" << leave << " type=" << load32(memory, scene + 156) << " course="
                  << load32(memory, scene + 128) << " kind=" << load32(memory, scene + 160) << ' ' << racers_text(memory) << '\n';
    told_leave = state == 3 ? leave : 0;
    if (leaving && cup.active && cup.counted_race != scene) {
        cup.counted_race = scene;
        if (leave == 2 && load32(memory, scene + 156) == 0) {
            cup.standings.add_race(sfr::grand_prix::by_place(finishes(memory)));
            std::ostringstream table;
            for (const auto& r : cup.standings.table())
                table << ' ' << r.slot << ':' << r.character << (r.player ? "*" : "") << '=' << r.points << "(+" << r.last_points << ')';
            std::cerr << "GRAND_PRIX_STANDINGS races=" << cup.standings.races() << table.str() << '\n';
            const bool last = cup.standings.finished();
            cup.pending = last ? 2 : 1;
            if (last) {
                cup.active = false;
                std::cerr << "GRAND_PRIX_CUP finished\n";
            }
        } else {
            cup.active = false;
            std::cerr << "GRAND_PRIX_CUP abandoned leave=" << leave << " races=" << cup.standings.races() << '\n';
        }
    }
    __imp__sub_82247528(ctx, base);
}
