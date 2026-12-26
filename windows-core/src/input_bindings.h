// SPDX-License-Identifier: GPL-3.0-only
// Ported from YuutaTsubasa/Free-Riders-Recompiled 62275815f8 (GPL-3.0), src/input_bindings.h.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core {
enum class InputAction:uint8_t {
    a,b,x,y,left_shoulder,right_shoulder,left_trigger,right_trigger,
    start,back,left_thumb,right_thumb,dpad_up,dpad_down,dpad_left,dpad_right,
    left_stick_up,left_stick_down,left_stick_left,left_stick_right,
    right_stick_up,right_stick_down,right_stick_left,right_stick_right,count
};
constexpr size_t input_action_count=size_t(InputAction::count);
const char* input_action_name(InputAction);
std::optional<InputAction> input_action_from_name(std::string_view);
std::string key_name(int);
int key_from_name(std::string_view);
struct InputBindings {
    std::array<int,input_action_count> key{};
    int& operator[](InputAction action) {return key[size_t(action)];}
    int operator[](InputAction action) const {return key[size_t(action)];}
};
InputBindings default_bindings(uint32_t player);
std::string format_keys(const InputBindings&);
void read_keys(std::string_view,InputBindings&);
// Resolved once: the poll loop visits only this fixed list, with no names, allocation or settings reads.
struct KeyboardBindings {
    InputBindings bindings;
    std::array<bool,256> used{};
    std::array<uint8_t,256> poll_keys{};
    unsigned poll_count=0;
    explicit KeyboardBindings(InputBindings value);
};
const KeyboardBindings& player1_keys();
}
