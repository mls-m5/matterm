// matterm-demo: the pretend system (src/fakeos, docs/FAKEOS.md) in a matterm
// window, or with --tty in the terminal it was started from. Both run the same
// core; the window uses the terminal model and the SDL renderer like the other
// frontends.
#include "beeper.h"
#include "fontpath.h"
#include "scriptedlink.h"
#include "scriptedprogram.h"
#include "terminalmodel.h"
#include "terminalwindow.h"
#ifdef MATTERM_DEMO_TTY
#include "ttyhost.h"
#endif

#include <SDL.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace {
void usage(std::ostream &out, const char *program) {
    out << "Usage: " << program << " [font.ttf] [OPTIONS]\n\n"
        << "A small simulated Unix with an intro, a shell and programs to "
           "find.\n"
           "Nothing in it touches your real computer.\n\n"
           "  --help, -h           Show this help.\n"
           "  --font-size PIXELS   Font size, 1..128 renderer pixels (default: "
           "18).\n"
           "  --no-intro           Skip the intro animation (and the neofetch "
           "after "
           "it).\n"
           "  --cmd TEXT           Type and run TEXT at the first prompt "
           "instead of "
           "neofetch.\n"
           "  --seed N             Seed for the animations (default: from the "
           "clock).\n"
           "  --no-reveal          Print program output at once, not at a "
           "pace.\n"
           "  --no-smooth-cursor   Jump the cursor between cells (default: it "
           "glides).\n"
           "  --sound              Film-terminal pips for revealed and typed "
           "text.\n"
           "  --touch              The phone's way: a row of extra keys, finger "
           "scroll,\n"
           "                       long press to select and copy, pinch to zoom "
           "(always\n"
           "                       on in the Android app).\n"
#ifdef MATTERM_DEMO_TTY
           "  --tty                Run in this terminal instead of a window.\n"
#endif
           "  --smoke-test         Hidden-window self-test, then exit.\n\n"
           "Window: wheel and Shift+PageUp/PageDown scroll, Ctrl+Shift+C/V "
           "copy and\n"
           "paste, Ctrl+Shift+Q quits. `exit` closes the demo.\n";
}


// The pretend system in the window (app/support/terminalwindow.h).
class DemoHost final : public TerminalWindowHost {
public:
    DemoHost(fakeos::Config pretend, bool sound)
        : pretend_(std::move(pretend)), sound_(sound) {}

    void start(TerminalScreen &screen) override {
        pretend_.columns = screen.columns();
        pretend_.rows = screen.rows();
        // The pips of revealed and typed text, through SDL audio when asked
        // for. Always ready to play (the device opens paused and stays quiet):
        // `sound on` can then turn the pips on; --sound starts with them on.
        beeper_ = std::make_unique<Beeper>();
        if (beeper_->ok()) {
            pretend_.sound = sound_;
            pretend_.onBeep = [this](const fakeos::Beep &beep) {
                ++pips_;
                beeper_->play(beep);
            };
        }
        else if (sound_) {
            std::cerr << "No audio device: continuing silently\n";
        }
        const auto begin = std::chrono::steady_clock::now();
        ScriptedLink::Config config;
        config.clock = [begin] {
            return protocol::Time(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - begin));
        };
        config.columns = pretend_.columns;
        config.rows = pretend_.rows;
        link_ = std::make_unique<ScriptedLink>(
            config,
            Script(),
            std::make_unique<fakeos::ScriptedProgram>(pretend_));
    }
    TerminalLink *link() override {
        return link_.get();
    }
    void tick() override {
        link_->tick();
    }
    bool animating() const override {
        return link_->nextDeadline().has_value();
    }
    bool running() const override {
        return running_;
    }
    int exitCode() const override {
        return exitCode_;
    }
    void exited(int code) override {
        exitCode_ = code;
        running_ = false;
    }
    void closed(std::string_view) override {
        running_ = false;
    }

    // Intro first frames, a skipped intro (it fades out, about a second), a
    // command, and a drawn frame.
    std::optional<int> smoke(TerminalScreen &screen) override {
        const auto &model = screen.model();
        for (int i = 0; i < 4; ++i) {
            link_->tick();
            SDL_Delay(20);
        }
        link_->sendInput("x");
        const auto shown = [&](std::string_view start) {
            for (std::size_t y = 0; y < model.rows(); ++y) {
                std::string row;
                for (std::size_t x = 0; x < model.columns(); ++x) {
                    row.push_back(char(model.cell(x, y).codePoint));
                }
                if (row.rfind(start, 0) == 0) {
                    return true;
                }
            }
            return false;
        };
        const auto deadline = SDL_GetTicks64() + 4000;
        while (!shown("guest@matterm") && SDL_GetTicks64() < deadline) {
            link_->tick();
            SDL_Delay(10);
        }
        link_->sendInput("echo smoke\r");
        // The output is revealed at a pace: wait for it.
        const auto outputDeadline = SDL_GetTicks64() + 4000;
        while (!shown("smoke") && SDL_GetTicks64() < outputDeadline) {
            link_->tick();
            SDL_Delay(10);
        }
        const bool found = shown("smoke");
        screen.draw();
        if (!found) {
            throw std::runtime_error(
                "demo smoke: the command output is missing");
        }
        if (sound_ && beeper_->ok() && pips_ == 0) {
            throw std::runtime_error(
                "demo smoke: sound is on but no pips were played");
        }
        std::cout << "matterm-demo smoke test passed"
                  << (sound_ && beeper_->ok()
                          ? " (" + std::to_string(pips_) + " pips)"
                          : "")
                  << "\n";
        return 0;
    }

