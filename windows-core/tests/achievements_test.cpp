// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only synthetic XDBF, store and enumerator tests. --private-image separately checks a supplied game image.
#include <Windows.h>
#include "achievements.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::string(#x) + " at line " + std::to_string(__LINE__)); } while (0)

namespace fs = std::filesystem;
using namespace core::ach;

static uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
static uint64_t be64(const uint8_t* p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }
static std::u16string wide_at(const std::vector<uint8_t>& buffer, uint32_t base, uint32_t address) {
    std::u16string out;
    for (size_t at = address - base;; at += 2) {
        const char16_t c = char16_t(buffer.at(at) << 8 | buffer.at(at + 1));
        if (!c) return out;
        out.push_back(c);
    }
}
static std::u16string widen(const std::string& ascii) { return std::u16string(ascii.begin(), ascii.end()); }

static int real_image() {
    fs::path directory = CORE_ACH_IMAGE_DIR;
    if (const char* override_path = std::getenv("CORE_ACH_IMAGE_DIR")) directory = override_path;
    if (directory.empty() || !fs::is_regular_file(directory / "image.bin") ||
        !fs::is_regular_file(directory / "image.tsv") || !fs::is_regular_file(directory / "xex_header.bin")) {
        std::puts("SKIP achievements private image: set CORE_ACH_IMAGE_DIR to a prepared image directory"); return 77;
    }
    const auto xdbf = read_title_xdbf_from_directory(directory);
    CHECK(xdbf && xdbf->size() > 0x10000);
    const auto table = parse_achievements(*xdbf);
    CHECK(table.title_id == 0x5345084D);
    CHECK(table.items.size() == 50);
    CHECK(table.total_gamerscore() == 1000);
    CHECK(table.languages == (std::vector<uint32_t>{1, 2, 3, 4, 5, 6}));
    std::set<uint32_t> ids, images;
    const Xdbf container(*xdbf);
    for (const auto& item : table.items) {
        CHECK(ids.insert(item.id).second);
        CHECK(item.gamerscore > 0 && item.gamerscore <= 50);
        CHECK(!item.label.get(1).empty() && !item.description.get(1).empty() && !item.unachieved.get(1).empty());
        for (const auto language : table.languages) CHECK(item.label.by_language.count(language));
        const auto image = container.find(xdbf_ns_image, item.image_id);
        CHECK(image.size() > 8 && image[1] == 'P' && image[2] == 'N' && image[3] == 'G');  // icon is a PNG
        images.insert(item.image_id);
    }
    CHECK(images.size() == 50);
    const auto* first = table.find(6);
    CHECK(first && first->gamerscore == 10 && first->image_id == 3);
    CHECK(!first->label.get(3).empty() && first->label.get(3) != first->label.get(1));
    CHECK(first->flags == 14 && !first->secret());
    const auto* last = table.find(59);
    CHECK(last && last->gamerscore == 30 && last->image_id == 51);
    CHECK(!table.find(1) && !table.find(60));
    // Missing language falls back to English.
    CHECK(first->label.get(99) == first->label.get(1));

    // Resource discovery from the XEX header.
    std::ifstream header_in(directory / "xex_header.bin", std::ios::binary);
    const std::vector<uint8_t> header((std::istreambuf_iterator<char>(header_in)), {});
    const auto resources = xex_resources(header);
    CHECK(resources.size() == 22);
    bool found = false;
    for (const auto& r : resources) if (r.name == "5345084D") { found = true; CHECK(r.address == 0x83E60000 && r.size == 0xB247D); }
    CHECK(found);
    CHECK(xex_resources({}).empty());
    std::puts("achievements private image OK");
    return 0;
}

