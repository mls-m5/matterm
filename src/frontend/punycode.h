#pragma once

// Host names with letters beyond ASCII (lasersköld.se) the way DNS and ssh take them: each such
// label in Punycode with "xn--" in front (RFC 3492, as IDNA writes them): xn--laserskld-67a.se.
// ssh does not do this itself. Labels are lowercased first (ASCII and Latin-1: Å becomes å);
// other normalization (NFC, the full IDNA mapping) is not done, which is enough for names typed
// as they are written. Pure, unit-tested.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace frontend {

namespace punycode {

// The code points of UTF-8 text; nothing for text that is not UTF-8.
inline std::optional<std::vector<char32_t>> decodeUtf8(std::string_view text) {
    std::vector<char32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        std::size_t length = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
        if (length == 0 || i + length > text.size()) {
            return std::nullopt;
        }
        char32_t cp = length == 1 ? c : length == 2 ? (c & 0x1f) : length == 3 ? (c & 0x0f) : (c & 0x07);
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xc0) != 0x80) {
                return std::nullopt;
            }
            cp = (cp << 6) | (next & 0x3f);
        }
        static constexpr char32_t smallest[] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < smallest[length] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
            return std::nullopt;
        }
        out.push_back(cp);
        i += length;
    }
    return out;
}

inline char32_t lower(char32_t c) {
    if ((c >= U'A' && c <= U'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7)) {
        return c + 0x20;
    }
    return c;
}

// RFC 3492's encoding of one label's code points (the part after "xn--").
inline std::string encode(const std::vector<char32_t> &input) {
    constexpr std::uint32_t base = 36, tmin = 1, tmax = 26, skew = 38, damp = 700;
    const auto digit = [](std::uint32_t d) { return char(d < 26 ? 'a' + d : '0' + (d - 26)); };
    const auto adapt = [&](std::uint32_t delta, std::uint32_t points, bool first) {
        delta = first ? delta / damp : delta / 2;
        delta += delta / points;
        std::uint32_t k = 0;
        while (delta > ((base - tmin) * tmax) / 2) {
            delta /= base - tmin;
            k += base;
        }
        return k + (base - tmin + 1) * delta / (delta + skew);
    };
    std::string out;
    for (const char32_t c : input) {
        if (c < 0x80) {
            out.push_back(char(c));
        }
    }
    const std::uint32_t basic = std::uint32_t(out.size());
    std::uint32_t handled = basic;
    if (basic > 0) {
        out.push_back('-');
    }
    std::uint32_t n = 0x80, delta = 0, bias = 72;
    while (handled < input.size()) {
        char32_t m = 0x10ffff;
        for (const char32_t c : input) {
            if (c >= n && c < m) {
                m = c;
            }
        }
        delta += (std::uint32_t(m) - n) * (handled + 1);
        n = std::uint32_t(m);
        for (const char32_t c : input) {
            if (c < n) {
                ++delta;
            }
            if (c == n) {
                std::uint32_t q = delta;
                for (std::uint32_t k = base;; k += base) {
                    const std::uint32_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;
                    if (q < t) {
                        break;
                    }
                    out.push_back(digit(t + (q - t) % (base - t)));
                    q = (q - t) / (base - t);
                }
                out.push_back(digit(q));
                bias = adapt(delta, handled + 1, handled == basic);
                delta = 0;
                ++handled;
            }
        }
        ++delta;
        ++n;
    }
    return out;
}

} // namespace punycode

// The host name as DNS takes it: labels with non-ASCII letters as "xn--" Punycode, the rest
// lowercased as typed. An address or an ASCII name comes back unchanged. Nothing when it is not
// UTF-8 or a label would be longer than 63.
inline std::optional<std::string> asciiHost(std::string_view host) {
    std::string out;
    std::size_t start = 0;
    while (true) {
        const auto dot = host.find('.', start);
        const auto label = host.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        bool ascii = true;
        for (const char c : label) {
            ascii = ascii && static_cast<unsigned char>(c) < 0x80;
        }
        if (ascii) {
            out += label;
        }
        else {
            auto points = punycode::decodeUtf8(label);
            if (!points) {
                return std::nullopt;
            }
            for (auto &c : *points) {
                c = punycode::lower(c);
            }
            const auto encoded = "xn--" + punycode::encode(*points);
            if (encoded.size() > 63) {
                return std::nullopt;
            }
            out += encoded;
        }
        if (dot == std::string_view::npos) {
            break;
        }
        out += '.';
        start = dot + 1;
    }
    return out;
}

// [user@]host[:port] with the host part as asciiHost() writes it.
inline std::optional<std::string> asciiDestination(std::string_view destination) {
    std::string_view user, host = destination, port;
    if (const auto at = host.rfind('@'); at != std::string_view::npos) {
        user = host.substr(0, at + 1);
        host = host.substr(at + 1);
    }
    if (const auto colon = host.rfind(':'); colon != std::string_view::npos && host.find(':') == colon) {
        port = host.substr(colon);
        host = host.substr(0, colon);
    }
    const auto converted = asciiHost(host);
    if (!converted) {
        return std::nullopt;
    }
    return std::string(user) + *converted + std::string(port);
}

} // namespace frontend
