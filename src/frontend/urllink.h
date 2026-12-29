#pragma once

#include "textselection.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace frontend {
namespace url_detail {
inline int hex(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}
inline bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}
inline bool ipv6(std::string_view host) {
    const auto groups = [](std::string_view part) -> std::optional<unsigned> {
        if (part.empty()) {
            return 0;
        }
        unsigned count = 0;
        while (true) {
            const auto colon = part.find(':');
            const auto group = part.substr(0, colon);
            if (group.empty() || group.size() > 4) {
                return std::nullopt;
            }
            for (const char c : group) {
                if (hex(c) < 0) {
                    return std::nullopt;
                }
            }
            ++count;
            if (colon == std::string_view::npos) {
                return count;
            }
            part.remove_prefix(colon + 1);
        }
    };
    const auto compression = host.find("::");
    if (compression == std::string_view::npos) {
        return groups(host) == std::optional<unsigned>(8);
    }
    if (host.find("::", compression + 2) != std::string_view::npos) {
        return false;
    }
    const auto left = groups(host.substr(0, compression));
    const auto right = groups(host.substr(compression + 2));
    return left && right && *left + *right < 8;
}
inline bool hostname(std::string_view host) {
    if (host.empty() || host.size() > 253) {
        return false;
    }
    bool numeric = true;
    bool numericLike = true;
    bool ipv4Labels = true;
    unsigned labels = 0;
    const bool dotted = host.find('.') != std::string_view::npos;
    while (true) {
        const auto dot = host.find('.');
        const auto label = host.substr(0, dot);
        if (label.empty() || label.size() > 63 || !alnum(label.front()) ||
            !alnum(label.back())) {
            return false;
        }
        bool digits = true;
        unsigned value = 0;
        for (const char c : label) {
            if (!alnum(c) && c != '-') {
                return false;
            }
            if (c < '0' || c > '9') {
                digits = false;
            }
            else {
                // Bound the value even for long numeric labels.
                value = std::min(256u, value * 10 + unsigned(c - '0'));
            }
        }
        if (digits &&
            (value > 255 || (label.size() > 1 && label.front() == '0'))) {
            ipv4Labels = false;
        }
        const bool hexNumber = label.size() > 2 && label[0] == '0' &&
                               (label[1] == 'x' || label[1] == 'X') &&
                               std::all_of(label.begin() + 2,
                                           label.end(),
                                           [](char c) { return hex(c) >= 0; });
        numericLike = numericLike && (digits || hexNumber);
        numeric = numeric && digits;
        ++labels;
        if (dot == std::string_view::npos) {
            break;
        }
        host.remove_prefix(dot + 1);
    }
    return numeric ? dotted && labels == 4 && ipv4Labels : !numericLike;
}
inline bool space(char32_t cp) {
    // Control characters are not delimiters: reject a token containing them.
    return cp == U' ' || cp == 0xa0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200a) || cp == 0x2028 || cp == 0x2029 ||
           cp == 0x202f || cp == 0x205f || cp == 0x3000;
}
inline std::optional<Selection::Cell> previous(const TerminalModel &model,
                                               Selection::Cell cell) {
    if (cell.column) {
        return Selection::Cell{cell.row, cell.column - 1};
    }
    if (cell.row > model.firstRetainedRow() &&
        model.textRowWrapped(cell.row - 1)) {
        return Selection::Cell{cell.row - 1, model.columns() - 1};
    }
    return std::nullopt;
}
inline std::optional<Selection::Cell> next(const TerminalModel &model,
                                           Selection::Cell cell) {
    if (++cell.column == model.columns()) {
        if (!model.textRowWrapped(cell.row)) {
            return std::nullopt;
        }
        ++cell.row;
        cell.column = 0;
    }
    return model.textCodePoint(cell) ? std::optional<Selection::Cell>(cell)
                                     : std::nullopt;
}
} // namespace url_detail

