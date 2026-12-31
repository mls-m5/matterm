#pragma once

// The phone app's side menu (≡, or a swipe from the left edge): the computer's terminals to switch
// between, a new one, and what a phone has no keys for (paste, rename, end, disconnect). Drawn as a
// small terminal of its own over the left of the screen (drawing()); a tap is a row (tap()), the
// keyboard moves a highlight (key()). Pure, unit-tested.

#include "textcells.h"

#include <algorithm>
#include <optional>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mobile {

// The mark of a terminal that wrote something just now (the palette's list).
inline std::string activityMark(bool active) {
    return active ? "● " : "";
}
// How recent output must be to count as activity.
inline constexpr std::uint64_t kActiveOutputMs = 5000;

class SideMenu {
public:
    // CopyMessages: a tap on the messages (they go to the clipboard, the menu shows again).
    enum class Action { Switch, New, Paste, Rename, End, Messages, CopyMessages, Disconnect, Close };
    struct Choice {
        Action action = Action::Close;
        std::string id;   // Switch: the terminal.
        std::string text; // Rename: the new name (empty removes it).
    };
    struct Terminal {
        std::string id, label, detail;
        bool active = false; // It wrote something just now (another terminal than the shown one).
    };
    // What the menu offers: terminals (tabs) or not, and whether there is a connection.
    struct Content {
        std::string title;
        bool tabs = false;
        bool connected = false; // The terminals can be had.
        bool active = false;    // A connection is being made or used (it can be stopped).
        // What the connection said (status lines), oldest first; Messages shows them.
        std::vector<std::string> messages;
        std::vector<Terminal> terminals;
        std::string current; // The terminal shown.
        std::string currentName;
    };

    void set(Content content) {
        content_ = std::move(content);
        rows_ = layout();
        highlight_ = std::min(highlight_, rows_.empty() ? 0 : int(rows_.size()) - 1);
    }
    const Content &content() const {
        return content_;
    }
    // Opened afresh: no rename half typed, no end half confirmed, the highlight on the shown
    // terminal.
    void opened() {
        renaming_.reset();
        reading_ = false;
        confirmEnd_ = false;
        highlight_ = 0;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].action == Action::Switch && rows_[i].id == content_.current) {
                highlight_ = int(i);
            }
        }
    }

    // A tap on a row of the drawing (-1: beside the menu, which closes it).
    std::optional<Choice> tap(int row) {
        if (reading_) {
            reading_ = false; // Any tap: copied, back to the menu.
            return Choice{Action::CopyMessages};
        }
        if (row < 0) {
            return Choice{Action::Close};
        }
        const int index = row - top;
        if (index < 0 || index >= int(rows_.size()) || rows_[std::size_t(index)].action == Action::Close) {
            return std::nullopt;
        }
        highlight_ = index;
        return choose(rows_[std::size_t(index)]);
    }

    // Keys while the menu is open: arrows move, Enter chooses, Escape closes; while renaming,
    // text, Backspace and Enter edit the name.
    std::optional<Choice> key(std::string_view bytes) {
        if (reading_) {
            reading_ = false;
            return std::nullopt;
        }
        if (renaming_) {
            if (bytes == "\x1b" || bytes == "\x03") {
                renaming_.reset();
                return std::nullopt;
            }
            for (const char c : bytes) {
                if (c == '\r' || c == '\n') {
                    Choice choice{Action::Rename, content_.current, *renaming_};
                    renaming_.reset();
                    return choice;
                }
                if (c == '\x7f' || c == '\b') {
                    mobile::text::eraseLast(*renaming_);
                }
                else if (static_cast<unsigned char>(c) >= 0x20 && renaming_->size() < 64) {
                    *renaming_ += c;
                }
            }
            return std::nullopt;
        }
        if (bytes == "\x1b" || bytes == "\x03") {
            return Choice{Action::Close};
        }
        if (bytes == "\x1b[A" || bytes == "\x1bOA") {
            move(-1);
        }
        else if (bytes == "\x1b[B" || bytes == "\x1bOB") {
            move(1);
        }
        else if ((bytes == "\r" || bytes == "\n") && highlight_ < int(rows_.size())) {
            return choose(rows_[std::size_t(highlight_)]);
        }
        return std::nullopt;
    }

    // Shows the messages (the palette's Messages).
    void showMessages() {
        reading_ = !content_.messages.empty();
    }

    bool renaming() const {
        return renaming_.has_value();
    }

    // The menu as terminal output for a model `columns` wide and `rows` high.
    std::string drawing(int columns, int rows) const {
        std::string out = "\x1b[0m\x1b[H\x1b[2J\x1b[?25l";
        if (reading_) {
            // The newest messages that fit, each cut into rows of `columns`; a tap goes back.
            std::vector<std::string> lines;
            for (const auto &m : content_.messages) {
                for (std::size_t at = 0; at < m.size() || at == 0; at += std::size_t(std::max(1, columns))) {
                    lines.push_back(m.substr(at, std::size_t(std::max(1, columns))));
                    if (m.empty()) {
                        break;
                    }
                }
            }
            const int room = std::max(1, rows - 2);
            const std::size_t first = lines.size() > std::size_t(room) ? lines.size() - std::size_t(room) : 0;
            out += "\x1b[1;1H\x1b[1m" + mobile::text::fit(" Messages (tap: copy them, back)", columns) + "\x1b[0m";
            int row = 3;
            for (std::size_t i = first; i < lines.size(); ++i, ++row) {
                out += "\x1b[" + std::to_string(row) + ";1H" + mobile::text::fit(lines[i], columns);
            }
            return out;
        }
        const auto line = [&](int row, const std::string &text, const char *style) {
            if (row >= rows) {
                return;
            }
            out += "\x1b[" + std::to_string(row + 1) + ";1H" + style + mobile::text::fit(text, columns) + "\x1b[0m";
        };
        line(0, " " + content_.title, "\x1b[1m");
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto &r = rows_[i];
            std::string text = r.text;
            if (r.action == Action::Rename && renaming_) {
                text = " Name: " + *renaming_ + "_";
            }
            if (r.action == Action::End && confirmEnd_) {
                text = " Tap again to end it";
            }
            const bool current = r.action == Action::Switch && r.id == content_.current;
            std::string style = r.action == Action::Close ? "\x1b[2m" : "";
            if (int(i) == highlight_) {
                style += "\x1b[7m"; // Reverse: seen without telling colours apart.
            }
            if (current) {
                style += "\x1b[1m";
            }
            line(top + int(i), text, style.c_str());
        }
        return out;
    }

    static constexpr int top = 2; // The title and a blank row first.

