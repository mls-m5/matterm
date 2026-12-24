#pragma once

// The parts of matterm --attach-tty / matmux that the rendered mode
// (attachtty.cpp) and the passthrough mode (passthroughrun.cpp) share: the host
// terminal of the rendered mode, a terminal of the daemon as a pane, and the
// daemon as a source of terminals.
#include "attachtty.h"
#include "clientsession.h"
#include "control.h"
#include "daemonclient.h"
#include "daemonlink.h"
#include "listmetadata.h"
#include "settingswatch.h"
#include "tty/posix/session.h"
#include "tty/posix/terminal.h"
#include "ttyattach.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>

namespace attachimpl {
using namespace frontend;
using namespace frontend::ttymode;

using namespace frontend;
using namespace frontend::ttymode;

inline std::int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline protocol::Time daemonClock() {
    return std::chrono::duration_cast<protocol::Time>(
        std::chrono::steady_clock::now().time_since_epoch());
}

// The terminal this runs in, through the shared tty layer (src/tty): raw mode,
// the alternate screen, the size, SIGWINCH and the way back on every exit. The
// mouse is asked for by this class itself, only while the program in the pane
// wants it (the layer's option is all or nothing).
class TtyHost final : public HostScreen {
public:
    TtyHost()
        : session_(sessionOptions()) {
        if (!session_.start()) {
            throw std::runtime_error("This needs a terminal: run it in "
                                     "a terminal (ssh -t from a phone)");
        }
        session_.screen().canvas().setWideChars(true);
    }
    ~TtyHost() override {
        restore();
    }
    TtyHost(const TtyHost &) = delete;
    TtyHost &operator=(const TtyHost &) = delete;

