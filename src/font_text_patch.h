#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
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
    size_t pages_at = 0, pages_end = 0;     // the glyph pages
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

// The font itself, to draw the port's own pages with the game's letters
// (grand_prix_overlay.h). Read from the player's files as the game loads
// them; nothing of it is kept anywhere else.
struct GameFont {
    struct Glyph {
        int32_t width = 0, left = 0, right = 0;  // ink width, left bearing, right spacing
        uint32_t number = 0;                     // cell
    };
    std::map<char16_t, Glyph> glyphs;
    struct Page {
        uint32_t height = 0;          // 512 wide
        std::vector<uint8_t> rgba;    // straight alpha
    };
    std::vector<Page> pages;
    uint32_t cells_per_page = 0;
    static constexpr uint32_t cell_w = 23, cell_h = 34, per_row = 22, page_w = 512;
    static constexpr float baseline = 27, size = 22;  // in the cell; the em the glyphs were drawn at
    const Glyph* find(char16_t code) const;
};
// False when the pack has no font or its pages are not the expected kind.
bool read_font(std::span<const uint8_t> pack, GameFont& font);

// World Grand Prix to Story Mode, for the game's language (1 English,
// 2 Japanese, 3 German, 4 French, 5 Spanish, 6 Italian).
std::span<const Replacement> story_mode_replacements(uint32_t xbox_language);

}  // namespace sfr::font_text
