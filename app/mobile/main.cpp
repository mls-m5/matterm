// matterm-mobile: the Android app (android/README.md), also built for the desktop to try it there.
// A list of computers (src/mobile/launcher.h); choosing one logs in over ssh inside the app and
// runs matmux there (src/mobile/sshlink.h), so the terminals stay on the computer. When the
// connection is lost (the phone slept, the network changed) the app connects again by itself and
// `matmux --last` comes back to the same terminal. The pretend system is there too (d).
#include "computers.h"
#include "daemonsession.h"
#include "filesession.h"
#include "fontpath.h"
#include "launcher.h"
#include "palette.h"
#ifdef MATTERM_MOBILE_LOCAL_SHELL
#include "ptylink.h"
#endif
#include "scriptedlink.h"
#include "scriptedprogram.h"
#include "sidemenu.h"
#include "sshlink.h"
#include "terminalmodel.h"
#include "terminalwindow.h"
#include "vtparser.h"

#include <SDL.h>
#ifdef __ANDROID__
#include <jni.h>
#endif
#include <fcntl.h>
#include <mutex>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <sys/stat.h>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

// Files the system's picker gave (Android): what for, the descriptor (-1: none, with the error
// in `name` or nothing when the owner cancelled), the name shown for it and its size (-1: unknown).
constexpr int kDocumentSend = 1, kDocumentSave = 2;
struct Document {
    int purpose = 0;
    posix::UniqueFd fd;
    std::string name;
    long long size = -1;
};
// Filled on Android's UI thread, emptied on the GUI thread.
class Documents {
public:
    void add(Document d) {
        std::lock_guard lock(mutex_);
        waiting_.push_back(std::move(d));
    }
    std::vector<Document> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(waiting_, {});
    }

private:
    std::mutex mutex_;
    std::vector<Document> waiting_;
};
Documents &documents() {
    static Documents d;
    return d;
}

void usage(std::ostream &out, const char *program) {
    out << "Usage: " << program << " [OPTIONS]\n\n"
        << "matterm's phone app: computers to log in to over ssh, running matmux there.\n\n"
           "  --help, -h          Show this help.\n"
           "  --data DIR          Where the app keeps its computers, key and known hosts\n"
           "                      (default: SDL's folder for the app's preferences).\n"
           "  --bundle DIR        The matmux and matterm-daemon it can install: DIR/manifest\n"
           "                      lists \"name link file\" per line (the APK has its own).\n"
           "  --touch             The phone's interface (always on on Android).\n"
           "  --size WxH          The window's size in pixels (default: 960x640).\n"
           "  --font-size PIXELS  Font size, 1..128 (default: 18; on a phone 12, in\n"
           "                      density-independent pixels).\n"
           "  --smoke-test        Hidden-window self-test, then exit; with --type TEXT,\n"
           "                      --menu ROW-TEXT (taps it in the side menu) and\n"
           "                      --expect TEXT steps (\\r: Enter, \\e: Escape) it drives the app.\n";
}

// A whole file through SDL, so that a path into the APK's assets works too.
std::optional<std::string> readFile(const std::string &path) {
    SDL_RWops *file = SDL_RWFromFile(path.c_str(), "rb");
    if (!file) {
        return std::nullopt;
    }
    std::string data;
    char buffer[65536];
    std::size_t n = 0;
    while ((n = SDL_RWread(file, buffer, 1, sizeof buffer)) > 0) {
        data.append(buffer, n);
    }
    SDL_RWclose(file);
    return data;
}

bool writeFile(const std::string &path, const std::string &data) {
    const std::string temporary = path + ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out.write(data.data(), std::streamsize(data.size()))) {
            return false;
        }
    }
    return std::rename(temporary.c_str(), path.c_str()) == 0;
}

// The programs the app can install, from `dir`/manifest: "name link file" per line.
std::vector<mobile::SshSetup::Program> loadBundle(const std::string &dir) {
    std::vector<mobile::SshSetup::Program> out;
    const auto manifest = readFile(dir + "/manifest");
    if (!manifest) {
        return out;
    }
    std::istringstream lines(*manifest);
    std::string name, link, file;
    while (lines >> name >> link >> file) {
        if (auto data = readFile(dir + "/" + file)) {
            out.push_back({name, link, std::move(*data)});
        }
        else {
            return {};
        }
    }
    return out;
}

class MobileHost final : public TerminalWindowHost {
public:
    MobileHost(std::string data, std::string bundle)
        : data_(std::move(data)), bundle_(std::move(bundle)) {}

    void start(TerminalScreen &screen) override {
        screen_ = &screen;
        if (const auto text = readFile(path("computers"))) {
            computers_ = mobile::parseComputers(*text);
        }
        std::string error;
        publicKey_ = mobile::ensureIdentity(path("id_ed25519"), "matterm-phone", error);
        // Android may end the app while it is away (it needs the memory): it was connected then,
        // so it connects again, to the same terminal, instead of starting on the list.
        const auto was = resume ? readFile(path("resume")) : std::nullopt;
        showMenu(publicKey_.empty() ? "No key for this phone: " + error : "");
        if (was) {
            std::istringstream lines(*was);
            std::string magic, name, id;
            std::getline(lines, magic);
            std::getline(lines, name);
            std::getline(lines, id);
            for (std::size_t i = 0; magic == "matterm-resume-1" && i < computers_.size(); ++i) {
                if (computers_[i].name == name) {
                    preferredId_ = id;
                    handle(mobile::Launcher::Request{mobile::Launcher::Request::Kind::Connect, i});
                    break;
                }
            }
        }
    }

    // Started from the list again (not after Android ended the app): see start().
    bool resume = true;

    TerminalLink *link() override {
        switch (state_) {
        case State::Menu:
            return menu_.get();
        case State::Demo:
            return demo_.get();
        case State::Ssh:
            // In tabs the keys go to the terminal shown; ssh itself carries only streams.
            return tabs() ? static_cast<TerminalLink *>(terminal_.get()) : ssh_.get();
        case State::Waiting:
            return nullptr;
        case State::Local:
#ifdef MATTERM_MOBILE_LOCAL_SHELL
            return local_.get();
#else
            return nullptr;
#endif
        }
        return nullptr;
    }

    void tick() override {
        const auto now = SDL_GetTicks64();
        if (state_ == State::Menu) {
            menu_->tick();
            if (const auto request = launcher_->takeRequest()) {
                handle(*request);
            }
        }
        else if (state_ == State::Demo) {
            demo_->tick();
        }
#ifdef MATTERM_MOBILE_LOCAL_SHELL
        else if (state_ == State::Local) {
            local_->pump();
        }
#endif
        else if (state_ == State::Ssh) {
            wasConnected_ = wasConnected_ || ssh_->connected();
            ssh_->poll();
            if (streamClosedAt_ != 0 && state_ == State::Ssh && ssh_ && !ssh_->lost() && ssh_->connected() &&
                now - streamClosedAt_ > 6000) {
                // The connection answers: another window took the terminal; it can be taken
                // back from where its output stopped here.
                streamClosedAt_ = 0;
                takenId_ = currentId_;
                dropTerminal();
                say("This terminal is shown elsewhere now (" + streamWhy_ + ").");
                say("Enter: take it back. ≡ or Cmd: another one.");
            }
            if (terminal_) {
                terminal_->tick();
                if (!terminal_->id().empty()) {
                    currentId_ = terminal_->id();
                }
                if (currentId_ != rememberedId_) {
                    remember();
                }
            }
            if (files_) {
                files_->poll();
                if (files_ && files_->ended() && !files_->busy()) {
                    files_.reset();
                }
            }
            // By index: an answer may ask the next question (calls_ grows meanwhile).
            for (std::size_t i = 0; i < calls_.size(); ++i) {
                calls_[i]->poll();
            }
            calls_.erase(std::remove_if(calls_.begin(), calls_.end(), [](const auto &c) { return c->finished(); }),
                         calls_.end());
        }
        else if (state_ == State::Waiting && now >= retryAt_) {
            connect(true);
        }
        takeDocuments();
        keepAlive();
        // What a link's callback decided, done now that no callback runs.
        // In order: two can come from one frame (the connection lost, and with it the
        // terminal's stream), and neither may hide the other.
        while (!next_.empty()) {
            auto due = std::move(next_);
            next_.clear();
            for (auto &step : due) {
                step();
            }
        }
    }