    void restore() {
        session_.stop();
    }
    ::tty::Screen &screen() override {
        return session_.screen();
    }
    void present() override {
        if (!session_.present()) {
            alive_ =
                false; // The terminal went away (ssh dropped): the loop ends.
        }
    }
    void setInputModes(const HostInputModes &modes) override {
        ::tty::ScreenOptions options;
        options.bracketedPaste = true;
        if (modes.mouse) {
            options.mouse =
                modes.mouseAnyMotion ? ::tty::ScreenOptions::Mouse::Any
                : modes.mouseMotion  ? ::tty::ScreenOptions::Mouse::Drag
                                     : ::tty::ScreenOptions::Mouse::Click;
        }
        // The layer undoes all of it on every way out, a crash included.
        if (!::tty::writeAll(1, session_.screen().setOptions(options))) {
            alive_ = false;
        }
    }
    ::tty::Session &session() {
        return session_;
    }
    bool alive() const {
        return alive_;
    }

private:
    static ::tty::SessionOptions sessionOptions() {
        ::tty::SessionOptions options;
        options.screen.bracketedPaste = true;
        return options;
    }
    ::tty::Session session_;
    bool alive_ = true;
};

// A terminal of the daemon, taken over through the same client path as the
// window's panes.
class DaemonPane final : public AttachedPane {
public:
    // `replayEnd`: how much the terminal had written when the list was read;
    // the replay is complete when that much has arrived (passthrough shows the
    // screen then).
    DaemonPane(std::string socket,
               std::string id,
               int columns,
               int rows,
               std::uint64_t replayEnd = 0,
               bool answerQueries = true)
        : socket_(std::move(socket))
        , id_(std::move(id))
        , replayEnd_(replayEnd)
        , view_(config(columns, rows, answerQueries)) {
        link_ = attachToDaemon(view_, socket_, id_, 0, daemonClock);
    }
    ~DaemonPane() override {
        view_.detach(); // Before the link goes: the terminal itself keeps
                        // running in the daemon.
    }
    bool connected() const {
        return link_ != nullptr;
    }
    TerminalView &view() override {
        return view_;
    }
    void tick() override {
        if (link_) {
            link_->tick();
        }
    }
    bool reattach() override {
        if (reattachKind(view_) == Reattach::None) {
            return false;
        }
        // Always the same terminal: a missing one is the user's decision, not a
        // new shell.
        const std::string id = link_ ? link_->knownId() : id_;
        const std::uint64_t offset =
            link_ && !id.empty() ? link_->receivedOffset() : 0;
        auto fresh = attachToDaemon(view_, socket_, id, offset, daemonClock);
        link_ = std::move(fresh);
        return link_ != nullptr;
    }
    bool replayDone() const override {
        return !link_ ||
               (link_->session().state() == ClientSession::State::Running &&
                link_->receivedOffset() >= replayEnd_);
    }
    void setTrafficObserver(
        std::function<void(bool, std::size_t)> observer) override {
        if (link_)
            link_->session().setTrafficObserver(std::move(observer));
    }
    void probeRoundTrip() override {
        if (link_) {
            link_->session().probeRoundTrip();
        }
    }
    std::optional<double> takeRoundTripMs() override {
        return link_ ? link_->session().takeRoundTripMs() : std::nullopt;
    }
    int pollFd() const override {
        return link_ ? link_->pollFd() : -1;
    }
    bool wantsWrite() const override {
        return link_ && link_->wantsWrite();
    }
    std::optional<std::int64_t> nextTickMs() const override {
        if (!link_) {
            return std::nullopt;
        }
        if (const auto due = link_->nextDeadline()) {
            return due->count();
        }
        return std::nullopt;
    }

private:
    static TerminalViewConfig config(int columns,
                                     int rows,
                                     bool answerQueries) {
        TerminalViewConfig c{std::size_t(columns), std::size_t(rows), 1000, {}};
        c.replacedNotice = "taken over by another client";
        c.answerQueries = answerQueries;
        return c;
    }
    std::string socket_;
    std::string id_;
    std::uint64_t replayEnd_ = 0;
    std::unique_ptr<DaemonLink>
        link_; // Declared before the view: the view lets go of it first.
    TerminalView view_;
};

class DaemonSource final : public SessionSource {
public:
    // `ownSession`: the terminal this program runs in (MATTERM_SESSION), marked
    // in the list. `cwd`: the folder a new terminal starts in (empty for a
    // daemon on another computer: its own folder).
    DaemonSource(std::string socket, std::string ownSession, std::string cwd)
        : socket_(std::move(socket))
        , own_(std::move(ownSession))
        , cwd_(std::move(cwd)) {}

    bool drawBatchingEnabled() const override {
        return settingsWatch_.settings().flag("drawBatching");
    }
    bool previewEnabled() const override {
        return previewEnabled_;
    }
    int previewPollMs() const override {
        return int(settings::SettingsWatcher::kPollMs);
    }
    bool pollPreviewSettings() override {
        settingsWatch_.poll();
        const bool enabled =
            settingsWatch_.settings().flag("terminalListPreview");
        const bool changed = enabled != previewEnabled_;
        previewEnabled_ = enabled;
        return changed;
    }

    std::vector<ListEntry> list(std::string &error) override {
        pollPreviewSettings();
        std::vector<ListEntry> entries;
        std::string why;
        mtd::ControlWelcome welcome;
        welcome.version = 0;
        const auto reply =
            askDaemon(socket_, mtd::ListSessions{}, why, 2000, &welcome);
        const auto *listed =
            reply ? std::get_if<mtd::SessionList>(&*reply) : nullptr;
        if (!listed) {
            error = daemonProblem(why);
            return entries;
        }
        ListMetadataTools tools;
        tools.nowMs = steadyMs;
        tools.ask = [&](const mtd::ControlRequest &request, int timeout) {
            std::string ignored;
            return askDaemon(socket_, request, ignored, timeout);
        };
        return readListMetadata(
            listed->sessions,
            mtd::versionFromWelcome(welcome.build, welcome.version),
            previewEnabled_,
            own_,
            tools);
    }