private:
    fakeos::Config pretend_;
    bool sound_;
    std::unique_ptr<Beeper> beeper_;
    int pips_ = 0;
    std::unique_ptr<ScriptedLink> link_;
    bool running_ = true;
    int exitCode_ = 0;
};
} // namespace

int main(int argc, char **argv) {
    const char *fontOverride = nullptr;
    int fontSize = 18;
    bool smokeTest = false, tty = false, smoothCursor = true, sound = false;
#ifdef __ANDROID__
    bool touchUi = true;
    fontSize = 12; // Density-independent pixels on a phone.
#else
    bool touchUi = false;
#endif
    fakeos::Config pretend;
    pretend.seed =
        std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count());
    pretend.unixTime =
        std::int64_t(std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count());
    pretend.revealCharsPerSecond = 1250; // About 13 lines a second.
    int firstOption = 1;
    if (argc > 1 && std::string_view(argv[1]) != "-h" &&
        std::string_view(argv[1]).substr(0, 2) != "--") {
        fontOverride = argv[1];
        firstOption = 2;
    }
    for (int i = firstOption; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage(std::cout, argv[0]);
            return 0;
        }
        else if (arg == "--font-size" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, fontSize);
            if (parsed.ec != std::errc{} || parsed.ptr != end || fontSize < 1 ||
                fontSize > 128) {
                std::cerr
                    << "--font-size requires an integer from 1 to 128 pixels\n";
                return 1;
            }
        }
        else if (arg == "--no-intro") {
            pretend.intro = false;
        }
        else if (arg == "--cmd" && i + 1 < argc) {
            pretend.startCommand = argv[++i];
        }
        else if (arg == "--no-reveal") {
            pretend.revealCharsPerSecond = 0;
        }
        else if (arg == "--no-smooth-cursor") {
            smoothCursor = false;
        }
        else if (arg == "--sound") {
            sound = true;
        }
        else if (arg == "--mute") {
            sound = false;
        }
        else if (arg == "--seed" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            std::uint64_t seed = 0;
            const auto parsed = std::from_chars(
                value.data(), value.data() + value.size(), seed);
            if (parsed.ec != std::errc{}) {
                std::cerr << "--seed requires a number\n";
                return 1;
            }
            pretend.seed = seed;
        }
        else if (arg == "--smoke-test") {
            smokeTest = true;
        }
        else if (arg == "--touch") {
            touchUi = true;
        }
#ifdef MATTERM_DEMO_TTY
        else if (arg == "--tty") {
            tty = true;
        }
#endif
        else {
            usage(std::cerr, argv[0]);
            return 1;
        }
    }
    if (tty && smokeTest) {
        usage(std::cerr, argv[0]);
        return 1;
    }
#ifdef MATTERM_DEMO_TTY
    if (tty) {
        return runTtyHost(pretend);
    }
#endif
    try {
        const auto font = applicationFontPath(fontOverride);
        TerminalWindowConfig config;
        config.title = "matterm demo";
        config.font = font;
        config.fontSize = fontSize;
        config.touchUi = touchUi;
        config.smoothCursor = smoothCursor;
        config.hidden = smokeTest;
        DemoHost host(pretend, sound);
        return runTerminalWindow(config, host);
    }
    catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
#ifdef __ANDROID__
        // No terminal to print to on a phone.
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_ERROR, "matterm", error.what(), nullptr);
#endif
        return 1;
    }
}