    bool animating() const override {
        if (state_ == State::Menu) {
            return menu_->nextDeadline().has_value();
        }
        if (state_ == State::Demo) {
            return demo_->nextDeadline().has_value();
        }
        return state_ == State::Ssh && (ssh_->pending() || !calls_.empty());
    }
    bool running() const override {
        return true;
    }

    void exited(int code) override {
        if (state_ == State::Demo || state_ == State::Local) {
            later([this] { showMenu(""); });
        }
        else if (state_ == State::Ssh && tabs()) {
            // The program in the terminal shown ended: show the most recent other one (or a new
            // one when it was the last).
            const std::string ended = currentId_;
            later([this, ended] {
                dropTerminal();
                currentId_.clear();
                refreshList(ended);
            });
        }
        else if (state_ == State::Ssh) {
            // matmux ended: Ctrl+B d, or its last terminal closed. Not a lost connection.
            later([this, code] {
                // A failure's message is on the screen, which the list replaces: keep its end.
                showMenu(code == 0 ? "" : lastLines(5) + "It ended with code " + std::to_string(code) + ".");
            });
        }
    }

    void closed(std::string_view reason) override {
        if (state_ == State::Local) {
            later([this] { showMenu(""); });
            return;
        }
        if (state_ != State::Ssh) {
            return;
        }
        if (tabs()) {
            // The terminal's stream ended. Either the connection died (the phone slept: then the
            // ssh link says so within seconds and the app connects again), or it lives and another
            // window took the terminal over. The link is asked at once; only a connection that
            // still answers after a few seconds means a takeover.
            const std::string why(reason);
            later([this, why] {
                if (!ssh_) {
                    return;
                }
                streamWhy_ = why;
                streamClosedAt_ = SDL_GetTicks64();
                ssh_->probe();
            });
            return;
        }
        sshClosed(std::string(reason));
    }

    bool input(std::string_view bytes) override {
        if (paletteOpen_) {
            if (const auto chosen = palette_.key(bytes)) {
                runPalette(*chosen);
            }
            if (paletteOpen_) {
                drawPalette();
            }
            return true;
        }
        if (menuOpen_) {
            if (const auto choice = sideMenu_.key(bytes)) {
                choose(*choice);
            }
            drawMenu();
            return true;
        }
        if (state_ == State::Waiting) {
            if (bytes == "\x1b" || bytes == "\x03") {
                showMenu("Stopped connecting again.");
            }
            else if (bytes == "\r") {
                connect(true);
            }
            return true;
        }
        if (state_ != State::Ssh) {
            return false;
        }
        if (asking_) {
            answerKeys(bytes);
            return true;
        }
        if (!ssh_->connected()) {
            if (bytes == "\x1b" || bytes == "\x03") {
                ssh_->close();
                showMenu("Cancelled.");
            }
            return true; // Nothing to type into yet.
        }
        if (tabs() && !terminal_ && !takenId_.empty() && (bytes == "\r" || bytes == "\n")) {
            const std::string id = std::exchange(takenId_, {});
            openTerminal(id, resumeOffset_); // Taken back: only what it wrote meanwhile comes.
            return true;
        }
        return tabs() && !terminal_; // Between terminals: nowhere to type.
    }

    bool answerQueries() const override {
        // A chunk of output that ends at or before the replay's end is old output (the session
        // counts a chunk before handing it on).
        return !(state_ == State::Ssh && terminal_ && replayEnd_ > 0 && terminal_->receivedOffset() <= replayEnd_);
    }

    void palette() override {
        paletteOpen_ = !paletteOpen_;
        if (paletteOpen_) {
            menuOpen_ = false;
            palette_.open(paletteItems());
            drawPalette();
            if (tabs() && ssh_ && ssh_->connected()) {
                refreshList({}, false); // Terminals as they are now; the palette follows.
            }
        }
    }

    void menu() override {
        paletteOpen_ = false;
        menuOpen_ = !menuOpen_;
        if (menuOpen_) {
            updateMenu();
            sideMenu_.opened();
            if (tabs() && ssh_ && ssh_->connected()) {
                refreshList({}, false); // The list as it is now (other clients may have changed it).
            }
            drawMenu();
        }
    }
    const TerminalModel *overlay() const override {
        return paletteOpen_ ? paletteModel_.get() : menuOpen_ ? menuModel_.get() : nullptr;
    }
    void overlayTap(int, int row) override {
        if (paletteOpen_) {
            if (const auto chosen = palette_.tap(row)) {
                runPalette(*chosen);
            }
            if (paletteOpen_) {
                drawPalette();
            }
            return;
        }
        if (const auto choice = sideMenu_.tap(row)) {
            choose(*choice);
        }
        drawMenu();
    }

    void appState(bool foreground) override {
        if (!foreground) {
            return;
        }
        // Back from the background: the connection may have died while the phone slept. Ask at
        // once instead of finding out at the next keepalive; when it is gone, connect again now.
        if (state_ == State::Ssh) {
            ssh_->probe();
        }
        else if (state_ == State::Waiting) {
            retryAt_ = 0;
        }
    }

    // The smoke test: the list appears; then the steps given with --type, --expect and --menu,
    // in order (keys typed as on the keyboard; text waited for on the screen, up to 30 s each; a
    // row of the side menu tapped, opening it first).
    struct Step {
        enum class Kind { Type, Expect, Menu, Palette, Wait } kind = Kind::Type;
        std::string text;
    };
    std::vector<Step> steps;

    std::optional<int> smoke(TerminalScreen &screen) override {
        smoking_ = true;
        const auto textOf = [](const TerminalModel &model) {
            std::string text;
            for (std::size_t y = 0; y < model.rows(); ++y) {
                for (std::size_t x = 0; x < model.columns(); ++x) {
                    const auto c = model.cell(x, y).codePoint;
                    text.push_back(c < 128 ? char(c) : '?');
                }
                text.push_back('\n');
            }
            return text;
        };
        const auto screenText = [&] {
            return textOf(screen.model()) + (menuOpen_ ? textOf(*menuModel_) : std::string()) +
                   (paletteOpen_ && paletteModel_ ? textOf(*paletteModel_) : std::string());
        };
        const auto frame = [&] {
            tick();
            screen.sync();
            SDL_Delay(10);
        };
        for (int i = 0; i < 4; ++i) {
            frame();
        }
        if (!resume && screenText().rfind("matterm", 0) != 0) {
            throw std::runtime_error("mobile smoke: no list of computers:\n" + screenText());
        }
        for (const auto &step : steps) {
            if (step.kind == Step::Kind::Type) {
                if (!input(step.text) && link()) {
                    link()->sendInput(step.text);
                }
                frame();
                continue;
            }
            if (step.kind == Step::Kind::Wait) {
                const auto until = SDL_GetTicks64() + Uint64(std::atoi(step.text.c_str()));
                while (SDL_GetTicks64() < until) {
                    frame();
                }
                continue;
            }
            if (step.kind == Step::Kind::Palette) {
                // Open it, type what finds the command, Enter.
                if (!paletteOpen_) {
                    palette();
                }
                frame();
                input(step.text + "\r");
                frame();
                std::cout << "palette: " << step.text << "\n";
                continue;
            }
            if (step.kind == Step::Kind::Menu) {
                if (!menuOpen_) {
                    menu();
                }
                if (step.text.empty()) {
                    frame(); // Only opened: a following --expect can wait for its rows.
                    continue;
                }
                // The row whose text has step.text.
                const auto text = textOf(*menuModel_);
                int row = 0;
                bool found = false;
                for (std::size_t at = 0, end; (end = text.find('\n', at)) != std::string::npos; at = end + 1, ++row) {
                    if (text.substr(at, end - at).find(step.text) != std::string::npos) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    throw std::runtime_error("mobile smoke: no \"" + step.text + "\" in the menu:\n" + text);
                }
                overlayTap(0, row);
                frame();
                std::cout << "tapped: " << step.text << "\n";
                continue;
            }
            const auto deadline = SDL_GetTicks64() + 30000;
            while (screenText().find(step.text) == std::string::npos && SDL_GetTicks64() < deadline) {
                frame();
            }
            if (screenText().find(step.text) == std::string::npos) {
                throw std::runtime_error("mobile smoke: \"" + step.text + "\" never showed:\n" + screenText());
            }
            std::cout << "saw: " << step.text << "\n";
        }
        screen.draw();
        std::cout << "matterm-mobile smoke test passed\n";
        return 0;
    }

private:
    enum class State { Menu, Demo, Ssh, Waiting, Local };