    std::unique_ptr<AttachedPane> open(const std::string &id,
                                       int columns,
                                       int rows,
                                       std::string &error) override {
        auto pane = std::make_unique<DaemonPane>(socket_, id, columns, rows);
        if (!pane->connected()) {
            error = "Cannot reach the daemon";
            return nullptr;
        }
        return pane;
    }

    // How much the terminal has written so far (0 when unknown): where its
    // replay ends.
    std::uint64_t outputEnd(const std::string &id) {
        std::string why;
        const auto reply = askDaemon(socket_, mtd::ListSessions{}, why, 1000);
        if (const auto *listed =
                reply ? std::get_if<mtd::SessionList>(&*reply) : nullptr) {
            for (const auto &entry : listed->sessions) {
                if (entry.id == id) {
                    return entry.outputEnd;
                }
            }
        }
        return 0;
    }
    const std::string &socket() const {
        return socket_;
    }

    // Ends the terminal in the daemon (frontend::endSession: EndSession,
    // control 1.3.4); an older daemon says so.
    bool end(const std::string &id, std::string &error) override {
        std::string why;
        if (endSession(socket_, id, why)) {
            return true;
        }
        error = why.empty() ? "The daemon could not end the terminal" : why;
        return false;
    }

    std::string create(const NewTerminal &what,
                       int columns,
                       int rows,
                       std::string &error) override {
        mtd::CreateTerminal request;
        request.cwd = cwd_;
        request.columns = std::uint16_t(std::clamp(columns, 1, 500));
        request.rows = std::uint16_t(std::clamp(rows, 1, 500));
        request.command = what.command;
        if (mtd::validTerminalName(what.name)) {
            request.name = what.name;
        }
        std::string why;
        const auto id = createTerminal(socket_, request, why);
        if (!id) {
            error = "The daemon could not start a terminal: " +
                    (why.empty() ? daemonProblem(why) : why);
            return {};
        }
        return *id;
    }

    bool rename(const std::string &id,
                const std::string &name,
                std::string &error) override {
        std::string why;
        const auto reply = askDaemon(socket_, mtd::SetName{id, name}, why, 2000);
        if (reply && std::holds_alternative<mtd::SessionList>(*reply))
            return true;
        if (const auto *refused =
                reply ? std::get_if<mtd::ControlError>(&*reply) : nullptr)
            error = refused->code == mtd::ControlErrorCode::UnknownSession
                        ? "That terminal is gone"
                        : "The daemon would not name it: " + refused->reason;
        else
            error = daemonProblem(why);
        return false;
    }

private:
    std::string daemonProblem(const std::string &why) const {
        if (why.find("No such file") != std::string::npos ||
            why.find("refused") != std::string::npos) {
            return "The daemon is not running (" + socket_ + ")";
        }
        return "Cannot ask the daemon: " + why;
    }
    std::string socket_;
    std::string own_;
    std::string cwd_;
    // This is the local client's file, also when socket_ is an SSH tunnel.
    settings::RealFileSystem settingsFs_;
    settings::SettingsWatcher settingsWatch_{
        settingsFs_,
        settings::settingsPath(std::getenv("XDG_CONFIG_HOME"),
                               std::getenv("HOME")),
        steadyMs};
    bool previewEnabled_ =
        settingsWatch_.settings().flag("terminalListPreview");
};

} // namespace attachimpl

// The passthrough mode (passthroughrun.cpp): matmux's default way to show a
// terminal.
// `startId`: a terminal to show at once (--last, --attach NAME) instead of the
// list; `startMessage`: a line under the list when it is shown first.
int runPassthroughMode(const DaemonOptions &daemon,
                       attachimpl::DaemonSource &source,
                       const std::string &own,
                       const std::string &startId = {},
                       const std::string &startTitle = {},
                       const std::string &startMessage = {});
