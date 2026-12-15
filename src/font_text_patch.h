#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Changing a text of the game at run time (Issue #479: "World Grand Prix"
// becomes "Story Mode"). The game's texts are not strings but glyph numbers
// of a font each text file carries (docs/translation.md,
// scripts/sfr_font_text.py): a "pack" whose FONTDATF entry lists the glyphs
// (16 bytes each: ink width, left bearing, UTF-16 code, glyph number, right
// spacing) and whose FONTSTLB entry holds the strings, each a run of
// big-endian 32-bit glyph numbers ending in 0x01000000. A string is changed
// in place, in the file's bytes once the game has read them: only into a text
// that is not longer and whose every character the file's own font draws, so
// nothing moves and nothing is drawn that the game does not have.
namespace sfr::font_text {

inline constexpr uint32_t end_of_string = 0x01000000;

struct Replacement {
    std::u16string from;  // the whole string as the game has it
    std::u16string to;
};

// Where a pack's font entries are, or nothing (not a pack, no font, cut short).
struct PackFont {
    size_t glyphs_at = 0, glyph_count = 0;  // FONTDATF's glyph records
    size_t strings_at = 0, strings_end = 0; // FONTSTLB
};
bool find_pack_font(std::span<const uint8_t> pack, PackFont& font);
// The pack's whole size from its offset table (0 when it is not a pack).
size_t pack_size(std::span<const uint8_t> head);

// The texts of every string (glyph numbers back to UTF-16; other control
// values as U+FFFD), for tracing.
std::vector<std::u16string> strings(std::span<const uint8_t> pack);

// Rewrites every string that is exactly a replacement's `from` with its `to`.
// Returns how many were rewritten; a replacement whose `to` is longer than the
// string, or has a character the font lacks, is left out.
size_t replace(std::span<uint8_t> pack, std::span<const Replacement> replacements);

// UTF-8 to UTF-16 (for the tables in the code).
std::u16string utf16(std::string_view utf8);
std::string utf8(std::u16string_view text);

// World Grand Prix to Story Mode in the game's six languages.
std::span<const Replacement> story_mode_replacements();

}  // namespace sfr::font_text