    std::string path(const char *name) const {
        return data_ + "/" + name;
    }
    bool tabs() const {
        return (state_ == State::Ssh || state_ == State::Waiting) && tabsFor(computer_);
    }

    std::unique_ptr<ScriptedLink> program(std::unique_ptr<ScriptedLink::Program> program) {
        const auto begin = std::chrono::steady_clock::now();
        ScriptedLink::Config config;
        config.clock = [begin] {
            return protocol::Time(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - begin));
        };
        config.columns = screen_->columns();
        config.rows = screen_->rows();
        return std::make_unique<ScriptedLink>(config, Script(), std::move(program));
    }

    // What start() connects to again: the computer and the terminal shown.
    void remember() {
        rememberedId_ = currentId_;
        if (computer_ < computers_.size()) {
            writeFile(path("resume"), "matterm-resume-1\n" + computers_[computer_].name + "\n" + currentId_ + "\n");
        }
    }

    // Back to the list: whatever ran left its modes (alternate screen, mouse), so reset first.
    void showMenu(const std::string &notice) {
        std::error_code ignored;
        std::filesystem::remove(path("resume"), ignored); // On the list: nothing to come back to.
        dropTerminal();
        files_.reset();
        dropOutgoing();
        pendingFetch_.clear();
        listedFolder_.clear();
        calls_.clear();
        ssh_.reset();
        demo_.reset();
#ifdef MATTERM_MOBILE_LOCAL_SHELL
        local_.reset();
#endif
        asking_.reset();
        currentId_.clear();
        resumeOffset_ = 0;
        terminals_.clear();
        screen_->reset();
#ifdef MATTERM_MOBILE_LOCAL_SHELL
        const bool localShell = true;
#else
        const bool localShell = false;
#endif
        auto launcher = std::make_unique<mobile::Launcher>(computers_, publicKey_, notice, localShell);
        launcher_ = launcher.get();
        menu_ = program(std::move(launcher));
        state_ = State::Menu;
        menuOpen_ = false;
        paletteOpen_ = false;
    }

    void handle(const mobile::Launcher::Request &request) {
        using Kind = mobile::Launcher::Request::Kind;
        if (request.kind == Kind::Save) {
            computers_ = launcher_->computers();
            if (!writeFile(path("computers"), mobile::formatComputers(computers_))) {
                later([this] { showMenu("Could not save the list in " + data_ + "."); });
            }
        }
        else if (request.kind == Kind::LocalShell) {
            later([this] { openLocalShell(); });
        }
        else if (request.kind == Kind::CopyKey) {
            SDL_SetClipboardText(publicKey_.c_str());
        }
        else if (request.kind == Kind::ImportKey) {
            const std::string text = request.text;
            later([this, text] { importKey(text); });
        }
        else if (request.kind == Kind::Demo) {
            later([this] {
                fakeos::Config pretend;
                pretend.columns = screen_->columns();
                pretend.rows = screen_->rows();
                pretend.seed = std::uint64_t(SDL_GetTicks64());
                pretend.unixTime = std::int64_t(std::time(nullptr));
                pretend.revealCharsPerSecond = 1250;
                screen_->reset();
                demo_ = program(std::make_unique<fakeos::ScriptedProgram>(pretend));
                state_ = State::Demo;
            });
        }
        else if (request.index < computers_.size()) {
            computer_ = request.index;
            remember();
            attempts_ = 0;
            modeOverride_.reset();
            messages_.clear();
            messagesBegan_ = SDL_GetTicks64();
            later([this] { connect(false); });
        }
    }

    // A shell on this phone (or this computer, on the desktop): Android's /system/bin/sh, in the
    // app's own folder (its home), with the phone's own tools (toybox).
    void openLocalShell() {
#ifdef MATTERM_MOBILE_LOCAL_SHELL
        menu_.reset();
        launcher_ = nullptr;
        screen_->reset();
#ifdef __ANDROID__
        const std::string shell = "/system/bin/sh";
#else
        const char *own = std::getenv("SHELL");
        const std::string shell = own && *own ? own : "/bin/sh";
#endif
        try {
            local_ = std::make_unique<PtyLink>(std::vector<std::string>{shell}, screen_->columns(), screen_->rows(),
                                               "xterm-256color", PtyProcess::ColorCapability::TrueColor, data_,
                                               std::vector<std::string>{"HOME=" + data_});
            state_ = State::Local;
        }
        catch (const std::exception &error) {
            showMenu(std::string("No shell here: ") + error.what());
        }
#endif
    }

    // A pasted private key instead of the app's own, after it proved readable.
    void importKey(const std::string &text) {
        const std::string candidate = path("id_ed25519.import");
        std::string error;
        if (!writeFile(candidate, text)) {
            showMenu("Could not keep the key.");
            return;
        }
        ::chmod(candidate.c_str(), 0600);
        const auto line = mobile::publicKeyOf(candidate, "matterm-phone", error);
        if (line.empty()) {
            std::remove(candidate.c_str());
            showMenu("Not imported: " + error + ".");
            return;
        }
        std::rename(candidate.c_str(), path("id_ed25519").c_str());
        publicKey_ = line;
        showMenu("Imported. This phone's key is now " + line.substr(0, std::min<std::size_t>(line.size(), 40)) +
                 "...");
    }

    void connect(bool again) {
        menu_.reset();
        launcher_ = nullptr;
        asking_.reset();
        wasConnected_ = false;
        if (!again) {
            screen_->reset();
        }
        mobile::SshSetup setup;
        setup.computer = computers_[computer_];
        if (modeOverride_) {
            setup.computer.mode = *modeOverride_;
        }
        setup.identity = path("id_ed25519");
        setup.knownHosts = path("known_hosts");
        const std::string bundle = bundle_;
        setup.bundle = [bundle] { return loadBundle(bundle); };
#ifdef MATTERM_RELEASE
        setup.release = MATTERM_RELEASE; // Downloaded onto the computer when there is no bundle.
#endif
        if (const char *base = std::getenv("MATTERM_RELEASE_BASE")) {
            setup.releaseBase = base; // Tests: another place than GitHub.
        }
        ssh_ = std::make_unique<mobile::SshLink>(std::move(setup), screen_->columns(), screen_->rows());
        ssh_->onStatus = [this](const std::string &text) { say(text); };
        ssh_->onQuestion = [this](const mobile::SshLink::Question &question) {
            asking_ = question;
            typed_.clear();
            screen_->print("\r\n" + question.text);
        };
        if (tabsFor(computer_)) {
            // The terminals come through the daemon's protocol: the ssh link reports only how the
            // connection itself ends.
            TerminalLink::Events events;
            events.closed = [this](std::string_view reason) {
                const std::string why(reason);
                later([this, why] { sshClosed(why); });
            };
            ssh_->setEvents(std::move(events));
            ssh_->onDaemon = [this](const std::string &) {
                later([this] {
                    if (!currentId_.empty()) {
                        openTerminal(currentId_, resumeOffset_); // Back after a lost connection.
                    }
                    else {
                        refreshList({});
                    }
                });
            };
        }
        state_ = State::Ssh;
    }

    // The way computer `index` is used now (the matmux fallback may stand in for tabs).
    bool tabsFor(std::size_t index) const {
        return index < computers_.size() && !modeOverride_ && computers_[index].mode == mobile::Computer::Mode::Tabs;
    }

    void sshClosed(const std::string &why) {
        if (ssh_ && ssh_->lost() && wasConnected_) {
            lostConnection(why);
        }
        else {
            showMenu(why);
        }
    }

    // The terminals there, most recently used first, for the menu. `show`: when nothing is shown,
    // show the most recent one that is not `skip` (or a new one when there is none).
    void refreshList(const std::string &skip, bool show = true) {
        const int fd = ssh_ ? ssh_->openStream() : -1;
        if (fd < 0) {
            return;
        }
        calls_.push_back(std::make_unique<mobile::ControlCall>(
            fd, mtd::ListSessions{}, [this, skip, show](std::optional<mtd::ControlReply> reply, const mtd::ControlWelcome &welcome) {
                const auto *list = reply ? std::get_if<mtd::SessionList>(&*reply) : nullptr;
                if (!list) {
                    const auto *refused = reply ? std::get_if<mtd::ControlError>(&*reply) : nullptr;
                    say(!reply     ? "The daemon did not answer through ssh."
                        : refused ? "The daemon refused to list its terminals: " + refused->reason
                                  : "The daemon answered something else than its terminals.");
                    if (!terminal_ && show) {
                        // Without the protocol, matmux in a terminal still works (one at a time).
                        say("Using matmux instead (no side menu of terminals) ...");
                        later([this] {
                            modeOverride_ = mobile::Computer::Mode::Matmux;
                            files_.reset();
                            ssh_.reset();
                            connect(true);
                        });
                    }
                    return;
                }
                std::vector<Entry> entries;
                for (const auto &s : list->sessions) {
                    entries.push_back({s.id, s.name, {}, s.outputEnd, {}, s.attached});
                }
                const auto version = mtd::versionFromWelcome(welcome.build, welcome.version);
                if (version.additive >= 5 && !entries.empty()) {
                    details(std::move(entries), version.additive >= 7, skip, show);
                }
                else {
                    listed(std::move(entries), skip, show);
                }
            }));
    }

    struct Entry {
        std::string id, name, place;
        std::uint64_t outputEnd = 0; // What it had written when listed: where its replay ends.
        std::optional<std::uint64_t> usedAgeMs;
        bool attached = false;
    };

    // Where each terminal is and when it was last used (up to 16 of them).
    void details(std::vector<Entry> entries, bool usedAge, const std::string &skip, bool show) {
        const int fd = ssh_ ? ssh_->openStream() : -1;
        if (fd < 0) {
            return;
        }
        mtd::GetSessionDetails request;
        for (std::size_t i = 0; i < entries.size() && i < mtd::kMaxDetailIds; ++i) {
            request.ids.push_back(entries[i].id);
        }
        request.includeUsedAge = usedAge;
        calls_.push_back(std::make_unique<mobile::ControlCall>(
            fd, request,
            [this, entries = std::move(entries), skip, show](std::optional<mtd::ControlReply> reply,
                                                             const mtd::ControlWelcome &) mutable {
                if (const auto *d = reply ? std::get_if<mtd::SessionDetails>(&*reply) : nullptr) {
                    for (const auto &row : d->rows) {
                        for (auto &e : entries) {
                            if (e.id == row.id) {
                                e.place = terminalLabel(row);
                                e.usedAgeMs = row.usedAgeMs;
                            }
                        }
                    }
                }
                listed(std::move(entries), skip, show);
            }));
    }

    // A terminal without a name of its own: the program in front and the last folder of where it
    // is ("node · matterm"); a shell waiting for a command: only the folder.
    static std::string terminalLabel(const mtd::SessionDetail &row) {
        const auto slash = row.cwd.rfind('/');
        const std::string folder = slash == std::string::npos || slash + 1 == row.cwd.size()
                                       ? row.cwd
                                       : row.cwd.substr(slash + 1);
        if (row.command.empty() || !row.foregroundBusy.value_or(false)) {
            return folder;
        }
        const std::string program = row.command[0].substr(row.command[0].rfind('/') + 1);
        return folder.empty() ? program : program + " · " + folder;
    }

    void listed(std::vector<Entry> entries, const std::string &skip, bool show) {
        std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
            return a.usedAgeMs.value_or(~0ull) < b.usedAgeMs.value_or(~0ull);
        });
        terminals_ = entries;
        updateMenu();
        if (menuOpen_) {
            drawMenu();
        }
        if (paletteOpen_) {
            palette_.update(paletteItems());
            drawPalette();
        }
        if (!show || terminal_) {
            return;
        }
        for (const auto &e : entries) {
            if (!preferredId_.empty() && e.id == preferredId_) {
                preferredId_.clear();
                openTerminal(e.id, 0, e.outputEnd);
                return;
            }
        }
        preferredId_.clear();
        for (const auto &e : entries) {
            if (e.id != skip) {
                openTerminal(e.id, 0, e.outputEnd);
                return;
            }
        }
        openTerminal({}, 0); // None: a new one.
    }

    // Shows terminal `id` (a new one when empty); after a lost connection, from `offset` on.
    // `replayEnd`: where the replay of its old output ends (from the list); no answers to queries
    // until then (answerQueries).
    void openTerminal(const std::string &id, std::uint64_t offset, std::uint64_t replayEnd = 0) {
        takenId_.clear();
        streamClosedAt_ = 0;
        const int fd = ssh_ ? ssh_->openStream() : -1;
        if (fd < 0) {
            dropTerminal();
            return;
        }
        // The new one before the old one goes: the window tells links apart by address.
        auto fresh = std::make_unique<mobile::DaemonTerminal>(fd, id, offset, screen_->columns(), screen_->rows(),
                                                              [this] { screen_->reset(); });
        dropTerminal();
        if (offset == 0) {
            screen_->reset();
        }
        resumeOffset_ = offset;
        currentId_ = id;
        replayEnd_ = replayEnd;
        terminal_ = std::move(fresh);
        updateMenu();
    }

    // Lets go of the terminal shown; it keeps running in the daemon. Its events go nowhere from
    // now on (its connection closing is not the next terminal's).
    void dropTerminal() {
        if (terminal_) {
            resumeOffset_ = terminal_->receivedOffset();
            terminal_->setEvents({});
            terminal_->detach();
            terminal_.reset();
        }
    }

    // The menu's content for what is on now.
    void updateMenu() {
        mobile::SideMenu::Content c;
        c.connected = state_ == State::Ssh && ssh_ && ssh_->connected();
        c.active = state_ == State::Ssh || state_ == State::Waiting || state_ == State::Local;
        c.messages = messages_;
        c.tabs = tabs();
        c.title = state_ == State::Menu ? "matterm" : computer_ < computers_.size() ? computers_[computer_].name : "matterm";
        c.current = currentId_;
        for (const auto &e : terminals_) {
            std::string label = !e.name.empty() ? e.name : !e.place.empty() ? e.place : "terminal";
            std::string detail = e.id == currentId_                ? ""
                                 : e.attached                         ? "open elsewhere"
                                 : e.usedAgeMs && *e.usedAgeMs > 0 ? shortAgo(*e.usedAgeMs)
                                                                      : "";
            c.terminals.push_back({e.id, label, detail});
            if (e.id == currentId_) {
                c.currentName = e.name;
            }
        }
        if (!currentId_.empty() && std::none_of(terminals_.begin(), terminals_.end(),
                                                [&](const Entry &e) { return e.id == currentId_; })) {
            c.terminals.insert(c.terminals.begin(), {currentId_, "this terminal", "new"});
        }
        sideMenu_.set(std::move(c));
    }

    static std::string shortAgo(std::uint64_t ms) {
        return mobile::shortAge(ms) + " ago";
    }

    // The palette's commands for what is on now (src/mobile/palette.h).
    std::vector<mobile::Palette::Item> paletteItems() const {
        std::vector<mobile::Palette::Item> items;
        const bool connected = state_ == State::Ssh && ssh_ && ssh_->connected();
        if (state_ == State::Menu) {
            for (std::size_t i = 0; i < computers_.size(); ++i) {
                items.push_back({"Connect to " + computers_[i].name, "connect:" + std::to_string(i)});
            }
#ifdef MATTERM_MOBILE_LOCAL_SHELL
            items.push_back({"A shell on this phone", "shell"});
#endif
            items.push_back({"Demo", "demo"});
        }
        if (tabs() && connected) {
            for (const auto &t : sideMenu_.content().terminals) {
                if (t.id != currentId_) {
                    items.push_back({"Show " + t.label + (t.detail.empty() ? "" : "  " + t.detail), "switch:" + t.id});
                }
            }
            items.push_back({"New terminal", "new"});
            if (sideMenu_.content().terminals.size() > 1) {
                items.push_back({"Next terminal", "next"});
                items.push_back({"Previous terminal", "previous"});
            }
            if (!currentId_.empty()) {
                items.push_back({"Fetch a file from the computer", "fetch"});
                items.push_back({"Send a file to the computer", "send"});
                if (files_ && files_->busy()) {
                    items.push_back({"Stop fetching or sending", "files-stop"});
                }
                items.push_back({"Rename this terminal", "rename", "New name:", sideMenu_.content().currentName});
                items.push_back({"End this terminal", "end", "Type yes to end it:"});
            }
        }
        if (state_ != State::Menu) {
            items.push_back({"Paste", "paste"});
            items.push_back({"Select all text", "select-all"});
            items.push_back({"Copy all text", "copy-all"});
            items.push_back({"Scroll to the oldest line", "oldest"});
            items.push_back({"Scroll to the newest output", "newest"});
        }
        if (!publicKey_.empty()) {
            items.push_back({"Copy this phone's public key", "copy-key"});
        }
        items.push_back({"About matterm", "about"});
        items.push_back({"Larger text", "larger"});
        items.push_back({"Smaller text", "smaller"});
        items.push_back({"Side menu", "menu"});
        if (!messages_.empty()) {
            items.push_back({"Messages of the connection", "messages"});
        }
        if (state_ == State::Ssh || state_ == State::Waiting || state_ == State::Local) {
            items.push_back({connected || state_ == State::Local ? "Disconnect" : "Stop connecting", "disconnect"});
        }
        return items;
    }

    void drawPalette() {
        const int columns = std::max(16, screen_->columns());
        const int rows = std::max(4, screen_->rows());
        if (!paletteModel_ || int(paletteModel_->columns()) != columns || int(paletteModel_->rows()) != rows) {
            paletteParser_.reset();
            paletteModel_ = std::make_unique<TerminalModel>(std::size_t(columns), std::size_t(rows), 0);
            paletteParser_ = std::make_unique<VtParser>(*paletteModel_);
        }
        paletteParser_->feed(palette_.drawing(columns, rows));
    }

    // What the palette chose ("id" or "id:words").
    void runPalette(const std::string &chosen) {
        const auto colon = chosen.find(':');
        const std::string id = chosen.substr(0, colon);
        const std::string words = colon == std::string::npos ? std::string() : chosen.substr(colon + 1);
        paletteOpen_ = false;
        if (id == "switch") {
            std::uint64_t end = 0;
            for (const auto &e : terminals_) {
                if (e.id == words) {
                    end = e.outputEnd;
                }
            }
            openTerminal(words, 0, end);
        }
        else if (id == "new") {
            openTerminal({}, 0);
        }
        else if (id == "rename") {
            rename(currentId_, words);
        }
        else if (id == "end") {
            if (words == "yes" && terminal_) {
                terminal_->close();
            }
        }
        else if (id == "paste") {
            screen_->paste();
        }
        else if (id == "fetch") {
            filesAt({}, false);
        }
        else if (id == "send") {
            pickToSend();
        }
        else if (id == "send-path") {
            sendLocalPath(words);
        }
        else if (id == "files-stop") {
            if (files_) {
                files_->cancel();
            }
        }
        else if (id == "fetch-up" || id == "send-up") {
            const auto slash = listedFolder_.rfind('/');
            filesAt(slash == 0 || slash == std::string::npos ? "/" : listedFolder_.substr(0, slash), id == "send-up");
        }
        else if (id == "fetch-dir") {
            filesAt(joinPath(listedFolder_, words), false);
        }
        else if (id == "fetch-file") {
            pickToSave(joinPath(listedFolder_, words));
        }
        else if (id == "send-to") {
            sendInto(words.empty() ? listedFolder_ : joinPath(listedFolder_, words), false);
        }
        else if (id == "send-replace") {
            if (words == "yes") {
                sendInto(replaceFolder_, true);
            }
            else {
                dropOutgoing();
            }
        }
        else if (id == "next" || id == "previous") {
            const auto &list = sideMenu_.content().terminals;
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (list[i].id == currentId_) {
                    const auto &to = list[(i + (id == "next" ? 1 : list.size() - 1)) % list.size()];
                    std::uint64_t end = 0;
                    for (const auto &e : terminals_) {
                        if (e.id == to.id) {
                            end = e.outputEnd;
                        }
                    }
                    openTerminal(to.id, 0, end);
                    break;
                }
            }
        }
        else if (id == "select-all") {
            screen_->selectAll();
        }
        else if (id == "copy-all") {
            screen_->copyAll();
        }
        else if (id == "oldest" || id == "newest") {
            screen_->scrollTo(id == "oldest" ? -1 : 1);
        }
        else if (id == "copy-key") {
            note(SDL_SetClipboardText(publicKey_.c_str()) == 0 ? "This phone's key copied"
                                                                        : "Could not copy: " + std::string(SDL_GetError()));
        }
        else if (id == "about") {
#ifdef MATTERM_RELEASE
            note("matterm " MATTERM_RELEASE ", GPL-3.0, github.com/mls-m5/matterm");
#else
            note("matterm (a development build), GPL-3.0, github.com/mls-m5/matterm");
#endif
        }
        else if (id == "larger" || id == "smaller") {
            screen_->zoom(id == "larger" ? 1 : -1);
        }
        else if (id == "menu") {
            menu();
        }
        else if (id == "messages") {
            menu();
            sideMenu_.showMessages();
            drawMenu();
        }
        else if (id == "disconnect") {
            later([this] { showMenu("Disconnected."); });
        }
        else if (id == "connect") {
            handle(mobile::Launcher::Request{mobile::Launcher::Request::Kind::Connect, std::size_t(std::atoi(words.c_str()))});
        }
        else if (id == "shell") {
            later([this] { openLocalShell(); });
        }
        else if (id == "demo") {
            handle(mobile::Launcher::Request{mobile::Launcher::Request::Kind::Demo});
        }
    }

    void drawMenu() {
        const int columns = std::max(16, std::min(40, screen_->columns() * 3 / 4));
        const int rows = std::max(4, screen_->rows());
        if (!menuModel_ || int(menuModel_->columns()) != columns || int(menuModel_->rows()) != rows) {
            menuParser_.reset();
            menuModel_ = std::make_unique<TerminalModel>(std::size_t(columns), std::size_t(rows), 0);
            menuParser_ = std::make_unique<VtParser>(*menuModel_);
        }
        menuParser_->feed(sideMenu_.drawing(columns, rows));
    }

    void choose(const mobile::SideMenu::Choice &choice) {
        using Action = mobile::SideMenu::Action;
        switch (choice.action) {
        case Action::Close:
            menuOpen_ = false;
            break;
        case Action::Paste:
            menuOpen_ = false;
            screen_->paste();
            break;
        case Action::Switch:
            menuOpen_ = false;
            if (choice.id != currentId_) {
                std::uint64_t end = 0;
                for (const auto &e : terminals_) {
                    if (e.id == choice.id) {
                        end = e.outputEnd;
                    }
                }
                openTerminal(choice.id, 0, end);
            }
            break;
        case Action::New:
            menuOpen_ = false;
            openTerminal({}, 0);
            break;
        case Action::Rename:
            rename(choice.id, choice.text);
            break;
        case Action::End:
            menuOpen_ = false;
            if (terminal_) {
                terminal_->close(); // The program ends; exited() then shows another terminal.
            }
            break;
        case Action::Disconnect:
            menuOpen_ = false;
            later([this] { showMenu("Disconnected."); });
            break;
        case Action::Messages:
            break; // The menu shows them itself.
        case Action::CopyMessages: {
            std::string all;
            for (const auto &m : messages_) {
                all += m + "\n";
            }
            all += "-- details --\n" + mobile::recentTrace();
            if (SDL_SetClipboardText(all.c_str()) == 0) {
                note("Messages copied");
            }
            else {
                note(std::string("Could not copy: ") + SDL_GetError());
            }
            break;
        }
        }
    }

    void rename(const std::string &id, const std::string &name) {
        const int fd = ssh_ ? ssh_->openStream() : -1;
        if (fd < 0 || id.empty() || !mtd::validTerminalName(name)) {
            return;
        }
        calls_.push_back(std::make_unique<mobile::ControlCall>(
            fd, mtd::SetName{id, name}, [this](std::optional<mtd::ControlReply>, const mtd::ControlWelcome &) {
                refreshList({}, false);
            }));
    }

    void lostConnection(const std::string &why) {
        streamClosedAt_ = 0;
        dropTerminal(); // Keeps the offset: only what was missed comes after connecting again.
        files_.reset();
        calls_.clear();
        ssh_.reset();
        ++attempts_;
        const int seconds = std::min(30, 1 << std::min(attempts_, 5));
        retryAt_ = SDL_GetTicks64() + Uint64(attempts_ == 1 ? 0 : seconds * 1000);
        state_ = State::Waiting;
        screen_->print("\x1b[0m\x1b[?1049l\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\r\n");
        say(why);
        say(attempts_ == 1 ? "Connecting again ..."
                           : "Connecting again in " + std::to_string(seconds) + " s (Enter: now, Escape: stop).");
    }

    // The last `count` lines with text on the screen, each ending in a line break.
    std::string lastLines(int count) const {
        const auto &model = screen_->model();
        std::vector<std::string> lines;
        for (std::size_t y = model.rows(); y-- > 0 && int(lines.size()) < count;) {
            std::string line;
            for (std::size_t x = 0; x < model.columns(); ++x) {
                const char32_t c = model.cell(x, y).codePoint;
                line += c >= 0x20 && c < 0x7f ? char(c) : ' ';
            }
            line.erase(line.find_last_not_of(' ') + 1);
            if (!line.empty()) {
                lines.insert(lines.begin(), line);
            }
        }
        std::string out;
        for (const auto &line : lines) {
            out += line + "\r\n";
        }
        return out;
    }


    // ---- Files to and from the computer (src/mobile/filesession.h) ----

    static std::string joinPath(const std::string &folder, const std::string &relative) {
        return folder == "/" ? "/" + relative : folder + "/" + relative;
    }
    static std::string baseName(const std::string &path) {
        return path.substr(path.rfind('/') + 1);
    }
    static std::string sizeText(std::uint64_t bytes) {
        const char *units[] = {"B", "kB", "MB", "GB", "TB"};
        double value = double(bytes);
        int unit = 0;
        while (value >= 1000 && unit < 4) {
            value /= 1000;
            ++unit;
        }
        char text[32];
        std::snprintf(text, sizeof text, unit == 0 || value >= 100 ? "%.0f %s" : "%.1f %s", value, units[unit]);
        return text;
    }

    // The session for files, opened when first needed (a control connection of its own).
    mobile::FileSession *files() {
        if (!files_ || files_->ended()) {
            files_.reset();
            const int fd = ssh_ && ssh_->connected() && tabs() ? ssh_->openStream() : -1;
            if (fd < 0) {
                note("Not connected to the computer's daemon");
                return nullptr;
            }
            files_ = std::make_unique<mobile::FileSession>(fd);
        }
        return files_.get();
    }

    // Lists `folder` (empty: where the shown terminal is) in the palette: files to fetch, or
    // (`sending`) folders to send the chosen file into.
    void filesAt(const std::string &folder, bool sending) {
        if (folder.empty()) {
            const int fd = ssh_ && ssh_->connected() && tabs() && !currentId_.empty() ? ssh_->openStream() : -1;
            if (fd < 0) {
                note("Not connected to the computer's daemon");
                return;
            }
            mtd::GetSessionDetails request;
            request.ids = {currentId_};
            calls_.push_back(std::make_unique<mobile::ControlCall>(
                fd, request, [this, sending](std::optional<mtd::ControlReply> reply, const mtd::ControlWelcome &) {
                    std::string cwd;
                    if (const auto *d = reply ? std::get_if<mtd::SessionDetails>(&*reply) : nullptr) {
                        if (!d->rows.empty()) {
                            cwd = d->rows.front().cwd;
                        }
                    }
                    if (cwd.empty() || cwd.front() != '/') {
                        note("The daemon did not say where this terminal is");
                        dropOutgoing();
                        return;
                    }
                    later([this, cwd, sending] { filesAt(cwd, sending); });
                }));
            return;
        }
        auto *session = files();
        if (!session) {
            dropOutgoing();
            return;
        }
        note("Listing " + folder + " ...");
        session->list(folder, [this, sending](std::optional<mobile::FileSession::Listing> listing, const std::string &error) {
            if (!listing) {
                note("Could not list: " + error);
                dropOutgoing();
                return;
            }
            showListing(std::move(*listing), sending);
        });
    }

    void showListing(mobile::FileSession::Listing listing, bool sending) {
        listedFolder_ = listing.folder;
        listedPaths_.clear();
        std::vector<mobile::Palette::Item> items;
        if (sending) {
            items.push_back({"Here: " + listing.folder, "send-to"});
        }
        if (listing.folder != "/") {
            items.push_back({".. (the folder above)", sending ? "send-up" : "fetch-up"});
        }
        for (const auto &e : listing.entries) {
            listedPaths_.push_back(e.path);
            if (e.folder) {
                items.push_back({e.path + "/", (sending ? "send-to:" : "fetch-dir:") + e.path});
            }
            else if (!sending) {
                items.push_back({e.path, "fetch-file:" + e.path, {}, {}, sizeText(e.size)});
            }
        }
        if (listing.truncated) {
            items.push_back({"(more files than listed: go into a folder)", "noop"});
        }
        std::string where = listing.folder;
        palette_.open(std::move(items), (sending ? "Send " + outgoingName_ + " into " : "Fetch from ") + where);
        paletteOpen_ = true;
        menuOpen_ = false;
        drawPalette();
    }

    // Progress, at most a few times a second, as a note.
    void progressNote(const std::string &what, std::uint64_t done, std::uint64_t total) {
        const auto now = SDL_GetTicks64();
        if (now - progressAt_ < 300 && done < total) {
            return;
        }
        progressAt_ = now;
        note(what + " " + sizeText(done) + (total > 0 ? " of " + sizeText(total) : std::string()) +
                      (total > 0 ? " (" + std::to_string(done * 100 / std::max<std::uint64_t>(total, 1)) + "%)" : std::string()));
    }

    // Fetches `path` into `fd` (a file this phone's user chose).
    void fetchInto(const std::string &path, int fd, const std::string &shownAs) {
        auto *session = files();
        if (!session) {
            ::close(fd);
            return;
        }
        const std::string name = baseName(path);
        session->download(
            path, fd, [this, name](std::uint64_t done, std::uint64_t total) { progressNote("Fetching " + name, done, total); },
            [this, name, shownAs](const std::string &error) {
                note(error.empty() ? "Fetched " + name + (shownAs.empty() ? std::string() : " to " + shownAs)
                                            : "Could not fetch " + name + ": " + error);
            });
    }

    // The file to send is chosen (fd and name): where on the computer?
    void outgoing(int fd, const std::string &name, std::uint64_t size) {
        dropOutgoing();
        outgoingFd_.reset(fd);
        outgoingName_ = name.empty() ? "file" : name;
        outgoingSize_ = size;
        filesAt({}, true);
    }
    void dropOutgoing() {
        outgoingFd_.reset();
    }

    // `name` in `folder`, as a path relative to the folder listed last (`folder` is that one or
    // one under it).
    std::string relativeToListed(const std::string &folder, const std::string &name) const {
        if (folder.size() <= listedFolder_.size()) {
            return name;
        }
        const std::size_t skip = listedFolder_.size() + (listedFolder_ == "/" ? 0 : 1);
        return folder.substr(skip) + "/" + name;
    }

    // Sends the chosen file into `folder`; one that is there already only after a yes.
    void sendInto(const std::string &folder, bool replace) {
        if (!outgoingFd_) {
            note("No file chosen to send");
            return;
        }
        const std::string relative = relativeToListed(folder, outgoingName_);
        if (!replace && std::find(listedPaths_.begin(), listedPaths_.end(), relative) != listedPaths_.end()) {
            replaceFolder_ = folder;
            palette_.ask({"Replace it", "send-replace", outgoingName_ + " is there already. Type yes to replace it:"});
            paletteOpen_ = true;
            drawPalette();
            return;
        }
        auto *session = files();
        if (!session) {
            dropOutgoing();
            return;
        }
        const std::string name = outgoingName_, target = joinPath(folder, name);
        session->upload(
            outgoingFd_.release(), outgoingSize_, target, replace,
            [this, name](std::uint64_t done, std::uint64_t total) { progressNote("Sending " + name, done, total); },
            [this, name, target](const std::string &error) {
                note(error.empty()      ? "Sent " + name + " to " + target
                              : error == "exists" ? name + " is there already; not replaced"
                                                  : "Could not send " + name + ": " + error);
            });
    }

    // While a connection is up (or being made again) the phone shows a notification and Android
    // lets the app go on in the background (MattermActivity.connection, ConnectionService):
    // forwarded ports stay open for the browser, and the terminal for coming back to. The
    // connection itself runs on SshLink's thread, which goes on while the window is away.
    void keepAlive() {
        std::string title, text;
        if ((state_ == State::Ssh || state_ == State::Waiting) && computer_ < computers_.size()) {
            const auto &c = computers_[computer_];
            const bool up = state_ == State::Ssh && ssh_ && ssh_->connected();
            title = (up ? "Connected to " : "Connecting to ") + c.name;
            text = c.forwards.empty() ? std::string("Tap to show the terminal")
                                      : "Ports: " + mobile::formatForwards(c.forwards);
        }
        const std::string now = title + "\n" + text;
        if (now == keptAlive_) {
            return;
        }
        keptAlive_ = now;
        if (smoking_) {
            std::cout << "kept alive: " << (title.empty() ? std::string("no") : title + "; " + text) << "\n";
        }
#ifdef __ANDROID__
        auto *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
        auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
        if (!env || !activity) {
            return;
        }
        jclass type = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(type, "connection", "(Ljava/lang/String;Ljava/lang/String;)V");
        jstring jtitle = title.empty() ? nullptr : env->NewStringUTF(title.c_str());
        jstring jtext = env->NewStringUTF(text.c_str());
        if (method) {
            env->CallVoidMethod(activity, method, jtitle, jtext);
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
        if (jtitle) {
            env->DeleteLocalRef(jtitle);
        }
        env->DeleteLocalRef(jtext);
        env->DeleteLocalRef(type);
        env->DeleteLocalRef(activity);
#endif
    }

#ifdef __ANDROID__
    // The system's file picker (MattermActivity.pickDocument): its answer comes back through
    // Java_..._nativeDocument into documents(), taken by takeDocuments() in tick().
    static void pickDocument(int purpose, const std::string &name) {
        auto *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
        auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
        if (!env || !activity) {
            return;
        }
        jclass type = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(type, "pickDocument", "(ILjava/lang/String;)V");
        jstring text = env->NewStringUTF(name.c_str());
        if (method) {
            env->CallVoidMethod(activity, method, jint(purpose), text);
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
        env->DeleteLocalRef(text);
        env->DeleteLocalRef(type);
        env->DeleteLocalRef(activity);
    }
#endif

    void pickToSend() {
#ifdef __ANDROID__
        pickDocument(kDocumentSend, {});
#else
        palette_.ask({"Send it", "send-path", "File to send (a path on this computer):"});
        paletteOpen_ = true;
        drawPalette();
#endif
    }
    // A path typed on a computer without the system's file picker.
    void sendLocalPath(const std::string &typed) {
        std::string path = typed;
        if (path.rfind("~/", 0) == 0 && std::getenv("HOME")) {
            path = std::getenv("HOME") + path.substr(1);
        }
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st {};
        if (fd < 0 || ::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
            if (fd >= 0) {
                ::close(fd);
            }
            note("Not a file here: " + typed);
            return;
        }
        outgoing(fd, baseName(path), std::uint64_t(st.st_size));
    }

    void pickToSave(const std::string &remote) {
#ifdef __ANDROID__
        pendingFetch_ = remote;
        pickDocument(kDocumentSave, baseName(remote));
#else
        // Without the picker: into the Downloads folder (or the app's data), never over a file.
        std::string folder = std::getenv("XDG_DOWNLOAD_DIR") ? std::getenv("XDG_DOWNLOAD_DIR")
                             : std::getenv("HOME")          ? std::string(std::getenv("HOME")) + "/Downloads"
                                                            : data_;
        std::error_code ignored;
        std::filesystem::create_directories(folder, ignored);
        const std::string name = baseName(remote);
        std::string target = folder + "/" + name;
        for (int i = 1; std::filesystem::exists(target) && i < 1000; ++i) {
            target = folder + "/" + std::to_string(i) + "-" + name;
        }
        const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd < 0) {
            note("Cannot write " + target);
            return;
        }
        fetchInto(remote, fd, target);
#endif
    }

    // What the picker answered (Android), on the GUI thread.
    void takeDocuments() {
        for (auto &d : documents().take()) {
            if (!d.fd) {
                if (!d.name.empty()) {
                    note("The file picker failed: " + d.name);
                }
                pendingFetch_.clear();
                continue;
            }
            if (d.purpose == kDocumentSave && !pendingFetch_.empty()) {
                fetchInto(pendingFetch_, d.fd.release(), d.name);
                pendingFetch_.clear();
            }
            else if (d.purpose == kDocumentSend) {
                struct stat st {};
                const std::uint64_t size = d.size >= 0 ? std::uint64_t(d.size)
                                           : ::fstat(d.fd.get(), &st) == 0 ? std::uint64_t(st.st_size)
                                                                            : 0;
                outgoing(d.fd.release(), d.name, size);
            }
            // Else unasked for: closed with d.
        }
    }

    // A short note over the terminal (the smoke test also prints it).
    void note(const std::string &text) {
        screen_->note(text);
        if (smoking_) {
            std::cout << "note: " << text << "\n";
        }
    }

    // A status line: on the screen (a program may soon draw over it) and kept for the menu's
    // Messages.
    void say(const std::string &text) {
        screen_->print("\x1b[2m" + text + "\x1b[0m\r\n");
        if (smoking_) {
            std::cout << "say: " << text << "\n";
        }
        // With the time since the connection began, for working out what waited on what.
        messages_.push_back(std::to_string(SDL_GetTicks64() - messagesBegan_) + " ms  " + text);
        if (messages_.size() > 100) {
            messages_.erase(messages_.begin());
        }
    }

    // A line typed as the answer to the connection's question; a password is not shown.
    void answerKeys(std::string_view bytes) {
        if (bytes == "\x1b" || bytes == "\x03") {
            asking_.reset();
            screen_->print("\r\n");
            ssh_->answer({});
            return;
        }
        for (const char c : bytes) {
            if (c == '\r' || c == '\n') {
                asking_.reset();
                screen_->print("\r\n");
                ssh_->answer(std::exchange(typed_, {}));
                return;
            }
            if (c == '\x7f' || c == '\b') {
                if (!typed_.empty()) {
                    do {
                        typed_.pop_back();
                    } while (!typed_.empty() && (static_cast<unsigned char>(typed_.back()) & 0xc0) == 0x80);
                    if (!asking_->secret) {
                        screen_->print("\b \b");
                    }
                }
            }
            else if (static_cast<unsigned char>(c) >= 0x20 && typed_.size() < 1024) {
                typed_ += c;
                if (!asking_->secret) {
                    screen_->print(std::string(1, c));
                }
            }
        }
    }

    std::string data_, bundle_;
    TerminalScreen *screen_ = nullptr;
    std::vector<mobile::Computer> computers_;
    std::string publicKey_;
    State state_ = State::Menu;
    std::string keptAlive_ = "\n"; // keepAlive()'s last title and text (none).
    std::unique_ptr<ScriptedLink> menu_, demo_;
#ifdef MATTERM_MOBILE_LOCAL_SHELL
    std::unique_ptr<PtyLink> local_;
#endif
    mobile::Launcher *launcher_ = nullptr;
    std::unique_ptr<mobile::SshLink> ssh_;
    std::size_t computer_ = 0;
    std::optional<mobile::SshLink::Question> asking_;
    std::string typed_;
    std::vector<std::function<void()>> next_; // What callbacks decided, done in tick() (later()).
    void later(std::function<void()> step) {
        next_.push_back(std::move(step));
    }
    int attempts_ = 0;
    Uint64 retryAt_ = 0;
    bool wasConnected_ = false;
    std::optional<mobile::Computer::Mode> modeOverride_; // Instead of the computer's own, this time.
    std::vector<std::string> messages_; // The status lines of the latest connection.
    Uint64 messagesBegan_ = 0;
    // Tabs: the terminal shown, the questions out to the daemon, its terminals.
    std::unique_ptr<mobile::DaemonTerminal> terminal_;
    std::string currentId_;
    std::uint64_t resumeOffset_ = 0;
    std::uint64_t replayEnd_ = 0;
    std::string takenId_; // The terminal another window took: Enter takes it back.
    Uint64 streamClosedAt_ = 0; // When the shown terminal's stream ended (0: it did not).
    std::string streamWhy_;
    std::vector<std::unique_ptr<mobile::ControlCall>> calls_;
    std::vector<Entry> terminals_;
    // Files: the session, the folder listed in the palette, the file chosen to send.
    std::unique_ptr<mobile::FileSession> files_;
    std::string listedFolder_;
    std::vector<std::string> listedPaths_;
    posix::UniqueFd outgoingFd_;
    std::string outgoingName_;
    std::uint64_t outgoingSize_ = 0;
    std::string replaceFolder_;
    std::string pendingFetch_; // Waits for the picker to say where.
    bool smoking_ = false;
    std::string rememberedId_; // The terminal written into the resume file.
    std::string preferredId_; // The terminal to show first (the one shown when the app was ended).
    Uint64 progressAt_ = 0;
    // The side menu, drawn as a terminal of its own over the left of the screen.
    mobile::SideMenu sideMenu_;
    bool menuOpen_ = false;
    // The palette, drawn over the whole terminal.
    mobile::Palette palette_;
    bool paletteOpen_ = false;
    std::unique_ptr<TerminalModel> paletteModel_;
    std::unique_ptr<VtParser> paletteParser_;
    std::unique_ptr<TerminalModel> menuModel_;
    std::unique_ptr<VtParser> menuParser_;
};

} // namespace

