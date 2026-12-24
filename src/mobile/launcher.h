#pragma once

// The phone app's first screen, as a program in the terminal (a ScriptedLink::Program): the saved
// computers to connect to, and forms to add, edit and delete them, typed on the keyboard like a
// shell. What the person chose comes out of takeRequest(); the app does the connecting. Pure,
// unit-tested (test/launcher_test.cpp).

#include "computers.h"
#include "scriptedlink.h"

#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mobile {

class Launcher final : public ScriptedLink::Program {
public:
    struct Request {
        // CopyKey: this phone's public key to the clipboard. ImportKey: `text` is a private key
        // pasted in (the app checks it and keeps it instead of its own).
        // LocalShell: a shell on this phone itself.
        enum class Kind { Connect, Demo, Save, CopyKey, ImportKey, LocalShell };
        Kind kind = Kind::Connect;
        std::size_t index = 0; // Connect: which computer.
        std::string text;
    };

    // `publicKey`: this phone's key, shown by `k` to put into authorized_keys by hand.
    // `localShell`: offer `p`, a shell on this phone.
    Launcher(std::vector<Computer> computers, std::string publicKey, std::string notice = {},
             bool localShell = false)
        : computers_(std::move(computers)), publicKey_(std::move(publicKey)), notice_(std::move(notice)),
          localShell_(localShell) {}

    const std::vector<Computer> &computers() const {
        return computers_;
    }
    std::optional<Request> takeRequest() {
        return std::exchange(request_, std::nullopt);
    }
    // A line above the prompt (why the last connection ended, say); redraws the menu.
    std::string show(std::string notice) {
        notice_ = std::move(notice);
        state_ = State::Menu;
        return menu();
    }

    ScriptedLink::Reaction start() override {
        return {menu(), std::nullopt};
    }
    void resize(int, int) override {}
    ScriptedLink::Reaction input(std::string_view bytes) override {
        std::string out;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            const char c = bytes[i];
            if (c == '\x1b') {
                // A key's escape sequence (arrows: ESC [ A) is skipped; Escape alone cancels.
                if (i + 1 < bytes.size() && (bytes[i + 1] == '[' || bytes[i + 1] == 'O')) {
                    i += 2;
                    while (i < bytes.size() && !(bytes[i] >= 0x40 && bytes[i] <= 0x7e)) {
                        ++i;
                    }
                }
                else if (i + 1 < bytes.size()) {
                    ++i; // Alt and a key.
                }
                else {
                    out += cancel();
                }
            }
            else if (c == '\x03') {
                out += cancel();
            }
            else if (c == '\r' || c == '\n') {
                if (c == '\n' && i > 0 && bytes[i - 1] == '\r') {
                    continue;
                }
                out += enter();
            }
            else if (state_ == State::ImportKey) {
                if (static_cast<unsigned char>(c) >= 0x20 && c != '\x7f' && line_.size() < 4096) {
                    line_ += c; // A private key is not shown.
                }
            }
            else if (c == '\x7f' || c == '\b') {
                if (!line_.empty()) {
                    // Back over one character, however many bytes it is.
                    do {
                        line_.pop_back();
                    } while (!line_.empty() && (static_cast<unsigned char>(line_.back()) & 0xc0) == 0x80);
                    out += "\b \b";
                }
            }
            else if (static_cast<unsigned char>(c) >= 0x20 && line_.size() < 200) {
                line_ += c;
                out += c;
            }
        }
        return {out, std::nullopt};
    }

