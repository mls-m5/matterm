#pragma once

// UTF-8 text in the phone app's own drawings (palette, side menu, list) and lines typed there.
// One cell per character, as the terminal model these are drawn into lays them out.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mobile::text {

// The bytes of the character that starts with `lead`.
inline std::size_t charLength(unsigned char lead) {
    return lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
}

inline std::size_t cells(std::string_view text) {
    std::size_t n = 0;
    for (const char c : text) {
        n += (static_cast<unsigned char>(c) & 0xc0) != 0x80;
    }
    return n;
}

// `text` cut or padded to `columns` cells. The characters whose bytes `hits` (byte offsets,
// ascending) point into are bold and underlined (seen without colour), followed by `style` again.
inline std::string fit(std::string_view text, int columns, const std::vector<std::size_t> &hits = {},
                       std::string_view style = {}) {
    std::string out;
    int used = 0;
    std::size_t hit = 0;
    for (std::size_t i = 0; i < text.size() && used < columns; ++used) {
        const std::size_t length = std::min(charLength(static_cast<unsigned char>(text[i])), text.size() - i);
        bool on = false;
        while (hit < hits.size() && hits[hit] < i + length) {
            on = on || hits[hit] >= i;
            ++hit;
        }
        if (on) {
            out += "\x1b[1;4m";
            out += text.substr(i, length);
            out += "\x1b[0m";
            out += style;
        }
        else {
            out += text.substr(i, length);
        }
        i += length;
    }
    return out + std::string(std::size_t(std::max(0, columns - used)), ' ');
}

// Backspace: the last character off, however many bytes it is.
inline void eraseLast(std::string &line) {
    while (!line.empty()) {
        const bool continuation = (static_cast<unsigned char>(line.back()) & 0xc0) == 0x80;
        line.pop_back();
        if (!continuation) {
            return;
        }
    }
}

} // namespace mobile::text