static void synthetic_image() {
    // Independently authored records exercise the published container layout without game text or bytes.
    const auto put = [](std::vector<uint8_t>& bytes, size_t at, uint64_t value, size_t width) {
        for (size_t i = 0; i < width; ++i) bytes.at(at + i) = uint8_t(value >> ((width - i - 1) * 8));
    };
    const char* text[2][9] = {
        {"Paper Kite", "The kite is airborne.", "Fly a paper kite.",
         "Stone Bridge", "The stone bridge is finished.", "Build a stone bridge.",
         "Amber Star", "A star is painted.", "Paint an amber star."},
        {"Papierdrache", "Der Drache fliegt.", "Lass einen Drachen fliegen.",
         "Steinbruecke", "Die Bruecke ist fertig.", "Baue eine Steinbruecke.",
         "Bernsteinstern", "Ein Stern ist gemalt.", "Male einen Stern."}
    };
    std::vector<uint8_t> title(16), records(14 + 3 * 36);
    std::memcpy(title.data(), "XTHD", 4); put(title, 12, 0x12345678, 4);
    std::memcpy(records.data(), "XACH", 4); put(records, 12, 3, 2);
    for (size_t i = 0; i < 3; ++i) {
        const size_t at = 14 + i * 36;
        put(records, at, 21 + i, 2);
        for (size_t k = 0; k < 3; ++k) put(records, at + 2 + k * 2, 1 + i * 3 + k, 2);
        put(records, at + 8, 101 + i, 4);
        put(records, at + (i == 1 ? 14 : 12), 5 + i * 10, 2); // Cover both supported gamerscore encodings.
        put(records, at + 16, i == 1 ? 12 : 10, 4);
    }
    std::vector<uint8_t> xdbf(24 + 4 * 18);
    std::memcpy(xdbf.data(), "XDBF", 4); put(xdbf, 4, 0x10000, 4);
    put(xdbf, 8, 4, 4); put(xdbf, 12, 4, 4);
    size_t entry = 0;
    const auto append = [&](uint16_t ns, uint64_t id, const std::vector<uint8_t>& bytes) {
        const size_t at = 24 + entry++ * 18;
        put(xdbf, at, ns, 2); put(xdbf, at + 2, id, 8);
        put(xdbf, at + 10, xdbf.size() - (24 + 4 * 18), 4); put(xdbf, at + 14, bytes.size(), 4);
        xdbf.insert(xdbf.end(), bytes.begin(), bytes.end());
    };
    append(xdbf_ns_metadata, 0x58544844, title); append(xdbf_ns_metadata, 0x58414348, records);
    for (size_t language = 0; language < 2; ++language) {
        std::vector<uint8_t> strings(14);
        std::memcpy(strings.data(), "XSTR", 4); put(strings, 12, 9, 2);
        for (size_t i = 0; i < 9; ++i) {
            const size_t at = strings.size(), size = std::strlen(text[language][i]);
            strings.resize(at + 4); put(strings, at, i + 1, 2); put(strings, at + 2, size, 2);
            strings.insert(strings.end(), text[language][i], text[language][i] + size);
        }
        append(xdbf_ns_strings, language == 0 ? 1 : 3, strings);
    }
    const auto table = parse_achievements(xdbf);
    CHECK(table.title_id == 0x12345678 && table.items.size() == 3 && table.total_gamerscore() == 45);
    CHECK(table.languages == (std::vector<uint32_t>{1, 3}));
    const auto* first = table.find(21);
    CHECK(first && first->label.get(1) == "Paper Kite" && first->label.get(3) == "Papierdrache");
    CHECK(first->label.get(99) == "Paper Kite" && first->flags == 10 && !first->secret());
    CHECK(table.find(22)->gamerscore == 15 && !table.find(20) && !table.find(24));
    std::vector<uint8_t> header(52);
    std::memcpy(header.data(), "XEX2", 4); put(header, 0x14, 1, 4);
    put(header, 0x18, 0x2FF, 4); put(header, 0x1C, 32, 4); put(header, 32, 20, 4);
    std::memcpy(header.data() + 36, "12345678", 8); put(header, 44, 0x12340000, 4); put(header, 48, xdbf.size(), 4);
    const auto resources = xex_resources(header);
    CHECK(resources.size() == 1 && resources[0].name == "12345678" && resources[0].address == 0x12340000 && resources[0].size == xdbf.size());
    CHECK(read_title_xdbf(header, [&](uint32_t address, uint8_t* out, size_t size) {
        CHECK(address == 0x12340000 && size <= xdbf.size()); std::memcpy(out, xdbf.data(), size); return true;
    }) == xdbf);
    CHECK(xex_resources({}).empty());

    // Malformed input is rejected, not crashed on.
    bool threw = false;
    try { parse_achievements(std::span<const uint8_t>(xdbf.data(), 100)); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);
    threw = false;
    try { const std::vector<uint8_t> junk(64, 0x41); Xdbf x(junk); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);

    // Enumerator layout against a fake guest buffer.
    constexpr uint32_t base = 0x40010000;
    const uint32_t flags = detail_label | detail_description | detail_unachieved;
    const uint64_t when = 133000000000000000ull;
    AchievementEnumeration enumeration(table, {{22, when}}, 1, flags, 0, 3);
    CHECK(enumeration.remaining() == 3);
    CHECK(enumeration.buffer_size() >= 3 * details_size);
    std::vector<uint8_t> buffer(enumeration.buffer_size(), 0xEE);
    size_t used = 0;
    const uint32_t items = enumeration.fill(base, buffer.data(), buffer.size(), &used);
    CHECK(items == 3 && used <= buffer.size() && enumeration.remaining() == 0);
    const uint8_t* r0 = buffer.data();
    CHECK(be32(r0) == 21 && be32(r0 + 16) == 101 && be32(r0 + 20) == 5 && be64(r0 + 24) == 0);
    CHECK(be32(r0 + 32) == 10);  // type 2 + show-unachieved, not achieved
    CHECK(wide_at(buffer, base, be32(r0 + 4)) == widen("Paper Kite"));
    CHECK(wide_at(buffer, base, be32(r0 + 12)) == widen("Fly a paper kite."));
    CHECK(wide_at(buffer, base, be32(r0 + 8)) == widen("Fly a paper kite."));  // locked: shows how to unlock
    CHECK(be32(r0 + 4) == base + details_size);
    // Second record starts right after the first one's strings and is unlocked.
    const uint32_t second = be32(r0 + 12) + uint32_t((wide_at(buffer, base, be32(r0 + 12)).size() + 1) * 2) - base;
    const uint8_t* r1 = buffer.data() + second;
    CHECK(be32(r1) == 22 && be64(r1 + 24) == when && (be32(r1 + 32) & flag_achieved) && (be32(r1 + 32) & 0xFFFF) == 12);
    CHECK(wide_at(buffer, base, be32(r1 + 8)) == widen("The stone bridge is finished."));
    // No strings requested: bare 36-byte records with null pointers.
    AchievementEnumeration bare(table, {}, 1, 0, 2, 10);
    CHECK(bare.remaining() == 1 && bare.buffer_size() == details_size + 6);
    std::vector<uint8_t> small(details_size);
    CHECK(bare.fill(base, small.data(), small.size()) == 1 && be32(small.data()) == 23 && be32(small.data() + 4) == 0);
    // Too-small buffers write nothing; partial buffers resume.
    AchievementEnumeration partial(table, {}, 1, detail_label, 0, 3);
    std::vector<uint8_t> tiny(details_size);
    CHECK(partial.fill(base, tiny.data(), tiny.size()) == 0 && partial.remaining() == 3);
    std::vector<uint8_t> chunk(80);
    uint32_t total = 0, rounds = 0;
    while (partial.remaining()) { const auto got = partial.fill(base, chunk.data(), chunk.size()); CHECK(got > 0); total += got; ++rounds; }
    CHECK(total == 3 && rounds > 1);

    // Registry: handles, no-more-items, release.
    uint32_t handle = 0;
    CHECK(register_enumerator(AchievementEnumeration(table, {}, 1, flags, 0, 2), handle) == 0 && is_enumerator_handle(handle));
    std::vector<uint8_t> big(4096);
    uint32_t got = 0; size_t used2 = 0;
    CHECK(enumerate(handle, base, big.data(), big.size(), got, used2) == 0 && got == 2 && used2 > 0);
    CHECK(enumerate(handle, base, big.data(), big.size(), got, used2) == 18 && got == 0);
    CHECK(release_enumerator(handle) && !release_enumerator(handle));
    CHECK(enumerate(handle, base, big.data(), big.size(), got, used2) == 6);
    CHECK(!is_enumerator_handle(0x72400004));
}

