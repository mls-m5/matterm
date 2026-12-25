#pragma once

// A record of scrolling by touch, for finding out why a scroll jumps (the phone app's palette:
// "Record scrolling", then "Copy the scroll record"). What the fingers did, what was scrolled by
// them and by a throw, and what each frame showed, as JSON to paste into a bug report. Only the
// newest kMaxRows rows are kept. Pure, unit-tested.
//
// Rows (arrays, the first item says which):
//   ["F", t, kind, y, device, finger, raw, h]  a finger event: its own time (s), d/m/u, y (window
//                                           units), SDL's touch device and finger ids, SDL's y
//                                           (0..1) and the window height it was multiplied by
//   ["W", t, w, h]                          the window's size changed
//   ["A", t, action, pointers, id, y, rawY, viewHeight, viewTop, history, tool, source]
//                                           Android's own MotionEvent, before SDL (getY, getRawY,
//                                           the view's height and place on the screen)
//   ["P", t, action, id, y, height]         what the app handed SDL for it: y (0..1) and the
//                                           height it divided by (MattermSurface)
//   ["S", t, source, rows]                  scrolled: "drag" or "fling", by rows (+: towards older)
//   ["V", t, target, shown, px, first]      a frame: the viewport's target and shown offsets (rows
//                                           from the bottom), the pixel offset drawn, the first row
// t of S and V rows is when it was handled (s, the same clock as the fingers').

#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace frontend {

class ScrollRecord {
public:
    static constexpr std::size_t kMaxRows = 6000;

    void start(int cellHeight, double scale, std::string build = {}) {
        build_ = std::move(build);
        rows_.clear();
        on_ = true;
        cellHeight_ = cellHeight;
        scale_ = scale;
        last_.clear();
    }
    void stop() {
        on_ = false;
    }
    bool on() const {
        return on_;
    }
    std::size_t size() const {
        return rows_.size();
    }

    void finger(double t, char kind, double y, long long device = 0, long long finger = 0, double raw = 0,
                int height = 0) {
        if (on_) {
            char text[400];
            std::snprintf(text, sizeof text, "%.6f", raw);
            add("[\"F\"," + number(t) + ",\"" + std::string(1, kind) + "\"," + number(y) + "," +
                std::to_string(device) + "," + std::to_string(finger) + "," + text + "," + std::to_string(height) +
                "]");
        }
    }
    void window(double t, int w, int h) {
        if (on_) {
            add("[\"W\"," + number(t) + "," + std::to_string(w) + "," + std::to_string(h) + "]");
        }
    }
    void scrolled(double t, const char *source, double rows) {
        if (on_) {
            add("[\"S\"," + number(t) + ",\"" + source + "\"," + number(rows) + "]");
        }
    }
    // A row from another thread (Android's UI thread: the "A" rows), taken in at the next frame.
    static void fromElsewhere(std::string row) {
        auto &q = elsewhere();
        std::lock_guard lock(q.mutex);
        if (q.rows.size() < kMaxRows) {
            q.rows.push_back(std::move(row));
        }
    }

    // Only frames that differ from the one before are kept.
    void frame(double t, double target, double shown, double px, std::size_t first) {
        {
            auto &q = elsewhere();
            std::lock_guard lock(q.mutex);
            for (auto &row : q.rows) {
                if (on_) {
                    add(std::move(row));
                }
            }
            q.rows.clear();
        }
        if (!on_) {
            return;
        }
        const std::string values =
            number(target) + "," + number(shown) + "," + number(px) + "," + std::to_string(first);
        if (values == last_) {
            return;
        }
        last_ = values;
        add("[\"V\"," + number(t) + "," + values + "]");
    }

    std::string json() const {
        std::string out = "{\"format\":\"matterm-scroll-record-1\",\"build\":\"" + build_ + "\",\"cellHeight\":" +
                          std::to_string(cellHeight_) +
                          ",\"pixelsPerWindowUnit\":" + number(scale_) + ",\"rows\":[\n";
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            out += rows_[i];
            out += i + 1 < rows_.size() ? ",\n" : "\n";
        }
        return out + "]}\n";
    }

private:
    static std::string number(double v) {
        if (!std::isfinite(v)) {
            return "null";
        }
        char text[400];
        std::snprintf(text, sizeof text, "%.4f", v);
        std::string s = text;
        while (s.size() > 1 && s.back() == '0') {
            s.pop_back();
        }
        if (s.back() == '.') {
            s.pop_back();
        }
        return s == "-0" ? "0" : s;
    }
    void add(std::string row) {
        rows_.push_back(std::move(row));
        if (rows_.size() > kMaxRows) {
            rows_.pop_front();
        }
    }

    struct Elsewhere {
        std::mutex mutex;
        std::vector<std::string> rows;
    };
    static Elsewhere &elsewhere() {
        static Elsewhere e;
        return e;
    }

    std::string build_; // The commit the app was built from.
    bool on_ = false;
    int cellHeight_ = 0;
    double scale_ = 1;
    std::deque<std::string> rows_;
    std::string last_;
};

} // namespace frontend
