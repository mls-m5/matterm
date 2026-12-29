// The `host` program: a command whose work the host does (HostCommandLink in
// world.h). It draws inline, on the normal screen, so the output stays in the
// terminal's scrollback like any command's.

#include "programs.h"

#include <cstdlib>
#include <string>
#include <utility>

namespace fakeos {
namespace {

class HostCommandProgram final : public Program {
public:
    explicit HostCommandProgram(std::vector<std::string> args)
        : args_(std::move(args)) {}

    bool inlineMode() const override {
        return true;
    }
    Time interval() const override {
        return Time(250); // Output arrives through external(), not frames.
    }
    void frame(World &, Time, AsciiCanvas &) override {}
    void resize(World &world, int columns, int rows) override {
        if (!done_ && world.host.resize) {
            world.host.resize(columns, rows);
        }
    }

    void begin(World &world, Time) override {
        if (args_.empty() || !world.host.available() ||
            !world.host.find(args_[0])) {
            print(
                "matterm: " + (args_.empty() ? std::string("host") : args_[0]) +
                ": not available here\n");
            status_ = 127;
            done_ = true;
            return;
        }
        world.host.start(args_, world.cwd, world.columns, world.rows);
    }

    void external(World &,
                  const std::string &kind,
                  std::string_view data,
                  Time) override {
        if (done_) {
            return;
        }
        if (kind == "output") {
            print(data);
        }
        else if (kind == "exit") {
            status_ = std::atoi(std::string(data).c_str());
            done_ = true;
        }
        else if (kind == "input") {
            input_ = data == "1" && !ended_;
        }
    }

    void key(World &world, const Key &key) override {
        if (done_) {
            return;
        }
        if (key.is(Key::Type::Ctrl) && key.text == "c") {
            if (!interrupted_) {
                interrupted_ = true;
                input_ = false;
                print("^C\n");
                if (world.host.interrupt) {
                    world.host.interrupt();
                }
            }
            return;
        }
        if (!input_ || interrupted_) {
            return; // No input unless the host asked for it.
        }
        // A terminal's line discipline: echo, Backspace on the line, Enter
        // sends it, Ctrl-D sends what is there or, on an empty line, the end.
        if (key.is(Key::Type::Text) || key.is(Key::Type::Tab)) {
            const std::string text = key.is(Key::Type::Tab) ? "\t" : key.text;
            line_ += text;
            print(text);
        }
        else if (key.is(Key::Type::Backspace)) {
            if (!line_.empty()) {
                std::size_t at = line_.size() - 1;
                while (at > 0 && (static_cast<unsigned char>(line_[at]) &
                                  0xc0) == 0x80) {
                    --at;
                }
                line_.erase(at);
                print("\b \b");
            }
        }
        else if (key.is(Key::Type::Enter)) {
            print("\n");
            send(world, std::exchange(line_, {}) + "\n", false);
        }
        else if (key.is(Key::Type::Ctrl) && key.text == "d") {
            const bool eof = line_.empty();
            send(world, std::exchange(line_, {}), eof);
            if (eof) {
                ended_ = true;
                input_ = false;
            }
        }
    }

    std::string rawFrame(World &, Time) override {
        return std::exchange(pending_, {});
    }
    // The prompt starts on a line of its own.
    std::string leave(World &) override {
        return std::exchange(pending_, {}) + (atLineStart_ ? "" : "\r\n");
    }
    bool finished() const override {
        return done_;
    }
    void end(World &world) override {
        world.lastStatus = status_;
    }

private:
    static void send(World &world, const std::string &text, bool eof) {
        if (world.host.input) {
            world.host.input(text, eof);
        }
    }
    void print(std::string_view text) {
        for (const char c : text) {
            if (c == '\n') {
                pending_ += '\r';
            }
            pending_ += c;
            atLineStart_ = c == '\n';
        }
    }

    std::vector<std::string> args_;
    std::string pending_;
    bool atLineStart_ = true;
    bool done_ = false;
    bool interrupted_ = false;
    bool input_ = false; // the host takes input (System::hostInput)
    bool ended_ = false; // Ctrl-D on an empty line: no more input
    std::string line_;   // typed, not sent yet
    int status_ = 0;
};

} // namespace

std::unique_ptr<Program> makeHostCommand(const std::vector<std::string> &args) {
    return std::make_unique<HostCommandProgram>(args);
}

} // namespace fakeos