static void store_tests() {
    const fs::path root = fs::current_path() / ("ach-test-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(root);
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code e; fs::remove_all(p, e); } } cleanup{root};
    const uint64_t xuid = 0xE000C56DDFFD8EA0ull;
    const auto path = store_path(root, xuid);
    CHECK(path == root / "E000C56DDFFD8EA0" / "achievements.json");

    int notified = 0;
    set_unlock_callback([&](const Achievement& a, uint64_t) { CHECK(a.id == 6); ++notified; });
    Achievement dummy; dummy.id = 6;
    notify_unlock(dummy, 1);
    CHECK(notified == 1);
    set_unlock_callback({});
    notify_unlock(dummy, 1);
    CHECK(notified == 1);

    {
        AchievementStore store(path, xuid);
        CHECK(store.load() && store.snapshot().empty());  // missing file: empty store
        CHECK(store.unlock(6, 1000) == AchievementStore::Result::unlocked);
        CHECK(store.unlock(6, 2000) == AchievementStore::Result::already_unlocked);  // idempotent, keeps first time
        CHECK(store.unlock(59, 3000) == AchievementStore::Result::unlocked);
        CHECK(*store.unlocked_at(6) == 1000 && !store.unlocked_at(7));
    }
    CHECK(fs::exists(path) && !fs::exists(fs::path(path).concat(".tmp")));
    {
        AchievementStore store(path, xuid);
        CHECK(store.load());
        const auto state = store.snapshot();
        CHECK(state.size() == 2 && state.at(6) == 1000 && state.at(59) == 3000);
        CHECK(store.unlock(11, 18446744073709551615ull) == AchievementStore::Result::unlocked);
    }
    {
        AchievementStore store(path, xuid);
        CHECK(store.load() && *store.unlocked_at(11) == 18446744073709551615ull && store.snapshot().size() == 3);
    }
    {
        std::ifstream in(path); const std::string text((std::istreambuf_iterator<char>(in)), {});
        CHECK(text.find("\"xuid\": \"E000C56DDFFD8EA0\"") != std::string::npos && text.find("\"version\": 1") != std::string::npos);
    }
    // A damaged file is moved aside, the store starts empty and keeps working.
    { std::ofstream out(path, std::ios::binary | std::ios::trunc); out << "{\"version\": 1, \"unlocked\": [{\"id\": "; }
    {
        AchievementStore store(path, xuid);
        CHECK(!store.load() && store.snapshot().empty());
        CHECK(fs::exists(fs::path(path).concat(".corrupt")) && !fs::exists(path));
        CHECK(store.unlock(7, 5) == AchievementStore::Result::unlocked);
    }
    // Wrong version is also treated as unreadable.
    { std::ofstream out(path, std::ios::binary | std::ios::trunc); out << "{\"version\": 2, \"unlocked\": []}"; }
    { AchievementStore store(path, xuid); CHECK(!store.load()); }
    // Unlock fails cleanly when the directory cannot be created.
    {
        std::ofstream(root / "blocker") << "x";
        AchievementStore store(root / "blocker" / "x" / "achievements.json", xuid);
        CHECK(store.load() && store.unlock(6, 1) == AchievementStore::Result::write_failed && !store.unlocked_at(6));
    }
}

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--private-image") return real_image();
    CHECK(argc == 1);
    store_tests();
    synthetic_image();
    std::printf("achievements_test OK\n");
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
