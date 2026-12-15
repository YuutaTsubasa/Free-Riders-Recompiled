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
std::vector<uint8_t> make_pack(const std::u16string& alphabet, const std::vector<std::u16string>& texts) {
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

    std::cout << "font_text_patch: ok\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "font_text_patch: " << e.what() << '\n';
    return 1;
}