int main(int argc, char **argv) {
    TerminalWindowConfig config;
    config.title = "matterm";
#ifdef __ANDROID__
    config.touchUi = true;
    config.fontSize = 12;
#endif
    std::string data, bundle;
    std::vector<MobileHost::Step> steps;
    bool resumeInSmoke = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage(std::cout, argv[0]);
            return 0;
        }
        else if (arg == "--data" && i + 1 < argc) {
            data = argv[++i];
        }
        else if (arg == "--bundle" && i + 1 < argc) {
            bundle = argv[++i];
        }
        else if (arg == "--touch") {
            config.touchUi = true;
        }
        else if (arg == "--size" && i + 1 < argc) {
            // WIDTHxHEIGHT: the window's size (pictures of the app as a phone shows it).
            if (std::sscanf(argv[++i], "%dx%d", &config.width, &config.height) != 2 || config.width < 100 ||
                config.height < 100) {
                std::cerr << "--size requires WIDTHxHEIGHT\n";
                return 1;
            }
        }
        else if (arg == "--smoke-test") {
            config.hidden = true;
        }
        else if (arg == "--resume") {
            resumeInSmoke = true; // Tests: connect again as after Android ended the app.
        }
        else if (arg == "--wait" && i + 1 < argc) {
            steps.push_back({MobileHost::Step::Kind::Wait, argv[++i]}); // Milliseconds.
        }
        else if (arg == "--palette" && i + 1 < argc) {
            steps.push_back({MobileHost::Step::Kind::Palette, argv[++i]});
        }
        else if (arg == "--menu" && i + 1 < argc) {
            steps.push_back({MobileHost::Step::Kind::Menu, argv[++i]});
        }
        else if ((arg == "--type" || arg == "--expect") && i + 1 < argc) {
            // Smoke-test steps; in --type, \r is Enter and \e Escape.
            std::string text = argv[++i];
            for (std::size_t at = 0; (at = text.find('\\', at)) != std::string::npos && at + 1 < text.size();) {
                const char c = text[at + 1];
                text.replace(at, 2, c == 'r' ? "\r" : c == 'e' ? "\x1b" : std::string(1, c));
                ++at;
            }
            steps.push_back({arg == "--type" ? MobileHost::Step::Kind::Type : MobileHost::Step::Kind::Expect, text});
        }
        else if (arg == "--font-size" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            if (std::from_chars(value.data(), end, config.fontSize).ptr != end || config.fontSize < 1 ||
                config.fontSize > 128) {
                std::cerr << "--font-size requires an integer from 1 to 128\n";
                return 1;
            }
        }
        else {
            usage(std::cerr, argv[0]);
            return 1;
        }
    }
    try {
        if (data.empty()) {
#ifdef __ANDROID__
            // The app's private storage: nothing else on the phone can read the key.
            const char *internal = SDL_AndroidGetInternalStoragePath();
            data = internal ? internal : ".";
#else
            std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("matterm", "mobile"), SDL_free);
            if (!pref) {
                throw std::runtime_error(SDL_GetError());
            }
            data = pref.get();
            while (!data.empty() && data.back() == '/') {
                data.pop_back();
            }
#endif
        }
