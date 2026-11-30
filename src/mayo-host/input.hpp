// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <mayonnaise/events.hpp>

#include <cstring>

namespace mayo_host {

// The reef ABI numbers buttons like AppKit's -[NSEvent buttonNumber]:
// left 0, right 1, middle 2. Mayonnaise uses None, Left, Middle, Right.
inline int reefButton(mayo::MouseButton button) {
    switch (button) {
    case mayo::MouseButton::Left: return 0;
    case mayo::MouseButton::Middle: return 2;
    case mayo::MouseButton::Right: return 1;
    case mayo::MouseButton::None: return 0;
    }
    return 0;
}

struct KeyInfo {
    uint32_t keysym = 0;
    uint32_t keycode = 0;
    char text[8] = {};
};

inline KeyInfo keyInfo(mayo::Key key, mayo::Modifiers modifiers) {
    const bool shift = mayo::hasModifier(modifiers, mayo::Modifiers::Shift);
    KeyInfo info;
    if (key >= mayo::Key::A && key <= mayo::Key::Z) {
        const unsigned index = static_cast<unsigned>(key) - static_cast<unsigned>(mayo::Key::A);
        static constexpr uint8_t evdev[26] = {30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
                                                49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44};
        info.keysym = shift ? 'A' + index : 'a' + index;
        info.keycode = evdev[index];
        info.text[0] = static_cast<char>(info.keysym);
        return info;
    }
    if (key >= mayo::Key::Num0 && key <= mayo::Key::Num9) {
        const unsigned digit = static_cast<unsigned>(key) - static_cast<unsigned>(mayo::Key::Num0);
        info.keysym = '0' + digit;
        info.keycode = digit == 0 ? 11 : 2 + digit;
        info.text[0] = static_cast<char>(info.keysym);
        return info;
    }
    struct Special {
        mayo::Key key;
        uint32_t keysym;
        uint32_t keycode;
        const char* text;
    };
    static constexpr Special specials[] = {
        {mayo::Key::Enter, 0xff0d, 28, ""}, {mayo::Key::Escape, 0xff1b, 1, ""},
        {mayo::Key::Backspace, 0xff08, 14, ""}, {mayo::Key::Tab, 0xff09, 15, ""},
        {mayo::Key::Space, 0x0020, 57, " "}, {mayo::Key::Delete, 0xffff, 111, ""},
        {mayo::Key::Insert, 0xff63, 110, ""}, {mayo::Key::Left, 0xff51, 105, ""},
        {mayo::Key::Up, 0xff52, 103, ""}, {mayo::Key::Right, 0xff53, 106, ""},
        {mayo::Key::Down, 0xff54, 108, ""}, {mayo::Key::Home, 0xff50, 102, ""},
        {mayo::Key::End, 0xff57, 107, ""}, {mayo::Key::PageUp, 0xff55, 104, ""},
        {mayo::Key::PageDown, 0xff56, 109, ""}, {mayo::Key::Comma, 0x002c, 51, ","},
        {mayo::Key::Period, 0x002e, 52, "."}, {mayo::Key::Minus, 0x002d, 12, "-"},
        {mayo::Key::Equals, 0x003d, 13, "="}, {mayo::Key::Slash, 0x002f, 53, "/"},
    };
    for (const auto& special : specials) {
        if (key == special.key) {
            info.keysym = special.keysym;
            info.keycode = special.keycode;
            std::strncpy(info.text, special.text, sizeof info.text - 1);
            if (shift && info.keysym >= 'a' && info.keysym <= 'z')
                info.keysym -= 32;
            return info;
        }
    }
    if (key >= mayo::Key::F1 && key <= mayo::Key::F12) {
        const unsigned function = static_cast<unsigned>(key) - static_cast<unsigned>(mayo::Key::F1);
        static constexpr uint32_t evdev[12] = {59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 87, 88};
        info.keysym = 0xffbe + function;
        info.keycode = evdev[function];
    }
    return info;
}

}  // namespace mayo_host