private:
    enum class State { Menu, Which, ConfirmDelete, Field, Key, ImportKey };
    enum Field { Host, User, Port, Jump, Mode, Forwards, Name, FieldCount };
    enum class Pick { Edit, Delete };

    std::string menu() const {
        std::string out = "\x1b[0m\x1b[H\x1b[2J\x1b[?25h\x1b[1mmatterm\x1b[0m\r\n\r\n";
        if (computers_.empty()) {
            out += "  No computers yet: n adds one.\r\n";
        }
        for (std::size_t i = 0; i < computers_.size(); ++i) {
            const auto &c = computers_[i];
            std::string number = std::to_string(i + 1);
            out += "  \x1b[1m" + number + "\x1b[0m" + std::string(4 - std::min<std::size_t>(3, number.size()), ' ') +
                   c.name + "  \x1b[2m" + c.destination() + (c.jump.empty() ? "" : " via " + c.jump) +
                   (c.mode == Computer::Mode::Shell    ? ", shell"
                : c.mode == Computer::Mode::Matmux ? ", matmux"
                                                   : "") +
                   (c.forwards.empty() ? "" : ", " + formatForwards(c.forwards)) + "\x1b[0m\r\n";
        }
        out += "\r\n  \x1b[1mn\x1b[0m new computer   \x1b[1me\x1b[0m edit   \x1b[1mx\x1b[0m delete\r\n"
               "  \x1b[1mk\x1b[0m this phone's key   \x1b[1mi\x1b[0m import a key   \x1b[1md\x1b[0m demo\r\n" +
               std::string(localShell_ ? "  \x1b[1mp\x1b[0m a shell on this phone\r\n" : "") + "\r\n";
        if (!notice_.empty()) {
            out += notice_ + "\r\n\r\n";
        }
        return out + prompt();
    }
    std::string prompt() const {
        return computers_.empty() ? "> " : "Number, or a letter: ";
    }
    std::string fieldPrompt() const {
        const auto &c = draft_;
        switch (field_) {
        case Host:
            return "Host (a name or an address)" + current(c.host) + ": ";
        case User:
            return "User" + current(c.user) + ": ";
        case Port:
            return "Port" + current(std::to_string(c.port)) + ": ";
        case Jump:
            return "Jump host, [user@]host[:port], - for none" + current(c.jump) + ": ";
        case Mode:
            return "Run t = the computer's terminals, in tabs; m = matmux; s = a plain shell" +
                   current(c.mode == Computer::Mode::Shell ? "s" : c.mode == Computer::Mode::Matmux ? "m" : "t") + ": ";
        case Forwards:
            return "Forward ports, like L8080:localhost:80 R9000:localhost:8000, - for none" +
                   current(formatForwards(c.forwards)) + ": ";
        case Name:
            return "Name in the list" + current(c.name.empty() ? c.host : c.name) + ": ";
        default:
            return {};
        }
    }
    static std::string current(const std::string &value) {
        return value.empty() ? "" : " [" + value + "]";
    }

    std::string cancel() {
        line_.clear();
        importText_.clear();
        if (state_ == State::Menu) {
            return "\r\n" + prompt();
        }
        notice_.clear();
        state_ = State::Menu;
        return menu();
    }

    std::string enter() {
        const std::string text = std::exchange(line_, {});
        switch (state_) {
        case State::Menu:
            return menuCommand(text);
        case State::Which: {
            std::size_t index = 0;
            if (!number(text, index)) {
                return "\r\nNo computer " + text + ".\r\nWhich number? ";
            }
            if (pick_ == Pick::Edit) {
                return startForm(index);
            }
            editing_ = index;
            state_ = State::ConfirmDelete;
            return "\r\nDelete " + computers_[index].name + "? y/n: ";
        }
        case State::ConfirmDelete:
            if (text == "y" || text == "Y") {
                notice_ = "Deleted " + computers_[*editing_].name + ".";
                computers_.erase(computers_.begin() + std::ptrdiff_t(*editing_));
                request_ = Request{Request::Kind::Save};
            }
            else {
                notice_.clear();
            }
            state_ = State::Menu;
            return menu();
        case State::Key:
            state_ = State::Menu;
            return menu();
        case State::ImportKey:
            importText_ += text + "\n";
            if (text.rfind("-----END", 0) == 0) {
                request_ = Request{Request::Kind::ImportKey, 0, std::exchange(importText_, {})};
                state_ = State::Menu;
                return "\r\n";
            }
            if (importText_.size() > 16384) {
                importText_.clear();
                notice_ = "That was not a private key.";
                state_ = State::Menu;
                return menu();
            }
            return {};
        case State::Field:
            return fieldEntered(text);
        }
        return {};
    }

    std::string menuCommand(const std::string &text) {
        std::size_t index = 0;
        if (number(text, index)) {
            request_ = Request{Request::Kind::Connect, index};
            return "\r\n";
        }
        if (text == "n") {
            return startForm(std::nullopt);
        }
        if (text == "d") {
            request_ = Request{Request::Kind::Demo};
            return "\r\n";
        }
        if (text == "p" && localShell_) {
            request_ = Request{Request::Kind::LocalShell};
            return "\r\n";
        }
        if (text == "k") {
            state_ = State::Key;
            request_ = Request{Request::Kind::CopyKey};
            return "\r\n\r\nThis phone's key, now also copied. Put this line into ~/.ssh/authorized_keys on\r\n"
                   "a computer to log in without a password (the app offers it after a password login):\r\n\r\n" +
                   publicKey_ + "\r\n\r\nEnter: back ";
        }
        if (text == "i") {
            state_ = State::ImportKey;
            importText_.clear();
            return "\r\n\r\nPaste a private key (OpenSSH format, without a passphrase; from the side menu or\r\n"
                   "the keyboard). It replaces this phone's own key. It is not shown. Escape: cancel.\r\n";
        }
        if (text == "e" || text == "x") {
            if (computers_.empty()) {
                return "\r\nNo computers yet.\r\n" + prompt();
            }
            pick_ = text == "e" ? Pick::Edit : Pick::Delete;
            if (computers_.size() == 1) {
                if (pick_ == Pick::Edit) {
                    return startForm(0);
                }
                editing_ = 0;
                state_ = State::ConfirmDelete;
                return "\r\nDelete " + computers_[0].name + "? y/n: ";
            }
            state_ = State::Which;
            return "\r\nWhich number? ";
        }
        if (text.empty()) {
            return "\r\n" + prompt();
        }
        return "\r\nNo such choice: " + text + "\r\n" + prompt();
    }

    // "2" -> index 1, when there is such a computer.
    bool number(const std::string &text, std::size_t &index) const {
        std::size_t value = 0;
        const auto end = text.data() + text.size();
        if (text.empty() || std::from_chars(text.data(), end, value).ptr != end || value < 1 ||
            value > computers_.size()) {
            return false;
        }
        index = value - 1;
        return true;
    }

    std::string startForm(std::optional<std::size_t> index) {
        editing_ = index;
        draft_ = index ? computers_[*index] : Computer{};
        field_ = Host;
        state_ = State::Field;
        return std::string("\r\n\r\n") + (index ? "Editing " + draft_.name : "A new computer") +
               " (Escape: cancel). Enter keeps [what is there].\r\n" + fieldPrompt();
    }

    std::string fieldEntered(const std::string &text) {
        auto &c = draft_;
        std::string problem;
        switch (field_) {
        case Host:
            if (!text.empty()) {
                c.host = text;
            }
            if (c.host.empty()) {
                problem = "A host is needed.";
            }
            break;
        case User:
            if (!text.empty()) {
                c.user = text;
            }
            if (!validUser(c.user)) {
                problem = "A user name has letters, digits, '.', '_' and '-'.";
            }
            break;
        case Port:
            if (!text.empty()) {
                int port = 0;
                const auto end = text.data() + text.size();
                if (std::from_chars(text.data(), end, port).ptr != end || port < 1 || port > 65535) {
                    problem = "A port is 1 to 65535.";
                }
                else {
                    c.port = port;
                }
            }
            break;
        case Jump:
            if (text == "-") {
                c.jump.clear();
            }
            else if (!text.empty()) {
                c.jump = text;
            }
            break;
        case Mode:
            if (text == "s") {
                c.mode = Computer::Mode::Shell;
            }
            else if (text == "m") {
                c.mode = Computer::Mode::Matmux;
            }
            else if (text == "t") {
                c.mode = Computer::Mode::Tabs;
            }
            else if (!text.empty()) {
                problem = "t, m or s.";
            }
            break;
        case Forwards:
            if (text == "-") {
                c.forwards.clear();
            }
            else if (!text.empty()) {
                if (const auto forwards = parseForwards(text)) {
                    c.forwards = *forwards;
                }
                else {
                    problem = "Each is L or R, a port, a host and a port: L8080:localhost:80.";
                }
            }
            break;
        case Name:
            if (!text.empty()) {
                c.name = text;
            }
            else if (c.name.empty()) {
                c.name = c.host;
            }
            break;
        default:
            break;
        }
        if (!problem.empty()) {
            return "\r\n" + problem + "\r\n" + fieldPrompt();
        }
        if (field_ + 1 < FieldCount) {
            field_ = Field(field_ + 1);
            return "\r\n" + fieldPrompt();
        }
        if (const auto why = computerProblem(c); !why.empty()) {
            field_ = Host;
            return "\r\nNot saved: " + why + ".\r\n" + fieldPrompt();
        }
        if (editing_) {
            computers_[*editing_] = c;
        }
        else {
            computers_.push_back(c);
        }
        notice_ = "Saved " + c.name + ".";
        request_ = Request{Request::Kind::Save};
        state_ = State::Menu;
        return menu();
    }

    std::vector<Computer> computers_;
    std::string publicKey_;
    std::string notice_;
    State state_ = State::Menu;
    std::string line_;
    std::optional<Request> request_;
    Pick pick_ = Pick::Edit;
    std::optional<std::size_t> editing_;
    Computer draft_;
    Field field_ = Host;
    std::string importText_;
    bool localShell_ = false;
};

} // namespace mobile
