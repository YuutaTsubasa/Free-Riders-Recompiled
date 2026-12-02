// SPDX-License-Identifier: GPL-3.0-only
// Ported from YuutaTsubasa/Free-Riders-Recompiled 62275815f8 (GPL-3.0), src/input_bindings.cpp.
#include "input_bindings.h"
#include "settings.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <functional>

namespace core {
namespace {
constexpr std::array<const char*, input_action_count> action_names{
    "a", "b", "x", "y",
    "left_shoulder", "right_shoulder", "left_trigger", "right_trigger",
    "start", "back", "left_thumb", "right_thumb",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
    "left_stick_up", "left_stick_down", "left_stick_left", "left_stick_right",
    "right_stick_up", "right_stick_down", "right_stick_left", "right_stick_right"};

// The keys worth a name. Letters and digits are themselves; the rest are
// Windows virtual-key codes.
struct NamedKey { int key; const char* name; };
constexpr NamedKey named_keys[] = {
    {0x08, "Backspace"}, {0x09, "Tab"}, {0x0D, "Enter"}, {0x10, "Shift"}, {0x11, "Ctrl"}, {0x12, "Alt"},
    {0x14, "Caps Lock"}, {0x1B, "Escape"}, {0x20, "Space"}, {0x21, "Page Up"}, {0x22, "Page Down"},
    {0x23, "End"}, {0x24, "Home"}, {0x25, "Left"}, {0x26, "Up"}, {0x27, "Right"}, {0x28, "Down"},
    {0x2D, "Insert"}, {0x2E, "Delete"},
    {0x60, "Numpad 0"}, {0x61, "Numpad 1"}, {0x62, "Numpad 2"}, {0x63, "Numpad 3"}, {0x64, "Numpad 4"},
    {0x65, "Numpad 5"}, {0x66, "Numpad 6"}, {0x67, "Numpad 7"}, {0x68, "Numpad 8"}, {0x69, "Numpad 9"},
    {0x6A, "Numpad *"}, {0x6B, "Numpad +"}, {0x6D, "Numpad -"}, {0x6E, "Numpad ."}, {0x6F, "Numpad /"},
    {0x70, "F1"}, {0x71, "F2"}, {0x72, "F3"}, {0x73, "F4"}, {0x74, "F5"}, {0x75, "F6"},
    {0x76, "F7"}, {0x77, "F8"}, {0x78, "F9"}, {0x79, "F10"}, {0x7A, "F11"}, {0x7B, "F12"},
    {0xBA, ";"}, {0xBB, "="}, {0xBC, ","}, {0xBD, "-"}, {0xBE, "."}, {0xBF, "/"}, {0xC0, "`"},
    {0xDB, "["}, {0xDC, "\\"}, {0xDD, "]"}, {0xDE, "'"}};

std::string trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

// Walks "name=value,name=value", handing each pair over.
void for_each_pair(std::string_view text, const std::function<void(std::string_view, std::string_view)>& body) {
    while (!text.empty()) {
        const auto comma = text.find(',');
        const auto entry = text.substr(0, comma);
        if (const auto equals = entry.find('='); equals != std::string_view::npos)
            body(entry.substr(0, equals), entry.substr(equals + 1));
        if (comma == std::string_view::npos) break;
        text = text.substr(comma + 1);
    }
}

}  // namespace

const char* input_action_name(InputAction action) {
    return size_t(action) < input_action_count ? action_names[size_t(action)] : "";
}

std::optional<InputAction> input_action_from_name(std::string_view name) {
    const std::string wanted = trimmed(name);
    for (size_t index = 0; index < input_action_count; ++index)
        if (wanted == action_names[index]) return InputAction(index);
    return std::nullopt;
}

std::string key_name(int key) {
    if (!key) return "none";
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return std::string(1, char(key));
    for (const NamedKey& named : named_keys)
        if (named.key == key) return named.name;
    char text[16];
    std::snprintf(text, sizeof text, "%d", key);
    return text;
}

int key_from_name(std::string_view name) {
    const std::string wanted = trimmed(name);
    if (wanted.empty() || wanted == "none") return 0;
    if (wanted.size() == 1) {
        const char c = wanted[0];
        if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    }
    for (const NamedKey& named : named_keys)
        if (wanted == named.name) return named.key;
    int value = 0;
    const auto [end, error] = std::from_chars(wanted.data(), wanted.data() + wanted.size(), value);
    if (error == std::errc() && end == wanted.data() + wanted.size() && value > 0 && value < 256) return value;
    return 0;
}

InputBindings default_bindings(uint32_t player) {
    InputBindings bindings;
    if (player == 0) {
        // Upstream 1P defaults; arrows serve both D-pad and left stick.
        bindings[InputAction::a] = 'Z';
        bindings[InputAction::b] = 'X';
        bindings[InputAction::x] = 'C';
        bindings[InputAction::y] = 'V';
        bindings[InputAction::left_shoulder] = 'Q';
        bindings[InputAction::right_shoulder] = 'E';
        bindings[InputAction::left_trigger] = 'R';
        bindings[InputAction::right_trigger] = 'F';
        bindings[InputAction::start] = 0x0D;  // Enter
        bindings[InputAction::back] = 0x09;   // Tab
        bindings[InputAction::dpad_up] = 0x26;
        bindings[InputAction::dpad_down] = 0x28;
        bindings[InputAction::dpad_left] = 0x25;
        bindings[InputAction::dpad_right] = 0x27;
        bindings[InputAction::left_stick_up] = 0x26;
        bindings[InputAction::left_stick_down] = 0x28;
        bindings[InputAction::left_stick_left] = 0x25;
        bindings[InputAction::left_stick_right] = 0x27;
        bindings[InputAction::right_stick_up] = 'I';
        bindings[InputAction::right_stick_down] = 'K';
        bindings[InputAction::right_stick_left] = 'J';
        bindings[InputAction::right_stick_right] = 'L';
        return bindings;
    }
    return bindings;
}

std::string format_keys(const InputBindings& bindings) {
    std::string out;
    for (size_t index = 0; index < input_action_count; ++index) {
        if (!out.empty()) out += ',';
        out += action_names[index];
        out += '=';
        // A comma is the entry separator. Small unnamed codes need a
        // leading zero to distinguish them from the digit keys.
        const int key = bindings.key[index];
        if (key == 0xBC) out += "188";
        else if (key > 0 && key < 8) out += "0" + std::to_string(key);
        else out += key_name(key);
    }
    return out;
}

void read_keys(std::string_view text, InputBindings& bindings) {
    for_each_pair(text, [&](std::string_view name, std::string_view value) {
        if (const auto action = input_action_from_name(name)) bindings[*action] = key_from_name(value);
    });
}

KeyboardBindings::KeyboardBindings(InputBindings value):bindings(value) {
    for(int key:bindings.key)if(key>0 && key<256)used[key]=true;
    auto polled=used;
    for(int key:std::array<int,7>{'W','A','S','D',0xA0,0xA2,0x12})polled[key]=true;
    for(unsigned key=1;key<256;++key)if(polled[key])poll_keys[poll_count++]=uint8_t(key);
}
const KeyboardBindings& player1_keys() {
    static const KeyboardBindings keys=[] {
        auto bindings=default_bindings(0);
        const auto text=setting("SFR_PLAYER1_KEYS","player1_keys","");
        // The launcher accepts at most 1024 bytes in settings.ini; environment overrides are not truncated.
        if(std::getenv("SFR_PLAYER1_KEYS") || text.size()<=1024)read_keys(text,bindings);
        return KeyboardBindings(bindings);
    }();
    return keys;
}
}