// Conservative ASCII URI policy. Use percent encoding for non-ASCII paths
// and punycode for international hostnames. Never hand arbitrary schemes or
// shell/JavaScript source to an opener. This is not a general-purpose URL
// parser.
inline bool validHttpUrl(std::string_view url) {
    if (url.size() > 2048) {
        return false;
    }
    std::string scheme;
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos || schemeEnd > 5) {
        return false;
    }
    for (char c : url.substr(0, schemeEnd)) {
        scheme += c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    }
    if (scheme != "http" && scheme != "https") {
        return false;
    }
    for (std::size_t i = 0; i < url.size(); ++i) {
        const unsigned char c = url[i];
        if (!url_detail::alnum(char(c)) &&
            std::string_view("-._~:/?#[]@!$&()*+,;=%").find(char(c)) ==
                std::string_view::npos) {
            return false;
        }
        if (c == '%') {
            if (i + 2 >= url.size()) {
                return false;
            }
            const int hi = url_detail::hex(url[i + 1]),
                      lo = url_detail::hex(url[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            const int decoded = hi * 16 + lo;
            if (decoded < 32 || decoded == 127 || decoded == '"' ||
                decoded == '\'' || decoded == '\\') {
                return false;
            }
            i += 2;
        }
    }
    auto authority = url.substr(schemeEnd + 3);
    authority = authority.substr(0, authority.find_first_of("/?#"));
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return false;
    }
    std::string_view port;
    if (authority.front() == '[') {
        const auto close = authority.find(']');
        if (close == std::string_view::npos ||
            !url_detail::ipv6(authority.substr(1, close - 1))) {
            return false;
        }
        const auto rest = authority.substr(close + 1);
        if (!rest.empty()) {
            if (rest.front() != ':') {
                return false;
            }
            port = rest.substr(1);
            if (port.empty()) {
                return false;
            }
        }
    }
    else {
        const auto colon = authority.find(':');
        if (!url_detail::hostname(authority.substr(0, colon))) {
            return false;
        }
        if (colon != std::string_view::npos) {
            port = authority.substr(colon + 1);
            if (port.empty()) {
                return false;
            }
        }
    }
    unsigned number = 0;
    if (port.size() > 5) {
        return false;
    }
    for (const char c : port) {
        if (c < '0' || c > '9') {
            return false;
        }
        number = number * 10 + unsigned(c - '0');
    }
    return port.empty() || (number > 0 && number <= 65535);
}

struct UrlMatch {
    std::string text;
    Selection cells;
    // A source location (sourceLocationAt), not a URL.
    bool location = false;

    void underline(const TerminalModel &model, RenderFrame &frame) const {
        auto overlay = frame;
        overlay.selectionBegin = overlay.selectionEnd = 0;
        cells.apply(model, overlay);
        frame.underlineBegin = overlay.selectionBegin;
        frame.underlineEnd = overlay.selectionEnd;
    }
};

inline bool localLinkGesture(bool control,
                             bool shift,
                             bool applicationMouse,
                             bool captured = false) {
    return control && !captured && (!applicationMouse || shift);
}

namespace url_detail {
// The whitespace-delimited ASCII token around `cell` (soft wraps crossed) and
// its first cell, or nothing (a space under the cell, non-ASCII text, more
// than 4096 cells: work stays bounded on megabyte-long soft-wrapped tokens).
struct Token {
    std::string text;
    Selection::Cell first;
};
inline std::optional<Token> tokenAround(const TerminalModel &model,
                                        Selection::Cell cell) {
    const auto cp = model.textCodePoint(cell);
    if (!cp || space(*cp)) {
        return std::nullopt;
    }
    constexpr std::size_t tokenLimit = 4096;
    auto first = cell;
    std::size_t count = 1;
    while (const auto prev = previous(model, first)) {
        if (space(*model.textCodePoint(*prev))) {
            break;
        }
        if (++count > tokenLimit) {
            return std::nullopt;
        }
        first = *prev;
    }
    std::string token;
    for (auto current = std::optional<Selection::Cell>(first); current;
         current = next(model, *current)) {
        const auto value = *model.textCodePoint(*current);
        if (space(value)) {
            break;
        }
        if (token.size() == tokenLimit || value > 127) {
            return std::nullopt;
        }
        token += char(value);
    }
    return Token{std::move(token), first};
}
// The match for token bytes [begin, end) if `cell` is inside them. ASCII
// tokens use one byte per cell; traversal crosses only soft wraps, so byte
// offsets map directly back to absolute cell IDs.
inline std::optional<UrlMatch> matchOf(const TerminalModel &model,
                                       Selection::Cell cell,
                                       const Token &token,
                                       std::size_t begin,
                                       std::size_t end) {
    const auto position = [&](std::size_t offset) {
        const auto column = token.first.column + offset;
        return Selection::Cell{token.first.row + column / model.columns(),
                               column % model.columns()};
    };
    const auto start = position(begin), last = position(end - 1);
    if (Selection::before(cell, start) || Selection::before(last, cell)) {
        return std::nullopt;
    }
    return UrlMatch{token.text.substr(begin, end - begin),
                    {start, last, model.selectionEpoch()}};
}
} // namespace url_detail

