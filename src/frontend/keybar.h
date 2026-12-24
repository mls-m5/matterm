#pragma once

// The rows of extra keys under the terminal on a phone (docs/ANDROID_PLAN.md, phase 1): the keys a
// soft keyboard lacks or hides. The first row: ≡ (the app's side menu), Esc, Ctrl, Alt, Tab, the
// arrows, PgUp, PgDn. The second: Cmd (the app's palette), the characters that are awkward on a
// phone's keyboard (| ~ / - _ $ `), Home, End. Free of SDL so it can be unit-tested; the frontend
// draws each row as a one-line terminal of its own (drawing()) and asks which key a column is
// (keyAt()).
//
// Ctrl and Alt latch: a tap holds them for the next key or text, a second tap lets go. They are
// shown in reverse video, which does not depend on telling colours apart.

#include "inputencoder.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace frontend {

class Keybar {
public:
    // Menu and Palette open the app's side menu and palette: press() sends nothing for them, the
    // frontend acts.
    enum class Key {
        Menu, Escape, Ctrl, Alt, Tab, Left, Down, Up, Right, PageUp, PageDown,
        Palette, Pipe, Tilde, Slash, Minus, Underscore, Dollar, Backtick, Home, End
    };
    static constexpr int keyRows = 2;
    // Text rows each row of keys takes on the screen (its label in the middle): a finger's size.
    static constexpr int rowHeight = 2;

    static const std::vector<Key> &row(int index) {
        static const std::vector<Key> first = {Key::Menu, Key::Escape, Key::Ctrl,  Key::Alt,
                                               Key::Tab,  Key::Left,   Key::Down,  Key::Up,
                                               Key::Right, Key::PageUp, Key::PageDown};
        static const std::vector<Key> second = {Key::Palette, Key::Pipe,   Key::Tilde,    Key::Slash,
                                                Key::Minus,   Key::Underscore, Key::Dollar, Key::Backtick,
                                                Key::Home,    Key::End};
        return index == 0 ? first : second;
    }

    static std::string_view label(Key key) {
        static constexpr std::array<std::string_view, 21> labels = {
            "≡", "Esc", "Ctrl", "Alt", "Tab", "←", "↓", "↑", "→", "PgUp", "PgDn",
            "Cmd", "|", "~", "/", "-", "_", "$", "`", "Home", "End"};
        return labels[std::size_t(key)];
    }

    // The first column of key `index` (0..count) of a row of `count` keys `columns` wide: the
    // columns are shared out evenly, the leftover ones going one each to the first keys.
    static int keyStart(int index, int columns, int count) {
        const int each = columns / count, extra = columns % count;
        return index * each + (index < extra ? index : extra);
    }

    static std::optional<Key> keyAt(int rowIndex, int column, int columns) {
        if (rowIndex < 0 || rowIndex >= keyRows) {
            return std::nullopt;
        }
        const auto &keys = row(rowIndex);
        const int count = int(keys.size());
        if (columns < count || column < 0 || column >= columns) {
            return std::nullopt;
        }
        for (int i = 0; i < count; ++i) {
            if (column < keyStart(i + 1, columns, count)) {
                return keys[std::size_t(i)];
            }
        }
        return std::nullopt;
    }

    bool latched(Key key) const {
        return key == Key::Ctrl ? ctrl_ : key == Key::Alt ? alt_ : false;
    }

    // A tap on a key. What to send (empty for a modifier, which only latches, and for Menu and
    // Palette).
    std::string press(Key key, const TerminalModes &modes) {
        switch (key) {
        case Key::Menu:
        case Key::Palette:
            return {};
        case Key::Ctrl:
            ctrl_ = !ctrl_;
            return {};
        case Key::Alt:
            alt_ = !alt_;
            return {};
        case Key::Escape:
            return InputEncoder::key(InputEncoder::Key::Escape, take({}), modes);
        case Key::Tab:
            return InputEncoder::key(InputEncoder::Key::Tab, take({}), modes);
        case Key::Left:
            return InputEncoder::key(InputEncoder::Key::Left, take({}), modes);
        case Key::Down:
            return InputEncoder::key(InputEncoder::Key::Down, take({}), modes);
        case Key::Up:
            return InputEncoder::key(InputEncoder::Key::Up, take({}), modes);
        case Key::Right:
            return InputEncoder::key(InputEncoder::Key::Right, take({}), modes);
        case Key::PageUp:
            return InputEncoder::key(InputEncoder::Key::PageUp, take({}), modes);
        case Key::PageDown:
            return InputEncoder::key(InputEncoder::Key::PageDown, take({}), modes);
        case Key::Home:
            return InputEncoder::key(InputEncoder::Key::Home, take({}), modes);
        case Key::End:
            return InputEncoder::key(InputEncoder::Key::End, take({}), modes);
        default:
            // A character, with the latched modifiers (Ctrl+_ and the like).
            return text(label(key));
        }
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

    // Row `rowIndex` as terminal output for a model `columns` wide and one row high: every key's
    // cells with its label in the middle, the latched ones in reverse video; no cursor.
    std::string drawing(int rowIndex, int columns) const {
        std::string out = "\x1b[?25l\x1b[0m\x1b[1;1H";
        const auto &keys = row(rowIndex);
        const int count = int(keys.size());
        for (int i = 0; i < count && columns >= count; ++i) {
            const int width = keyStart(i + 1, columns, count) - keyStart(i, columns, count);
            const auto name = label(keys[std::size_t(i)]);
            const int length = int(utf8Length(name));
            out += latched(keys[std::size_t(i)]) ? "\x1b[7m" : "\x1b[0m";
            if (length <= width) {
                const int left = (width - length) / 2;
                out += std::string(std::size_t(left), ' ');
                out += name;
                out += std::string(std::size_t(width - left - length), ' ');
            }
            else {
                out += std::string(std::size_t(width), ' ');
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
