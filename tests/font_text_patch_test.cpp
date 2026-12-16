#include "font_text_patch.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

using namespace sfr::font_text;

void put32(std::vector<uint8_t>& d, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) d.push_back(uint8_t(v >> s));
}
void put16(std::vector<uint8_t>& d, uint16_t v) {
    d.push_back(uint8_t(v >> 8));
    d.push_back(uint8_t(v));
}

// A version-1 pack as the game's font files are: FONTDATF with a glyph for
// each character of `alphabet` (numbered from 1; 0 is the space), a page entry
// and FONTSTLB with `texts`.
std::vector<uint8_t> make_pack(const std::u16string& alphabet, const std::vector<std::u16string>& texts, bool with_page = false) {
    std::vector<uint8_t> font = {'F', 'O', 'N', 'T', 'D', 'A', 'T', 'F'};
    font.resize(16, 0);
    put32(font, uint32_t(alphabet.size()));
    font.resize(60, 0);
    for (size_t i = 0; i < alphabet.size(); ++i) {
        put32(font, 10);                     // ink width
        put32(font, 0);                      // left bearing
        put16(font, uint16_t(alphabet[i]));  // code
        put16(font, uint16_t(i + 1));        // glyph number
        put32(font, 1);                      // right spacing
    }
    put32(font, 0);
    std::vector<uint8_t> pages(16, 0x11);
    if (with_page) {
        // One page of one row of cells (512 x 34), the DDS's pixels B, G, R,
        // A; glyph 1's cell has a single texel (30, 20, 10, 255) at its corner.
        constexpr uint32_t width = 512, height = 34, header = 64;
        const uint32_t size = 128 + width * height * 4;
        pages.clear();
        put16(pages, 1);
        put16(pages, 1);
        put32(pages, header);
        put32(pages, size);
        pages.push_back(0x11);
        pages.push_back('p');
        pages.push_back(0);
        pages.resize(header, 0);
        std::vector<uint8_t> dds(128, 0);
        dds[0] = 'D', dds[1] = 'D', dds[2] = 'S', dds[3] = ' ';
        dds[12] = uint8_t(height), dds[16] = uint8_t(width & 0xFF), dds[17] = uint8_t(width >> 8);
        dds.resize(size, 0);
        const size_t texel = 128 + size_t(23) * 4;
        dds[texel] = 10, dds[texel + 1] = 20, dds[texel + 2] = 30, dds[texel + 3] = 255;
        pages.insert(pages.end(), dds.begin(), dds.end());
    }
    std::vector<uint8_t> strings = {'F', 'O', 'N', 'T', 'S', 'T', 'L', 'B'};
    strings.resize(16, 0);
    put32(strings, uint32_t(texts.size()));
    const size_t first = 20 + 4 * texts.size();
    std::vector<uint8_t> bodies;
    for (const auto& text : texts) {
        put32(strings, uint32_t(first + bodies.size()));
        for (const char16_t c : text) {
            const size_t at = alphabet.find(c);
            put32(bodies, c == u' ' ? 0 : uint32_t(at + 1));
        }
        put32(bodies, end_of_string);
    }
    strings.insert(strings.end(), bodies.begin(), bodies.end());
    std::vector<uint8_t> pack = {'p', 'a', 'c', 'k', 0, 1, 3, 0};
    put16(pack, 3);
    pack.resize(16, 0);
    const uint32_t a = 32, b = a + uint32_t(font.size()), c = b + uint32_t(pages.size()), e = c + uint32_t(strings.size());
    for (const uint32_t o : {a, b, c, e}) put32(pack, o);
    pack.insert(pack.end(), font.begin(), font.end());
    pack.insert(pack.end(), pages.begin(), pages.end());
    pack.insert(pack.end(), strings.begin(), strings.end());
    return pack;
}

}  // namespace