inline std::optional<UrlMatch> urlAt(const TerminalModel &model,
                                     Selection::Cell cell) {
    const auto found = url_detail::tokenAround(model, cell);
    if (!found) {
        return std::nullopt;
    }
    const auto &token = found->text;
    std::size_t begin = 0, end = token.size();
    while (begin < end && std::string_view("([{<\"'").find(token[begin]) !=
                              std::string_view::npos) {
        ++begin;
    }
    int balance[3]{};
    constexpr std::string_view open = "([{", close = ")]}";
    for (std::size_t i = begin; i < end; ++i) {
        for (std::size_t pair = 0; pair < 3; ++pair) {
            balance[pair] += token[i] == open[pair];
            balance[pair] -= token[i] == close[pair];
        }
    }
    while (end > begin) {
        const char tail = token[end - 1];
        if (std::string_view(".,;:!?>\"'").find(tail) !=
            std::string_view::npos) {
            --end;
        }
        else if (const auto pair = close.find(tail);
                 pair != std::string_view::npos && balance[pair] < 0) {
            ++balance[pair];
            --end;
        }
        else {
            break;
        }
    }
    const auto url = std::string_view(token).substr(begin, end - begin);
    if (begin == end || !validHttpUrl(url)) {
        return std::nullopt;
    }
    return url_detail::matchOf(model, cell, *found, begin, end);
}

// A source location: `path.ext:LINE` or `path.ext:LINE:COLUMN`, the way
// compilers and stack traces print them ("[src/main.msp:3:5]",
// "(demo.msp:12:9)"), for an embedding page that opens it in an editor (the
// browser build's window.mattermHost.openLocation). The path is letters,
// digits and `_ . / - +` with an extension of letters and digits; prose
// brackets and quotes around it and trailing punctuation are left out. The
// text is never run or opened as a URL: the host decides what it means.
inline std::optional<UrlMatch> sourceLocationAt(const TerminalModel &model,
                                                Selection::Cell cell) {
    const auto found = url_detail::tokenAround(model, cell);
    if (!found) {
        return std::nullopt;
    }
    const auto &token = found->text;
    std::size_t begin = 0, end = token.size();
    while (begin < end && std::string_view("([{<\"'").find(token[begin]) !=
                              std::string_view::npos) {
        ++begin;
    }
    while (end > begin && std::string_view(")]}>\"'.,;:!?").find(
                              token[end - 1]) != std::string_view::npos) {
        --end;
    }
    const auto text = std::string_view(token).substr(begin, end - begin);
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto pathChar = [&](char c) {
        return url_detail::alnum(c) || std::string_view("_./-+").find(c) !=
                                           std::string_view::npos;
    };
    // path ":" digits [":" digits]
    std::size_t at = 0;
    while (at < text.size() && pathChar(text[at])) {
        ++at;
    }
    const auto path = text.substr(0, at);
    const auto dot = path.find_last_of('.');
    if (path.empty() || dot == std::string_view::npos || dot == 0 ||
        dot + 1 == path.size() || path[dot - 1] == '/' ||
        path.find_first_of('/', dot) != std::string_view::npos) {
        return std::nullopt;
    }
    for (std::size_t i = dot + 1; i < path.size(); ++i) {
        if (!url_detail::alnum(path[i])) {
            return std::nullopt;
        }
    }
    for (int part = 0; part < 2; ++part) {
        if (at == text.size()) {
            break;
        }
        if (text[at] != ':' || at + 1 == text.size() || !digit(text[at + 1])) {
            return std::nullopt;
        }
        ++at;
        std::size_t digits = 0;
        while (at < text.size() && digit(text[at])) {
            ++at;
            if (++digits > 9) {
                return std::nullopt;
            }
        }
        if (part == 0 && at == text.size()) {
            break;
        }
    }
    if (at != text.size() || text.find(':') == std::string_view::npos) {
        return std::nullopt;
    }
    return url_detail::matchOf(model, cell, *found, begin, end);
}
} // namespace frontend
