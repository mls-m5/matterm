#pragma once

// The phone app's palette (Cmd in the row of extra keys, Ctrl+Shift+P): what the side menu offers
// and more, found by typing. A line to type into at the top, the matching commands below (the
// highlighted one in reverse video, the typed letters bold and underlined), Enter or a tap to
// choose. A command that needs words (a new
// name, "yes" before ending a terminal) asks for them on the same line. Pure, unit-tested.

#include "fuzzymatch.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mobile {

class Palette {
public:
    struct Item {
        std::string label; // What the list shows and the filter searches.
        std::string id;    // What choosing it returns.
        // Not empty: choosing it asks for words first ("Name:"), starting with `initial`; the
        // choice is then id + ":" + the words.
        std::string ask;
        std::string initial;
        // Shown dim after the label (a file's size), not searched.
        std::string detail = {};
    };

    // Opened afresh with these commands: nothing typed, the first one highlighted. `title` is
    // shown before what is typed ("Fetch from ~/src").
    void open(std::vector<Item> items, std::string title = {}) {
        items_ = std::move(items);
        title_ = std::move(title);
        filter_.clear();
        asking_.reset();
        askOnly_ = false;
        highlight_ = 0;
    }
    // Opened as just the question of `item` (Escape closes it): "File to send:".
    void ask(Item item) {
        open({});
        askOnly_ = true;
        answer_ = item.initial;
        asking_ = std::move(item);
    }
    // The commands changed (the terminals were listed again); what is typed stays.
    void update(std::vector<Item> items) {
        items_ = std::move(items);
        highlight_ = std::min(highlight_, std::max(0, int(matches().size()) - 1));
    }

    // "close" for Escape, else the chosen id (with ":" and the words for one that asks).
    std::optional<std::string> key(std::string_view bytes) {
        if (bytes == "\x1b" || bytes == "\x03") {
            if (asking_ && !askOnly_) {
                asking_.reset();
                return std::nullopt;
            }
            return std::string("close");
        }
        if (!asking_ && (bytes == "\x1b[A" || bytes == "\x1bOA")) {
            highlight_ = std::max(0, highlight_ - 1);
            return std::nullopt;
        }
        if (!asking_ && (bytes == "\x1b[B" || bytes == "\x1bOB")) {
            highlight_ = std::min(int(matches().size()) - 1, highlight_ + 1);
            highlight_ = std::max(highlight_, 0);
            return std::nullopt;
        }
        if (!bytes.empty() && bytes[0] == '\x1b') {
            return std::nullopt; // Another key's sequence.
        }
        std::string &line = asking_ ? answer_ : filter_;
        for (const char c : bytes) {
            if (c == '\r' || c == '\n') {
                return enter();
            }
            if (c == '\x7f' || c == '\b') {
                while (!line.empty()) {
                    const bool continuation = (static_cast<unsigned char>(line.back()) & 0xc0) == 0x80;
                    line.pop_back();
                    if (!continuation) {
                        break;
                    }
                }
                if (!asking_) {
                    highlight_ = 0;
                }
            }
            else if (static_cast<unsigned char>(c) >= 0x20 && line.size() < (asking_ ? 2000u : 100u)) {
                line += c;
                if (!asking_) {
                    highlight_ = 0;
                }
            }
        }
        return std::nullopt;
    }

    // A tap on row `row` of the drawing (-1: beside it, which closes it).
    std::optional<std::string> tap(int row) {
        if (row < 0) {
            return std::string("close");
        }
        if (asking_) {
            return std::nullopt;
        }
        const auto found = matches();
        const int index = row - 1 + first_;
        if (index < 0 || index >= int(found.size())) {
            return std::nullopt;
        }
        highlight_ = index;
        return choose(*found[std::size_t(index)]);
    }