int main() try {
    require(utf8(utf16("ワールドグランプリ")) == "ワールドグランプリ", "UTF-8 round trip");
    const std::u16string alphabet = u"WorldGanPixSyMetFeRc";
    auto pack = make_pack(alphabet, {u"World Grand Prix", u"Free Race", u"World Grand Prix Race"});
    require(pack_size(pack) == pack.size(), "the pack's size from its table");
    PackFont font;
    require(find_pack_font(pack, font) && font.glyph_count == alphabet.size(), "the font entries are found");
    auto texts = strings(pack);
    require(texts.size() == 3 && texts[0] == u"World Grand Prix", "strings read back");
    require(texts[1] == u"Free Race", "every string reads back");

    // The font itself.
    GameFont game;
    require(!read_font(pack, game), "no pages: no font");
    const auto with_page = make_pack(alphabet, {u"World"}, true);
    require(read_font(with_page, game), "the font reads");
    require(game.pages.size() == 1 && game.pages[0].height == 34 && game.cells_per_page == 22, "its page");
    const auto* w = game.find(u'W');
    require(w && w->number == 1 && w->width == 10 && w->right == 1 && !game.find(u'Q'), "its glyphs");
    const uint8_t* corner = game.pages[0].rgba.data() + 23 * 4;
    require(corner[0] == 30 && corner[1] == 20 && corner[2] == 10 && corner[3] == 255, "B, G, R, A become R, G, B, A");

    const std::vector<Replacement> story = {{u"World Grand Prix", u"Story Mode"}};
    require(replace(pack, story) == 1, "only the whole string is replaced");
    texts = strings(pack);
    require(texts[0] == u"Story Mode", "the new text");
    require(texts[2] == u"World Grand Prix Race", "a longer string that contains it stays");
    require(pack_size(pack) == pack.size(), "nothing moved");

    // A text longer than the string, or with a character the font lacks, is left out.
    auto other = make_pack(alphabet, {u"World Grand Prix"});
    const std::vector<Replacement> longer = {{u"World Grand Prix", u"World Grand Prix Mode"}};
    const std::vector<Replacement> missing = {{u"World Grand Prix", u"Story Mode?"}};
    require(replace(other, longer) == 0 && replace(other, missing) == 0, "impossible replacements are skipped");
    require(strings(other)[0] == u"World Grand Prix", "and leave the string as it was");

    std::vector<uint8_t> junk = {'p', 'a', 'c', 'k', 0, 9};
    junk.resize(64, 0);
    require(!find_pack_font(junk, font) && replace(junk, story) == 0, "not a pack we know: untouched");
    std::vector<uint8_t> cut(pack.begin(), pack.begin() + 40);
    require(!find_pack_font(cut, font), "a pack cut short: no font");

    // Story Mode's name per language: French and Spanish menus keep the
    // English name (with a line break, read as U+FFFD), each gets its own word.
    const auto to_for = [](uint32_t language, const std::u16string& from) {
        for (const Replacement& r : story_mode_replacements(language))
            if (r.from == from) return r.to;
        return std::u16string();
    };
    require(to_for(1, u"World Grand Prix") == u"Story Mode", "English");
    require(to_for(2, u"ワールドグランプリ").size() == 8, "Japanese");
    require(to_for(3, u"Weltmeister-�schaft") == u"Story-Modus", "German, two lines");
    require(to_for(4, u"World Grand �Prix ") == u"Mode Histoire", "French");
    require(to_for(5, u"World Grand �Prix ") == u"Modo Historia", "Spanish");
    require(to_for(6, u"Gran Premio�Mondiale") == u"Modalità Storia", "Italian");
    require(to_for(9, u"World Grand Prix") == u"Story Mode", "unknown language: English");
    for (uint32_t language = 1; language <= 6; ++language)
        for (const Replacement& r : story_mode_replacements(language))
            require(r.to.size() <= r.from.size(), "every new name fits in the old one");

    std::cout << "font_text_patch: ok\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "font_text_patch: " << e.what() << '\n';
    return 1;
}
