#pragma once

// The row of extra keys under the terminal on a phone (docs/ANDROID_PLAN.md, phase 1): the keys a
// soft keyboard lacks, and ≡ for the app's side menu. Free of SDL so it can be unit-tested; the frontend draws it as a small
// terminal of its own (drawing()) and asks which key a column is (keyAt()).
//
// Ctrl and Alt latch: a tap holds them for the next key or text, a second tap lets go. They are
// shown in reverse video, which does not depend on telling colours apart.

#include "inputencoder.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace frontend {

class Keybar {
public:
    // Menu opens the app's side menu: press() sends nothing for it, the frontend acts.
    enum class Key { Menu, Escape, Ctrl, Alt, Tab, Left, Down, Up, Right, PageUp, PageDown };
    static constexpr int count = 11;
    static constexpr int rows = 3; // The labels in the middle: a bigger target for a finger.

    static std::string_view label(Key key) {
        static constexpr std::array<std::string_view, count> labels = {
            "≡", "Esc", "Ctrl", "Alt", "Tab", "←", "↓", "↑", "→", "PgUp", "PgDn"};
        return labels[std::size_t(key)];
    }

    // The first column of key `index` (0..count) when the bar is `columns` wide: the columns are
    // shared out evenly, the leftover ones going one each to the first keys.
    static int keyStart(int index, int columns) {
        const int each = columns / count, extra = columns % count;
        return index * each + (index < extra ? index : extra);
    }

    static std::optional<Key> keyAt(int column, int columns) {
        if (columns < count || column < 0 || column >= columns) {
            return std::nullopt;
        }
        for (int i = 0; i < count; ++i) {
            if (column < keyStart(i + 1, columns)) {
                return Key(i);
            }
        }
        return std::nullopt;
    }

    bool latched(Key key) const {
        return key == Key::Ctrl ? ctrl_ : key == Key::Alt ? alt_ : false;
    }

    // A tap on a key. What to send (empty for a modifier, which only latches).
    std::string press(Key key, const TerminalModes &modes) {
        if (key == Key::Menu) {
            return {};
        }
        if (key == Key::Ctrl) {
            ctrl_ = !ctrl_;
            return {};
        }
        if (key == Key::Alt) {
            alt_ = !alt_;
            return {};
        }
        static constexpr std::array<InputEncoder::Key, count> keys = {
            InputEncoder::Key::Escape, InputEncoder::Key::Escape, InputEncoder::Key::Escape, InputEncoder::Key::Escape,
            InputEncoder::Key::Tab,    InputEncoder::Key::Left,   InputEncoder::Key::Down,
            InputEncoder::Key::Up,     InputEncoder::Key::Right,  InputEncoder::Key::PageUp,
            InputEncoder::Key::PageDown};
        return InputEncoder::key(keys[std::size_t(key)], take({}), modes);
    }

    // Adds the latched modifiers to a key from the keyboard and lets them go.
    InputEncoder::Modifiers take(InputEncoder::Modifiers from) {
        from.control = from.control || ctrl_;
        from.alt = from.alt || alt_;
        ctrl_ = alt_ = false;
        return from;
    }

    // Text from the keyboard with the latched modifiers: Ctrl turns a letter into its control
    // code (Ctrl+C), Alt puts Escape before it. Lets them go.
    std::string text(std::string_view utf8) {
        const auto mod = take({});
        if (mod.control && utf8.size() == 1) {
            if (auto bytes = InputEncoder::control(utf8[0], mod.alt); !bytes.empty()) {
                return bytes;
            }
        }
        return InputEncoder::text(utf8, mod.alt);
    }

    // The bar as terminal output for a model `columns` wide and `rows` high: every key's cells,
    // the latched ones in reverse video, the labels centred in the middle row; no cursor.
    std::string drawing(int columns) const {
        std::string out = "\x1b[?25l\x1b[0m";
        for (int row = 0; row < rows; ++row) {
            out += "\x1b[" + std::to_string(row + 1) + ";1H";
            for (int i = 0; i < count && columns >= count; ++i) {
                const int width = keyStart(i + 1, columns) - keyStart(i, columns);
                const auto name = label(Key(i));
                const int length = int(utf8Length(name));
                std::string cell(std::size_t(width), ' ');
                out += latched(Key(i)) ? "\x1b[7m" : "\x1b[0m";
                if (row == rows / 2 && length <= width) {
                    const int left = (width - length) / 2;
                    out += std::string(std::size_t(left), ' ');
                    out += name;
                    out += std::string(std::size_t(width - left - length), ' ');
                }
                else {
                    out += cell;
                }
            }
        }
        return out + "\x1b[0m";
    }

private:
    static std::size_t utf8Length(std::string_view text) {
        std::size_t length = 0;
        for (const char c : text) {
            length += (static_cast<unsigned char>(c) & 0xc0) != 0x80;
        }
        return length;
    }

    bool ctrl_ = false, alt_ = false;
};

} // namespace frontend