#ifdef __ANDROID__
        if (bundle.empty()) {
            bundle = "daemon"; // In the APK's assets.
        }
#endif
        std::error_code ignored;
        std::filesystem::create_directories(data, ignored);
        config.font = applicationFontPath(nullptr);
        MobileHost host(data, bundle);
        host.steps = std::move(steps);
        host.resume = !config.hidden || resumeInSmoke; // A smoke test starts on the list, unless asked.
        return runTerminalWindow(config, host);
    }
    catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
#ifdef __ANDROID__
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "matterm", error.what(), nullptr);
#endif
        return 1;
    }
}

#ifdef __ANDROID__
// MattermActivity.nativeDocument: the file picker's answer (android/java/.../MattermActivity.java).
extern "C" JNIEXPORT void JNICALL Java_se_laserskold_matterm_MattermActivity_nativeDocument(
    JNIEnv *env, jclass, jint purpose, jint fd, jstring name, jlong size) {
    Document d;
    d.purpose = int(purpose);
    d.fd.reset(int(fd));
    d.size = (long long)size;
    if (name) {
        if (const char *text = env->GetStringUTFChars(name, nullptr)) {
            d.name = text;
            env->ReleaseStringUTFChars(name, text);
        }
    }
    documents().add(std::move(d));
}
#endif
