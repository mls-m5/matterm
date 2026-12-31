#pragma once

// matterm's own messages about a terminal ("disconnected", "reconnecting", "the
// terminals are not kept here"): shown over the terminal for a while, never
// written into it, so a program's screen and cursor stay where the program put
// them (a stalled Claude Code session must not find its cursor moved after a
// reconnect). Notices keeps them and a log; NoticeOverlay draws the shown one
// over a frame, in reverse video (contrast, not colour).

#include "fchar.h"
#include "fstring.h"
#include "fstringview.h"
#include "cellgridview.h"
#include "renderframe.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace frontend {

class Notices {
public:
    // A passing note is shown this long; a lasting one (a lost connection, a
    // terminal taken over) until clearLasting().
    static constexpr double kShowSeconds = 6.0;
    static constexpr std::size_t kLogSize = 100;

    static double nowSeconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void post(std::string text, double now = nowSeconds(), bool lasting = false) {
        log_.push_back(text);
        if (log_.size() > kLogSize) {
            log_.pop_front();
        }
        shown_ = std::move(text);
        shownAt_ = now;
        lasting_ = lasting;
    }
    // The terminal is live again: a lasting note no longer holds.
    void clearLasting() {
        if (lasting_) {
            shown_.reset();
            lasting_ = false;
        }
    }
    void clear() {
        shown_.reset();
        lasting_ = false;
    }
    std::optional<std::string> visible(double now = nowSeconds()) const {
        if (!shown_ || (!lasting_ && now - shownAt_ > kShowSeconds)) {
            return std::nullopt;
        }
        return shown_;
    }
    // Whether the shown note is passing and still up (the window keeps drawing
    // until it goes).
    bool passing(double now = nowSeconds()) const {
        return shown_ && !lasting_ && now - shownAt_ <= kShowSeconds;
    }
    const std::deque<std::string> &log() const {
        return log_;
    }

private:
    std::optional<std::string> shown_;
    double shownAt_ = 0;
    bool lasting_ = false;
    std::deque<std::string> log_;
};

// Draws a note over a frame's top right, one row or a few (at most three),
// without touching the model: the frame's rows are replaced by copies here.
// The overlay owns those copies; keep it alive while the frame is drawn.
class NoticeOverlay {
public:
    static constexpr std::size_t kMaxRows = 3;

    void apply(RenderFrame &frame, std::string_view text) {
        const auto columns = frame.cells.columns();
        const auto rows = frame.cells.rows();
        if (columns < 4 || rows == 0 || text.empty()) {
            return;
        }
        const auto points = decode(text);
        // " text " in rows of at most columns - 2 characters (a margin).
        const std::size_t width = std::min(points.size(), columns - 4);
        std::vector<std::u32string> lines;
        for (std::size_t at = 0; at < points.size() && lines.size() < kMaxRows; at += width) {
            lines.push_back(points.substr(at, width));
        }
        views_.clear();
        owned_.assign(std::min(lines.size(), rows), FString{});
        for (std::size_t y = 0; y < rows; ++y) {
            views_.push_back(frame.cells.row(y));
        }
        for (std::size_t y = 0; y < owned_.size(); ++y) {
            const auto source = frame.cells.row(y);
            owned_[y].assign(source.data(), source.data() + source.size());
            const std::u32string line = U" " + lines[y] + U" ";
            const std::size_t start = columns - 1 - (width + 2);
            for (std::size_t x = 0; x < width + 2 && start + x < columns; ++x) {
                FChar cell;
                cell.codePoint = x < line.size() ? line[x] : U' ';
                cell.setForeground({{}, ColorReference::Kind::Default});
                cell.setBackground({{}, ColorReference::Kind::Default});
                cell.setStyle(CellAttribute::Inverse | CellAttribute::Bold);
                owned_[y][start + x] = cell;
            }
            views_[y] = FStringView(owned_[y].data(), columns);
        }
        frame.cells = CellGridView(views_.data(), columns, rows);
    }

private:
    static std::u32string decode(std::string_view text) {
        std::u32string out;
        for (std::size_t i = 0; i < text.size();) {
            const auto c = static_cast<unsigned char>(text[i]);
            const std::size_t size = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            char32_t point = size == 1 ? c : size == 2 ? c & 0x1f : size == 3 ? c & 0x0f : c & 0x07;
            for (std::size_t k = 1; k < size && i + k < text.size(); ++k) {
                point = (point << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3f);
            }
            out.push_back(point < 0x20 || point == 0x7f ? U' ' : point);
            i += size;
        }
        return out;
    }

    std::vector<FStringView> views_;
    std::vector<FString> owned_;
};

} // namespace frontend