private:
    struct Row {
        Action action;
        std::string id;
        std::string text;
    };


    std::vector<Row> layout() const {
        std::vector<Row> rows;
        const auto add = [&](Action action, std::string text, std::string id = {}) {
            rows.push_back({action, std::move(id), std::move(text)});
        };
        if (content_.tabs && content_.connected) {
            for (const auto &t : content_.terminals) {
                const bool current = t.id == content_.current;
                // A symbol for activity, as the desktop's tab icon: not only a colour.
                add(Action::Switch,
                    std::string(current ? " ▶ " : t.active ? " ● " : "   ") + t.label +
                        (t.detail.empty() ? "" : "  " + t.detail),
                    t.id);
            }
            add(Action::New, " + New terminal");
            add(Action::Close, "");
        }
        add(Action::Paste, " Paste");
        if (content_.tabs && content_.connected && !content_.current.empty()) {
            add(Action::Rename, " Rename this terminal");
            add(Action::End, " End this terminal");
        }
        if (!content_.messages.empty()) {
            add(Action::Messages, " Messages");
        }
        if (content_.active) {
            add(Action::Disconnect, content_.connected ? " Disconnect" : " Stop connecting");
        }
        return rows;
    }

    std::optional<Choice> choose(const Row &row) {
        if (row.action == Action::Rename) {
            renaming_ = content_.currentName;
            return std::nullopt;
        }
        if (row.action == Action::Messages) {
            reading_ = true;
            return std::nullopt;
        }
        if (row.action == Action::End && !confirmEnd_) {
            confirmEnd_ = true;
            return std::nullopt;
        }
        confirmEnd_ = false;
        return Choice{row.action, row.id};
    }

    void move(int step) {
        const int count = int(rows_.size());
        for (int i = 0; i < count; ++i) {
            highlight_ = (highlight_ + step + count) % count;
            if (rows_[std::size_t(highlight_)].action != Action::Close) {
                break;
            }
        }
        confirmEnd_ = false;
    }

    Content content_;
    std::vector<Row> rows_;
    int highlight_ = 0;
    std::optional<std::string> renaming_;
    bool reading_ = false;
    bool confirmEnd_ = false;
};

} // namespace mobile
