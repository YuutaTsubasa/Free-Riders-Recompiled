#include "font_text_patch.h"

#include <cstring>
#include <map>

namespace sfr::font_text {
namespace {
uint32_t u32(std::span<const uint8_t> d, size_t at) {
    return uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | d[at + 3];
}
uint16_t u16(std::span<const uint8_t> d, size_t at) { return uint16_t(d[at] << 8 | d[at + 1]); }
void put32(std::span<uint8_t> d, size_t at, uint32_t v) {
    d[at] = uint8_t(v >> 24);
    d[at + 1] = uint8_t(v >> 16);
    d[at + 2] = uint8_t(v >> 8);
    d[at + 3] = uint8_t(v);
}

// The offset table: (table position, entry count), or false. Version 1 counts
// its entries in the u16 at +8 and lists them from +16; version 2 (adv) has
// two u16 counts that add up, and lists them from +20.
bool layout(std::span<const uint8_t> d, size_t& table, size_t& count) {
    if (d.size() < 24 || std::memcmp(d.data(), "pack", 4) != 0) return false;
    if (d[5] == 1) {
        count = u16(d, 8);
        table = 16;
    } else if (d[5] == 2) {
        count = size_t(u16(d, 8)) + u16(d, 10);
        table = 20;
    } else {
        return false;
    }
    return count > 0 && count < 4096 && table + 4 * (count + 1) <= d.size();
}
}  // namespace

size_t pack_size(std::span<const uint8_t> head) {
    size_t table = 0, count = 0;
    if (!layout(head, table, count)) return 0;
    return u32(head, table + 4 * count);
}

bool find_pack_font(std::span<const uint8_t> d, PackFont& font) {
    size_t table = 0, count = 0;
    if (!layout(d, table, count)) return false;
    const auto offset = [&](size_t i) { return size_t(u32(d, table + 4 * i)); };
    for (size_t i = 0; i + 2 < count; ++i) {
        const size_t fa = offset(i), fb = offset(i + 1), sa = offset(i + 2), sb = offset(i + 3);
        if (fa + 60 > d.size() || fb > d.size() || sa + 20 > d.size() || sb > d.size() || fb < fa || sb < sa) continue;
        if (std::memcmp(d.data() + fa, "FONTDATF", 8) != 0 || std::memcmp(d.data() + sa, "FONTSTLB", 8) != 0) continue;
        const size_t glyphs = u32(d, fa + 16);
        if (fa + 60 + 16 * glyphs > fb) return false;
        font = {fa + 60, glyphs, sa, sb};
        return true;
    }
    return false;
}

namespace {
// Glyph number -> UTF-16 code, and back.
void glyph_maps(std::span<const uint8_t> d, const PackFont& f, std::map<uint32_t, char16_t>& code_of,
                std::map<char16_t, uint32_t>& number_of) {
    for (size_t i = 0; i < f.glyph_count; ++i) {
        const size_t at = f.glyphs_at + 16 * i;
        const char16_t code = char16_t(u16(d, at + 8));
        const uint32_t number = u16(d, at + 10);
        code_of[number] = code;
        number_of.emplace(code, number);
    }
    // Glyph 0 is the space.
    if (!code_of.count(0)) code_of[0] = u' ';
    number_of.emplace(u' ', 0);
}

// Each string's position and its glyph numbers (up to the end mark).
struct Run {
    size_t at = 0;
    std::vector<uint32_t> values;
};
std::vector<Run> runs(std::span<const uint8_t> d, const PackFont& f) {
    std::vector<Run> out;
    const size_t count = u32(d, f.strings_at + 16);
    if (f.strings_at + 20 + 4 * count > f.strings_end) return out;
    for (size_t i = 0; i < count; ++i) {
        Run run;
        run.at = f.strings_at + u32(d, f.strings_at + 20 + 4 * i);
        for (size_t at = run.at; at + 4 <= f.strings_end; at += 4) {
            const uint32_t v = u32(d, at);
            if (v == end_of_string) break;
            run.values.push_back(v);
        }
        out.push_back(std::move(run));
    }
    return out;
}

std::u16string text_of(const std::vector<uint32_t>& values, const std::map<uint32_t, char16_t>& code_of) {
    std::u16string text;
    for (const uint32_t v : values) {
        const auto found = code_of.find(v);
        text.push_back(v >> 24 || found == code_of.end() ? u'�' : found->second);
    }
    return text;
}
}  // namespace

std::vector<std::u16string> strings(std::span<const uint8_t> d) {
    std::vector<std::u16string> out;
    PackFont f;
    if (!find_pack_font(d, f)) return out;
    std::map<uint32_t, char16_t> code_of;
    std::map<char16_t, uint32_t> number_of;
    glyph_maps(d, f, code_of, number_of);
    for (const Run& run : runs(d, f)) out.push_back(text_of(run.values, code_of));
    return out;
}

size_t replace(std::span<uint8_t> d, std::span<const Replacement> replacements) {
    PackFont f;
    if (!find_pack_font(d, f)) return 0;
    std::map<uint32_t, char16_t> code_of;
    std::map<char16_t, uint32_t> number_of;
    glyph_maps(d, f, code_of, number_of);
    size_t replaced = 0;
    for (const Run& run : runs(d, f)) {
        const std::u16string text = text_of(run.values, code_of);
        for (const Replacement& r : replacements) {
            if (text != r.from || r.to.size() > run.values.size()) continue;
            std::vector<uint32_t> glyphs;
            for (const char16_t c : r.to) {
                const auto found = number_of.find(c);
                if (found == number_of.end()) break;
                glyphs.push_back(found->second);
            }
            if (glyphs.size() != r.to.size()) continue;
            size_t at = run.at;
            for (const uint32_t g : glyphs) put32(d, at, g), at += 4;
            // The rest of the old string reads as its end.
            for (size_t i = glyphs.size(); i < run.values.size(); ++i) put32(d, at, end_of_string), at += 4;
            ++replaced;
            break;
        }
    }
    return replaced;
}

std::u16string utf16(std::string_view s) {
    std::u16string out;
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        uint32_t cp = 0;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6 && i + 1 < s.size()) cp = (c & 0x1F) << 6 | (s[i + 1] & 0x3F), n = 2;
        else if ((c >> 4) == 14 && i + 2 < s.size()) cp = (c & 0x0F) << 12 | (s[i + 1] & 0x3F) << 6 | (s[i + 2] & 0x3F), n = 3;
        else cp = 0xFFFD;
        out.push_back(char16_t(cp));
        i += n;
    }
    return out;
}

std::string utf8(std::u16string_view text) {
    std::string out;
    for (const char16_t c : text) {
        if (c < 0x80) out.push_back(char(c));
        else if (c < 0x800) out.push_back(char(0xC0 | c >> 6)), out.push_back(char(0x80 | (c & 0x3F)));
        else out.push_back(char(0xE0 | c >> 12)), out.push_back(char(0x80 | (c >> 6 & 0x3F))), out.push_back(char(0x80 | (c & 0x3F)));
    }
    return out;
}

std::span<const Replacement> story_mode_replacements() {
    static const std::vector<Replacement> table = [] {
        // The mode's name as each language's text files have it, and the new one.
        const std::pair<const char*, const char*> pairs[] = {
            {"World Grand Prix", "Story Mode"},
            {"WORLD GRAND PRIX", "STORY MODE"},
            {"ワールドグランプリ", "ストーリーモード"},
        };
        std::vector<Replacement> out;
        for (const auto& [from, to] : pairs) out.push_back({utf16(from), utf16(to)});
        return out;
    }();
    return table;
}

}  // namespace sfr::font_text