    // The palette as terminal output for a model `columns` wide and `rows` high.
    std::string drawing(int columns, int rows) const {
        std::string out = "\x1b[0m\x1b[H\x1b[2J\x1b[?25l";
        const auto line = [&](int row, const std::string &text, const char *style) {
            if (row < rows) {
                out += "\x1b[" + std::to_string(row + 1) + ";1H" + style + fit(text, columns) + "\x1b[0m";
            }
        };
        if (asking_) {
            line(0, " " + asking_->ask + " " + answer_ + "_", "\x1b[1m");
            line(1, "   Enter: " + asking_->label + (askOnly_ ? "   Escape: stop" : "   Escape: back"), "\x1b[2m");
            return out;
        }
        line(0, (title_.empty() ? std::string() : " " + title_) + " > " + filter_ + "_", "\x1b[1m");
        const auto all = ranked();
        // The highlighted one stays in sight (arrows down a long list of files).
        first_ = std::max(0, std::min(highlight_ - (rows - 2), int(all.size()) - (rows - 1)));
        const auto found = std::vector<Ranked>(all.begin() + std::min<std::ptrdiff_t>(first_, std::ptrdiff_t(all.size())), all.end());
        for (std::size_t i = 0; i < found.size() && int(i) + 1 < rows; ++i) {
            const char *style = int(i) + first_ == highlight_ ? "\x1b[7m" : "";
            if (int(i) + 1 < rows) {
                const auto &item = *found[i].item;
                const int room = columns - 3 - (item.detail.empty() ? 0 : int(cellsOf(item.detail)) + 2);
                out += "\x1b[" + std::to_string(i + 2) + ";1H" + style + "   ";
                if (room >= 8 || item.detail.empty()) {
                    out += marked(item.label, found[i].match.offsets, std::max(room, 1), style);
                    if (!item.detail.empty()) {
                        out += "  \x1b[2m" + item.detail + "\x1b[0m" + style;
                    }
                }
                else {
                    out += marked(item.label, found[i].match.offsets, columns - 3, style);
                }
                out += "\x1b[0m";
            }
        }
        if (found.empty()) {
            line(1, "   Nothing matches.", "\x1b[2m");
        }
        return out;
    }

    // The commands that match what is typed, best first: the desktop palette's forgiving search
    // (src/frontend/fuzzymatch.h: the letters in order, any case; else every word on its own).
    std::vector<const Item *> matches() const {
        std::vector<const Item *> out;
        for (const auto &r : ranked()) {
            out.push_back(r.item);
        }
        return out;
    }

private:
    struct Ranked {
        const Item *item;
        frontend::FuzzyMatch match;
    };
    std::vector<Ranked> ranked() const {
        std::vector<Ranked> out;
        for (const auto &item : items_) {
            auto match = frontend::fuzzyMatch(filter_, item.label);
            if (match.matched) {
                out.push_back({&item, std::move(match)});
            }
        }
        std::stable_sort(out.begin(), out.end(),
                         [](const Ranked &a, const Ranked &b) { return a.match.score > b.match.score; });
        return out;
    }

    // A label with the typed letters in bold and underlined (seen without colour), the rest in
    // `style`, fitted to `columns` cells.
    static std::string marked(const std::string &text, const std::vector<std::size_t> &hits, int columns,
                              const char *style) {
        std::string out;
        int cells = 0;
        std::size_t hit = 0;
        for (std::size_t i = 0; i < text.size() && cells < columns;) {
            const auto c = static_cast<unsigned char>(text[i]);
            const std::size_t length = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            bool on = false;
            while (hit < hits.size() && hits[hit] < i + length) {
                on = on || hits[hit] >= i;
                ++hit;
            }
            out += on ? std::string("\x1b[1;4m") + text.substr(i, length) + "\x1b[0m" + style
                      : text.substr(i, length);
            i += length;
            ++cells;
        }
        return out + std::string(std::size_t(std::max(0, columns - cells)), ' ');
    }


    static std::string fit(const std::string &text, int columns) {
        std::string out;
        int cells = 0;
        for (std::size_t i = 0; i < text.size() && cells < columns;) {
            const auto c = static_cast<unsigned char>(text[i]);
            const std::size_t length = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            out += text.substr(i, length);
            i += length;
            ++cells;
        }
        return out + std::string(std::size_t(std::max(0, columns - cells)), ' ');
    }

    std::optional<std::string> enter() {
        if (asking_) {
            const std::string chosen = asking_->id + ":" + answer_;
            asking_.reset();
            return chosen;
        }
        const auto found = matches();
        if (highlight_ < 0 || highlight_ >= int(found.size())) {
            return std::nullopt;
        }
        return choose(*found[std::size_t(highlight_)]);
    }

    std::optional<std::string> choose(const Item &item) {
        if (!item.ask.empty()) {
            asking_ = item;
            answer_ = item.initial;
            return std::nullopt;
        }
        return item.id;
    }

    static std::size_t cellsOf(const std::string &text) {
        std::size_t cells = 0;
        for (const char c : text) {
            cells += (static_cast<unsigned char>(c) & 0xc0) != 0x80;
        }
        return cells;
    }

    std::vector<Item> items_;
    std::string title_;
    bool askOnly_ = false;
    mutable int first_ = 0; // The first one drawn.
    std::string filter_;
    int highlight_ = 0;
    std::optional<Item> asking_;
    std::string answer_;
};

} // namespace mobile
