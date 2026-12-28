#include "daemon.h"
#include "../perflog.h"

#include "control.h"
#include "framing.h"
#include "files.h"
#include "handover.h"
#include "message.h"
#include "paneprobe.h"
#include "previewcache.h"
#include "procinfo.h"

#include <utility>

#include <boost/asio.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

extern char **environ;

namespace mtd {
namespace net = boost::asio;
using stream = net::local::stream_protocol;
using Clock = std::chrono::steady_clock;

namespace {
protocol::Time timeNow() {
    return std::chrono::duration_cast<protocol::Time>(Clock::now().time_since_epoch());
}

// The names of the daemon's own environment that a new terminal inherits (see below).
std::vector<std::string> inheritedEnvironment() {
    static const char *const dropped[] = {
        "SSH_TTY", "SSH_ORIGINAL_COMMAND", "WINDOWID", "DESKTOP_STARTUP_ID", "XDG_ACTIVATION_TOKEN",
        "TMUX", "TMUX_PANE", "STY", "VTE_VERSION", "GNOME_TERMINAL_SCREEN", "GNOME_TERMINAL_SERVICE",
        "KONSOLE_VERSION", "KONSOLE_DBUS_SERVICE", "KONSOLE_DBUS_SESSION", "KONSOLE_DBUS_WINDOW",
        "TERM_PROGRAM", "TERM_PROGRAM_VERSION", "TERMINAL_EMULATOR", "KITTY_WINDOW_ID", "KITTY_PID",
        "ALACRITTY_WINDOW_ID", "WEZTERM_PANE", "WT_SESSION", "MATTERM_SESSION", "SHLVL", "OLDPWD", "PWD", "_"};
    std::vector<std::string> names;
    for (char **entry = environ; entry && *entry; ++entry) {
        const std::string_view text = *entry;
        const std::string name(text.substr(0, text.find('=')));
        if (name.empty() || std::find(std::begin(dropped), std::end(dropped), name) != std::end(dropped)) {
            continue;
        }
        names.push_back(name);
    }
    return names;
}
constexpr std::size_t kMaxQueueBytes = 524288;
constexpr std::size_t kMaxQueueMessages = 1024;
} // namespace

DaemonConfig defaultConfig() {
    DaemonConfig c;
    const auto v = ownVersion();
    c.socketPath = versionedSocketPath(v.format, v.breaking, v.additive);
    c.registry.persistentSessions = true;
    c.registry.replayBufferBytes = 4u << 20;
    c.registry.replayTotalBytes = 256u << 20;
    c.registry.maxSessions = 64;
    c.registry.maxDetachedSessions = 64;
    c.registry.detachedTimeout = protocol::Time(0);
    c.registry.extraFeatures = protocol::featureDaemon;
    // The terminals get the daemon's whole environment, as a terminal window gives its own to its
    // shell: the desktop session's (D-Bus, XAUTHORITY, XDG_*, PipeWire, ...) is what graphical
    // and VR programs need. Left out: what only describes the program that started the daemon
    // (its terminal, its window, a startup token). The daemon runs as its owner, for its owner.
    c.process.environmentAllowList = inheritedEnvironment();
    const char *shell = std::getenv("SHELL");
    c.process.arguments = {shell && *shell ? shell : "/bin/sh"};
    return c;
}

struct Daemon::Impl : std::enable_shared_from_this<Impl> {
    class Connection;
    DaemonConfig config;
    net::io_context ioc;
    std::optional<stream::acceptor> acceptor;
    // Sockets of daemons this one took over (docs/tasks/daemon-handover.md):
    // they keep answering, and their lock files stay held so that nobody else
    // takes their names.
    struct Alias {
        std::unique_ptr<stream::acceptor> acceptor;
        std::string path;
        int lockFd = -1;
    };
    std::vector<Alias> aliases;
    std::size_t adopted = 0; // Terminals taken over at the start.
    std::vector<std::string> takeOverProblems; // From config.alsoTakeOverFrom.
    std::optional<net::steady_timer> pump;
    PreviewCache previews;
    std::optional<net::steady_timer> previewTimer;
    std::optional<protocol::Time> previewDue;
    std::optional<net::signal_set> signals;
    std::unique_ptr<server::SessionRegistry> registry;
    std::vector<std::weak_ptr<Connection>> connections;
    unsigned clients = 0;
    std::optional<perf::Writer> perfLog;
    perf::Second perfSecond;
    Clock::time_point perfSince{}, perfPumpAt{};
    double perfCpu = 0;
    std::uint64_t previousBlockedSessions = 0;
    bool measuring() const {
        return perfLog && perfLog->enabled();
    }
    void flushPerf(Clock::time_point now);
    int lockFd = -1;
    bool socketBound = false;
    bool stopping = false;
    bool shutdownPending = false; // A confirmed Shutdown was accepted: nothing new may start.
    std::atomic<ExitReason> exitReason{ExitReason::None};
    Clock::time_point started = Clock::now();
    std::optional<Clock::time_point> idleSince;
    Clock::time_point lastTerminalClient =
        Clock::now(); // A terminal client last left (or the start).

    explicit Impl(DaemonConfig c) : config(std::move(c)) {
        if (!config.allowedUid) config.allowedUid = geteuid();
    }
    ~Impl() {
        if (socketBound) ::unlink(config.socketPath.c_str());
        if (lockFd >= 0) ::close(lockFd);
        for (auto &a : aliases) {
            if (!handedOver) ::unlink(a.path.c_str());
            if (a.lockFd >= 0) ::close(a.lockFd);
        }
    }

    bool start(std::string &error);
    bool takeOver(const std::string &from, std::string &error);
    bool bindOwn(std::string &error);
    bool serve();
    void giveAway(const std::shared_ptr<Connection> &to);
    void accept(stream::acceptor &on);
    void schedulePump();
    void schedulePreviewExpiry();
    void finish(ExitReason why);
    bool handedOver = false; // Our sockets and programs belong to another daemon now.
    // A session stopped being shared: whoever the web server attached to it is dropped.
    void cutExposed(const std::string &id);
    std::uint32_t liveSessions() const { return std::uint32_t(registry->list().size()); }
};

class Daemon::Impl::Connection : public std::enable_shared_from_this<Connection> {
public:
    Connection(Impl &daemon, stream::socket socket)
        : d_(daemon), socket_(std::move(socket)), timer_(socket_.get_executor()) {}
    ~Connection() {
        if (counted_) --d_.clients;
    }
    void begin() {
        counted_ = true;
        ++d_.clients;
        d_.idleSince.reset();
        armHelloTimer();
        read();
    }

private:
    enum class Mode { Unknown, Exposed, Terminal, Control };

    void armHelloTimer() {
        timer_.expires_after(std::chrono::milliseconds(d_.config.helloTimeoutMs));
        timer_.async_wait([self = shared_from_this()](const boost::system::error_code &ec) {
            // Also an exposed connection that never follows up with its Hello or a list request.
            if (!ec && (self->mode_ == Mode::Unknown || (self->mode_ == Mode::Exposed && !self->attachment_)))
                self->kill();
        });
    }
    void read() {
        socket_.async_read_some(net::buffer(chunk_), [self = shared_from_this()](auto ec, std::size_t n) {
            if (ec) {
                self->disconnected();
                return;
            }
            bool ok = true;
            try {
                ok = self->decoder_.feed(std::string_view(self->chunk_.data(), n),
                                         [&](std::string_view frame) {
                                             if (!self->dead_ && !self->closing_) self->onFrame(frame);
                                         });
            }
            catch (const std::exception &) {
                ok = false;
            }
            if (!ok) {
                // Framing violated: not a client of ours. Fail the session if one is attached.
                if (self->attachment_) self->d_.registry->fail(*self->attachment_, timeNow());
                self->kill();
                return;
            }
            if (!self->dead_ && !self->closing_ && !self->handingOver_) self->read();
        });
    }
    void onFrame(std::string_view frame) {
        if (d_.measuring())
            d_.perfSecond.counters.in(frame.size() + 4);
        if (mode_ == Mode::Terminal) {
            d_.registry->onMessage(*attachment_, frame, timeNow());
            return;
        }
        if (mode_ == Mode::Control) {
            control(frame);
            return;
        }
        if (isControlType(std::uint8_t(frame[0]))) {
            const auto request = decodeRequest(frame);
            if (mode_ == Mode::Exposed) {
                // Only the shared list is on offer here.
                if (request && std::holds_alternative<ListSessions>(*request)) {
                    handle(ListSessions{});
                    return;
                }
                controlError(ControlErrorCode::BadMessage, "not available to an exposed connection");
                closeAfterFlush();
                return;
            }
            const bool exposed = request && std::holds_alternative<ExposedHello>(*request);
            if (!request || (!exposed && !std::holds_alternative<ControlHello>(*request))) {
                controlError(ControlErrorCode::BadMessage, "expected ControlHello");
                closeAfterFlush();
                return;
            }
            mode_ = exposed ? Mode::Exposed : Mode::Control;
            peerVersion_ = exposed ? std::get<ExposedHello>(*request).version : std::get<ControlHello>(*request).version;
            ControlWelcome w;
            w.version = d_.config.version.breaking;
            w.pid = std::uint32_t(getpid());
            w.features = protocol::featureDaemon;
            w.build = welcomeBuild(d_.config.build, d_.config.version);
            reply(w);
            return;
        }
        const auto decoded = protocol::decodeClient(frame);
        if (!decoded || !std::holds_alternative<protocol::Hello>(*decoded.message)) {
            protocolError(protocol::ErrorCode::BadMessage, "expected Hello");
            return;
        }
        const auto &hello = std::get<protocol::Hello>(*decoded.message);
        if (mode_ == Mode::Exposed && !isShared(hello.sessionId)) {
            // Unknown, private and gone look the same from outside.
            protocolError(protocol::ErrorCode::ResumeUnsupported, "session unavailable");
            return;
        }
        if (d_.shutdownPending) {
            protocolError(protocol::ErrorCode::ShuttingDown, "shutting down");
            return;
        }
        std::weak_ptr<Connection> weak = shared_from_this();
        server::SessionRegistry::Transport transport;
        transport.send = [weak](std::string data) {
            if (const auto s = weak.lock()) s->sendRaw(data);
        };
        transport.close = [weak](int) {
            if (const auto s = weak.lock()) s->closeAfterFlush();
        };
        exposedAttach_ = mode_ == Mode::Exposed;
        mode_ = Mode::Terminal; // Set first: attach may send Welcome or Error immediately.
        attachment_ = d_.registry->attach(hello, std::move(transport), timeNow());
        if (!attachment_) closeAfterFlush();
    }
    bool isShared(const std::string &id) const {
        if (id.empty()) return false; // An exposed connection cannot create sessions.
        for (const auto &i : d_.registry->list()) {
            if (i.id == id) return i.shared;
        }
        return false;
    }
    void control(std::string_view frame) {
        const auto request = decodeRequest(frame);
        if (!request) {
            controlError(ControlErrorCode::BadMessage, "bad control message");
            closeAfterFlush();
            return;
        }
        // A client of a newer breaking version than ours may ask what the
        // frozen part of the protocol allows (status, shutdown), nothing else:
        // it expects things we cannot do. An older one is served as before (the
        // client decides whether that is good enough).
        if (mode_ == Mode::Control &&
            peerVersion_ > d_.config.version.breaking &&
            !std::holds_alternative<GetStatus>(*request) &&
            !std::holds_alternative<Shutdown>(*request) &&
            !std::holds_alternative<HandOver>(*request)) {
            controlError(ControlErrorCode::BadMessage,
                         "incompatible control version: this daemon is " +
                             toString(d_.config.version) +
                             ", the client speaks breaking version " +
                             std::to_string(peerVersion_));
            closeAfterFlush();
            return;
        }
        std::visit([this](const auto &m) { handle(m); }, *request);
    }
    void handle(const ControlHello &) {
        controlError(ControlErrorCode::BadMessage, "duplicate ControlHello");
        closeAfterFlush();
    }
    void handle(const ExposedHello &) { handle(ControlHello{}); }
    void handle(const ListSessions &) {
        SessionList list;
        for (const auto &i : d_.registry->list()) {
            if (mode_ == Mode::Exposed && !i.shared) continue;
            if (list.sessions.size() >= kMaxListed) break;
            list.sessions.push_back({i.id, i.attached, i.shared, i.outputEnd, i.name});
        }
        reply(list);
    }
    void handle(const SetShared &m) {
        if (!d_.registry->setShared(m.id, m.shared)) {
            controlError(ControlErrorCode::UnknownSession, "no such session");
            return;
        }
        if (!m.shared) d_.cutExposed(m.id);
        handle(ListSessions{});
    }
    void handle(const SetName &m) {
        if (!d_.registry->setName(m.id, m.name)) {
            controlError(ControlErrorCode::UnknownSession, "no such session");
            return;
        }
        handle(ListSessions{});
    }
    void handle(const CreateSession &m) {
        if (d_.shutdownPending) {
            controlError(ControlErrorCode::Busy, "shutting down");
            return;
        }
        std::string cwd;
        struct stat st{};
        if (frontend::plainPath(m.cwd) && ::stat(m.cwd.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) cwd = m.cwd;
        const auto id = d_.registry->create(cwd, m.columns, m.rows, timeNow());
        if (!id) {
            controlError(ControlErrorCode::StartFailed, "cannot start a session");
            return;
        }
        reply(SessionCreated{*id});
    }
    void handle(const CreateTerminal &m) {
        if (mode_ != Mode::Control) {
            controlError(ControlErrorCode::BadMessage,
                         "not available to this connection");
            closeAfterFlush();
            return;
        }
        if (d_.shutdownPending) {
            controlError(ControlErrorCode::Busy, "shutting down");
            return;
        }
        std::string cwd;
        struct stat st {};
        if (frontend::plainPath(m.cwd) && ::stat(m.cwd.c_str(), &st) == 0 &&
            S_ISDIR(st.st_mode))
            cwd = m.cwd;
        const auto id = d_.registry->create(
            cwd, m.columns, m.rows, timeNow(), m.command, m.name);
        if (!id) {
            controlError(ControlErrorCode::StartFailed,
                         "cannot start the program");
            return;
        }
        reply(SessionCreated{*id});
    }
    void handle(const EndSession &m) {
        if (mode_ != Mode::Control) {
            controlError(ControlErrorCode::BadMessage,
                         "not available to this connection");
            closeAfterFlush();
            return;
        }
        if (!d_.registry->end(m.id, timeNow())) {
            controlError(ControlErrorCode::UnknownSession, "no such session");
            return;
        }
        d_.previews.erase(m.id);
        d_.schedulePreviewExpiry();
        reply(SessionEnded{m.id});
    }
    // Files (1.3.8): the socket owner's control connections only.
    bool filesAllowed() {
        if (mode_ == Mode::Control) {
            return true;
        }
        controlError(ControlErrorCode::NotControl, "not available to this connection");
        closeAfterFlush();
        return false;
    }
    void handle(const ListFiles &m) {
        if (!filesAllowed()) return;
        std::string error;
        const auto replies = listFiles(m.folder, error);
        if (replies.empty()) {
            controlError(ControlErrorCode::FileFailed, std::string(protocol::utf8Prefix(error, 250)));
            return;
        }
        for (const auto &r : replies) reply(r);
    }
    void handle(const ReadFile &m) {
        if (!filesAllowed()) return;
        std::visit([this](const auto &r) { reply(r); }, readFile(m));
    }
    void handle(const WriteFile &m) {
        if (!filesAllowed()) return;
        std::visit([this](const auto &r) { reply(r); }, writeFile(m, upload_));
    }
    void handle(const GetSessionDetails &m) {
        if (mode_ != Mode::Control || d_.config.version.format != 1 ||
            d_.config.version.breaking != 3 || d_.config.version.additive < 5) {
            controlError(
                ControlErrorCode::BadMessage,
                "session details require owner control protocol 1.3.5");
            closeAfterFlush();
            return;
        }
        SessionDetails details;
        // Off applies to ALL requested IDs, including a suffix which may not
        // fit this reply. It cannot refill/bypass the shared decoding budget.
        if (!m.includePreview)
            for (const auto &id : m.ids)
                d_.previews.erase(id);
        const auto now = timeNow();
        const frontend::LinuxProcSource source;
        try {
            for (const auto &id : m.ids) {
                const auto output = d_.registry->outputState(id);
                if (!output) {
                    d_.previews.erase(id);
                    ++details.processedCount;
                    continue;
                }
                SessionDetail row;
                row.id = id;
                row.name = output->info.name;
                if (const auto ids = d_.registry->processIds(id)) {
                    if (m.includePid && ids->shell > 0)
                        row.pid = std::uint32_t(ids->shell);
                    const auto state = frontend::probePane(
                        source, ids->shell, ids->foreground);
                    row.foregroundBusy = state.foregroundBusy;
                    if (protocol::validUtf8(state.cwd))
                        row.cwd = state.cwd;
                    if (std::all_of(state.command.begin(),
                                    state.command.end(),
                                    [](const auto &arg) {
                                        return protocol::validUtf8(arg);
                                    }))
                        row.command = state.command;
                }
                if (output->newestOutput) {
                    const auto then = *output->newestOutput;
                    row.outputAgeMs = now <= then
                                          ? 0
                                          : std::uint64_t(now.count()) -
                                                std::uint64_t(then.count());
                }
                if (m.includeUsedAge) {
                    const auto then = output->detachedAt;
                    row.usedAgeMs = output->info.attached || now <= then
                                        ? 0
                                        : std::uint64_t(now.count()) -
                                              std::uint64_t(then.count());
                }
                if (m.includePreview) {
                    row.preview = d_.previews.get(
                        id,
                        output->oldest,
                        output->info.outputEnd,
                        [&](std::uint64_t offset, std::size_t count) {
                            return d_.registry->readOutput(id, offset, count);
                        },
                        now,
                        true);
                }
                details.rows.push_back(std::move(row));
                ++details.processedCount;
                std::string encoded;
                if (!encode(ControlReply(details), encoded)) {
                    details.rows.pop_back();
                    --details.processedCount;
                    break; // This ID is not consumed; retain the 16-KiB frame
                           // cap.
                }
            }
            d_.schedulePreviewExpiry();
            reply(details);
        }
        catch (...) {
            // A failed allocation/transport must not leave fresh sensitive
            // fragments retained without an expiry timer.
            d_.previews.clear();
            d_.schedulePreviewExpiry();
            throw;
        }
    }
    void handle(const GetSessionInfo &m) {
        const auto ids = d_.registry->processIds(m.id);
        if (!ids) {
            controlError(ControlErrorCode::UnknownSession, "no such session");
            return;
        }
        const frontend::LinuxProcSource source;
        const auto state = frontend::probePane(source, ids->shell, ids->foreground);
        SessionInfo info;
        info.id = m.id;
        info.cwd = state.cwd;
        info.busy = state.busy;
        info.command = state.command;
        for (const auto &i : d_.registry->list()) {
            if (i.id == m.id) info.name = i.name;
        }
        reply(info);
    }
    void handle(const GetStatus &) {
        Status s;
        s.pid = std::uint32_t(getpid());
        for (const auto &i : d_.registry->list()) {
            ++s.sessions;
            if (i.attached) ++s.attached;
            if (i.shared) ++s.shared;
        }
        s.clients = d_.clients;
        s.uptimeMs = std::uint64_t(
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - d_.started).count());
        s.idleExitSeconds = d_.config.idleExitSeconds;
        reply(s);
    }
    void handle(const GetActivity &) {
        Activity a;
        for (const auto &i : d_.registry->list()) {
            if (i.attached)
                a.attachedNow = true;
        }
        if (!a.attachedNow) {
            a.secondsSinceClient =
                std::uint32_t(std::chrono::duration_cast<std::chrono::seconds>(
                                  Clock::now() - d_.lastTerminalClient)
                                  .count());
        }
        reply(a);
    }
    void handle(const Shutdown &m) {
        const auto live = d_.liveSessions();
        if (m.expectedSessions != live) {
            reply(ShutdownReply{false, live});
            return;
        }
        d_.shutdownPending = true; // The owner confirmed this many: no session may slip in unconfirmed.
        reply(ShutdownReply{true, live});
        // Let the reply reach the client, then end everything.
        onFlushed_ = [&daemon = d_] { daemon.finish(ExitReason::Shutdown); };
        flushIfIdle();
    }

    void handle(const HandOver &m) {
        if (mode_ != Mode::Control) {
            controlError(ControlErrorCode::BadMessage,
                         "not available to this connection");
            closeAfterFlush();
            return;
        }
        if (d_.shutdownPending || d_.stopping) {
            controlError(ControlErrorCode::Busy, "shutting down");
            return;
        }
        if (m.minVersion > handover::kVersion ||
            m.maxVersion < handover::kVersion) {
            controlError(ControlErrorCode::BadMessage,
                         "no common handover version (this daemon writes " +
                             std::to_string(handover::kVersion) + ")");
            closeAfterFlush();
            return;
        }
        // From here the connection carries records, written blocking once
        // the reply has gone out; nothing more is read from it by asio.
        handingOver_ = true;
        reply(HandOverReady{handover::kVersion});
        onFlushed_ = [self = shared_from_this()] {
            self->d_.giveAway(self);
        };
        flushIfIdle();
    }

    template <class M>
    void reply(const M &message) {
        std::string bytes;
        if (!encode(ControlReply(message), bytes, peerVersion_)) return kill();
        sendRaw(bytes);
    }
    void controlError(ControlErrorCode code, const std::string &reason) {
        reply(ControlError{code, reason});
    }
    void protocolError(protocol::ErrorCode code, const char *reason) {
        std::string bytes;
        protocol::encode(protocol::ServerMessage{protocol::Error{code, reason}}, bytes);
        sendRaw(bytes);
        closeAfterFlush();
    }

    // `payload` is one message as a WebSocket would carry it.
    void sendRaw(const std::string &payload) {
        if (dead_ || closing_) return;
        if (payload.size() > kMaxQueueBytes - queuedBytes_ || queue_.size() >= kMaxQueueMessages) {
            kill(); // The client does not read: same policy as the WebSocket server.
            return;
        }
        std::string framed;
        if (!encodeFrame(payload, framed)) return kill();
        if (d_.measuring())
            d_.perfSecond.counters.out(framed.size());
        queuedBytes_ += framed.size();
        queue_.push_back(std::move(framed));
        if (!writing_) write();
    }
    void write() {
        if (queue_.empty()) {
            writing_ = false;
            flushIfIdle();
            return;
        }
        writing_ = true;
        if (d_.measuring())
            writeStarted_ = Clock::now();
        net::async_write(socket_, net::buffer(queue_.front()), [self = shared_from_this()](auto ec, std::size_t) {
            if (ec) {
                self->disconnected();
                return;
            }
            if (self->d_.measuring() && self->writeStarted_) {
                self->d_.perfSecond.counters.backpressureMs +=
                    std::chrono::duration<double, std::milli>(
                        Clock::now() - *self->writeStarted_)
                        .count();
                self->writeStarted_.reset();
            }
            self->queuedBytes_ -= self->queue_.front().size();
            self->queue_.pop_front();
            self->write();
        });
    }
    void flushIfIdle() {
        if (writing_ || !queue_.empty()) return;
        if (auto f = std::move(onFlushed_)) {
            onFlushed_ = nullptr;
            f();
        }
        if (closing_) kill();
    }
    // The session this connection shows to the web server, if it is one.
    const std::string *exposedSession() const {
        return exposedAttach_ && attachment_ ? &attachment_->id : nullptr;
    }
    void cut(protocol::ErrorCode code, const char *reason) { protocolError(code, reason); }
    void closeAfterFlush() {
        if (dead_) return;
        closing_ = true;
        // A peer that stopped reading (a tunnel whose other end is gone) would
        // keep the queue, and this connection, forever: give it a moment.
        timer_.expires_after(std::chrono::seconds(5));
        timer_.async_wait([self = shared_from_this()](const boost::system::error_code &ec) {
            if (!ec) self->kill();
        });
        flushIfIdle();
    }
    void kill() {
        if (dead_) return;
        dead_ = true;
        boost::system::error_code ignored;
        socket_.shutdown(stream::socket::shutdown_both, ignored);
        socket_.close(ignored);
        timer_.cancel();
        detachSession();
    }
    void disconnected() {
        if (dead_) return;
        dead_ = true;
        boost::system::error_code ignored;
        socket_.close(ignored);
        timer_.cancel();
        detachSession();
    }
    void detachSession() {
        if (attachment_) {
            d_.lastTerminalClient = Clock::now();
            auto a = std::move(*attachment_);
            attachment_.reset();
            d_.registry->detach(a, timeNow());
        }
        if (counted_) {
            counted_ = false;
            --d_.clients;
        }
        if (d_.clients == 0 && !d_.idleSince) d_.idleSince = Clock::now();
    }

    Impl &d_;
    stream::socket socket_;
    net::steady_timer timer_;
    FrameDecoder decoder_;
    std::optional<Clock::time_point> writeStarted_;
    std::array<char, 8192> chunk_{};
    std::deque<std::string> queue_;
    std::size_t queuedBytes_ = 0;
    std::optional<server::SessionRegistry::Attachment> attachment_;
    std::function<void()> onFlushed_;
    Mode mode_ = Mode::Unknown;
    std::uint16_t peerVersion_ = 2; // What the client said in its hello; below 3 it gets no names.
    bool counted_ = false;
    // The file this connection is sending (WriteFile, 1.3.8): its staging file goes with the connection.
    std::unique_ptr<Upload> upload_;
    bool exposedAttach_ = false;
    bool handingOver_ = false; // After HandOverReady: records, not frames.
    bool writing_ = false;
    bool closing_ = false;
    bool dead_ = false;

    friend struct Daemon::Impl;
};

bool Daemon::Impl::start(std::string &error) {
    const auto &path = config.socketPath;
    sockaddr_un probe{};
    if (path.empty() || path.size() >= sizeof(probe.sun_path)) {
        error = "socket path empty or too long";
        return false;
    }
    const auto slash = path.rfind('/');
    const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash == 0 ? 1 : slash);
    if (config.privateDirectory) {
        if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
            error = "cannot create " + dir + ": " + std::strerror(errno);
            return false;
        }
        // lstat: a symlink here was planted by whoever could write the parent directory.
        struct stat st{};
        if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
            (st.st_mode & 077) != 0) {
            error = dir + " must be a real directory (not a symlink) owned by you with mode 0700";
            return false;
        }
    }
    registry = std::make_unique<server::SessionRegistry>(config.registry, config.process, protocol::SessionConfig{});
    if (!config.takeOverFrom.empty() && !takeOver(config.takeOverFrom, error)) {
        return false;
    }
    for (const auto &from : config.alsoTakeOverFrom) {
        std::string why;
        if (!takeOver(from, why)) {
            takeOverProblems.push_back(why);
        }
    }
    if (!socketBound && !bindOwn(error)) {
        return false;
    }
    return serve();
}

bool Daemon::Impl::bindOwn(std::string &error) {
    const auto &path = config.socketPath;
    // O_NOFOLLOW: a symlink planted as the lock file must not make us truncate its target.
    lockFd = ::open((path + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lockFd < 0) {
        error = std::string("cannot open lock file: ") + std::strerror(errno);
        return false;
    }
    struct stat lockStat{};
    if (::fstat(lockFd, &lockStat) != 0 || !S_ISREG(lockStat.st_mode) || lockStat.st_uid != geteuid()) {
        error = path + ".lock is not a regular file of yours";
        ::close(lockFd);
        lockFd = -1;
        return false;
    }
    if (::flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
        error = "another daemon already owns " + path;
        ::close(lockFd);
        lockFd = -1;
        return false;
    }
    const auto pid = std::to_string(getpid()) + "\n";
    if (::ftruncate(lockFd, 0) == 0) {
        [[maybe_unused]] const auto written = ::write(lockFd, pid.data(), pid.size());
    }
    // We hold the lock, so a socket of ours left here is stale. Anything else is not ours to remove.
    struct stat existing{};
    if (::lstat(path.c_str(), &existing) == 0) {
        if (!S_ISSOCK(existing.st_mode) || existing.st_uid != geteuid()) {
            error = path + " exists and is not a socket of yours";
            return false;
        }
        ::unlink(path.c_str());
    }
    struct UmaskGuard {
        mode_t old;
        UmaskGuard() : old(::umask(077)) {}
        ~UmaskGuard() { ::umask(old); }
        UmaskGuard(const UmaskGuard &) = delete;
        UmaskGuard &operator=(const UmaskGuard &) = delete;
    };
    try {
        {
            const UmaskGuard guard; // The socket is born 0600, never briefly wider.
            acceptor.emplace(ioc, stream::endpoint(path));
        }
        socketBound = true;
        [[maybe_unused]] const auto chmodResult = ::chmod(path.c_str(), 0600);
    }
    catch (const std::exception &e) {
        error = std::string("cannot listen on ") + path + ": " + e.what();
        return false;
    }
    return true;
}

bool Daemon::Impl::serve() {
    perfLog.emplace(config.perfLogPath, "daemon");
    if (!perfLog->error().empty())
        (void)std::fprintf(stderr,
                           "matterm-daemon: performance log: %s\n",
                           perfLog->error().c_str());
    if (measuring()) {
        perfSince = perfPumpAt = Clock::now();
        perfCpu = perf::processCpuMs();
    }
    pump.emplace(ioc);
    (void)::signal(SIGPIPE, SIG_IGN);
    signals.emplace(ioc, SIGINT, SIGTERM);
    signals->async_wait([this](const boost::system::error_code &ec, int) {
        if (!ec) finish(ExitReason::Stopped);
    });
    idleSince = Clock::now();
    accept(*acceptor);
    for (auto &a : aliases)
        accept(*a.acceptor);
    schedulePump();
    return true;
}

namespace {
using Deadline = handover::Deadline;
bool waitFd(int fd, short events, Deadline deadline) {
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0)
            return false;
        pollfd p{fd, events, 0};
        const int n = ::poll(&p, 1, int(std::min<long long>(left.count(), 60000)));
        if (n > 0)
            return true;
        if (n < 0 && errno != EINTR)
            return false;
    }
}
bool writeExact(int fd, std::string_view data, Deadline deadline) {
    while (!data.empty()) {
        if (!waitFd(fd, POLLOUT, deadline))
            return false;
        const auto n = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return false;
        }
        data.remove_prefix(std::size_t(n));
    }
    return true;
}
bool readExact(int fd, char *out, std::size_t size, Deadline deadline) {
    std::size_t got = 0;
    while (got < size) {
        if (!waitFd(fd, POLLIN, deadline))
            return false;
        const auto n = ::recv(fd, out + got, size - got, 0);
        if (n == 0)
            return false;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return false;
        }
        got += std::size_t(n);
    }
    return true;
}
bool sendRequest(int fd, const ControlRequest &m, Deadline deadline) {
    std::string payload, frame;
    return encode(m, payload) && encodeFrame(payload, frame) &&
           writeExact(fd, frame, deadline);
}
// Reads exactly one frame, never a byte of what follows (handover records).
std::optional<ControlReply> readReply(int fd, Deadline deadline) {
    unsigned char length[4];
    if (!readExact(fd, reinterpret_cast<char *>(length), 4, deadline))
        return std::nullopt;
    const std::size_t n = (std::size_t(length[0]) << 24) | (std::size_t(length[1]) << 16) |
                          (std::size_t(length[2]) << 8) | std::size_t(length[3]);
    if (n == 0 || n > kMaxFrame)
        return std::nullopt;
    std::string payload(n, '\0');
    if (!readExact(fd, payload.data(), n, deadline))
        return std::nullopt;
    return decodeReply(payload);
}
void writePid(int lockFd) {
    const auto pid = std::to_string(getpid()) + "\n";
    if (::ftruncate(lockFd, 0) == 0) {
        [[maybe_unused]] const auto written = ::pwrite(lockFd, pid.data(), pid.size(), 0);
    }
}
} // namespace

// The receiving side of a handover (docs/tasks/daemon-handover.md): before we
// listen, the daemon on `from` sends us its terminals and its
// sockets. Until we answer Taken nothing has changed for it; any failure here
// lets go of what we received (never signalling a program) and leaves the old
// daemon serving.
bool Daemon::Impl::takeOver(const std::string &from, std::string &error) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (from.size() >= sizeof address.sun_path) {
        error = "--take-over: socket path too long";
        return false;
    }
    std::memcpy(address.sun_path, from.data(), from.size());
    struct Socket {
        int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        ~Socket() {
            if (fd >= 0)
                ::close(fd);
        }
    } sock;
    if (sock.fd < 0 ||
        ::connect(sock.fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0) {
        error = "no daemon to take over on " + from;
        return false;
    }
    const int fd = sock.fd;
    if (!sendRequest(fd, ControlHello{kControlVersion}, deadline)) {
        error = "the daemon on " + from + " did not answer";
        return false;
    }
    const auto welcome = readReply(fd, deadline);
    if (!welcome || !std::holds_alternative<ControlWelcome>(*welcome)) {
        error = "the daemon on " + from + " did not answer";
        return false;
    }
    if (!sendRequest(fd, HandOver{handover::kVersion, handover::kVersion}, deadline)) {
        error = "the daemon on " + from + " went away";
        return false;
    }
    const auto ready = readReply(fd, deadline);
    if (!ready || !std::holds_alternative<HandOverReady>(*ready)) {
        const auto *e = ready ? std::get_if<ControlError>(&*ready) : nullptr;
        if (e && e->code == ControlErrorCode::BadMessage &&
            e->reason == "bad control message")
            error = "the daemon on " + from +
                    " is older than 1.3.6 and cannot hand its terminals over (stop it once with "
                    "matmux --daemon-stop)";
        else
            error = "the daemon on " + from + " did not hand over" +
                    (e ? ": " + e->reason : std::string());
        return false;
    }
    struct Inherited {
        std::string path;
        int listen = -1, lock = -1;
    };
    std::vector<Inherited> listeners;
    std::vector<std::pair<std::string, std::uint64_t>> adoptedIds;
    std::vector<std::string> ids;
    const auto giveBack = [&] {
        registry->releaseHandedOver(ids); // Our copies only; the old daemon keeps them.
        for (auto &l : listeners) {
            if (l.listen >= 0)
                ::close(l.listen);
            if (l.lock >= 0)
                ::close(l.lock);
        }
    };
    std::string why;
    for (bool ended = false; !ended;) {
        auto record = handover::receive(fd, deadline, why);
        if (!record) {
            giveBack();
            error = "the handover from " + from + " broke off" + (why.empty() ? "" : ": " + why);
            return false;
        }
        switch (handover::Type(record->type)) {
        case handover::Type::Listener: {
            const auto m = handover::decodeListener(record->payload);
            Inherited l{m ? m->socketPath : std::string(), record->fds.take(0), record->fds.take(1)};
            listeners.push_back(l);
            if (!m || l.listen < 0 || l.lock < 0) {
                giveBack();
                error = "the handover from " + from + " sent a bad socket";
                return false;
            }
            break;
        }
        case handover::Type::Terminal: {
            const auto m = handover::decodeTerminal(record->payload);
            const int master = record->fds.take(0);
            const int pidfd = record->fds.take(1);
            if (!m || master < 0 || m->pid == 0) {
                if (master >= 0)
                    ::close(master);
                if (pidfd >= 0)
                    ::close(pidfd);
                giveBack();
                error = "the handover from " + from + " sent a bad terminal";
                return false;
            }
            auto process = PtyProcess::adopt(master, int(m->pid), pidfd);
            if (!registry->adopt(m->id, m->name, m->shared, std::move(process), m->input,
                                 m->replayStart, timeNow())) {
                giveBack();
                error = "the handover from " + from + " sent a terminal that cannot be taken";
                return false;
            }
            ids.push_back(m->id);
            adoptedIds.emplace_back(m->id, m->ringEnd);
            break;
        }
        case handover::Type::Replay: {
            if (const auto m = handover::decodeReplay(record->payload))
                registry->appendReplay(m->id, m->offset, m->timestamp, m->bytes);
            break;
        }
        case handover::Type::End:
            ended = true;
            break;
        default:
            break; // Begin, and whatever a later version 1 adds.
        }
    }
    for (const auto &[id, end] : adoptedIds)
        registry->finishAdopt(id, end);
    if (!handover::send(fd, handover::Type::Taken, {}, {}, deadline, why)) {
        giveBack();
        error = "the handover from " + from + " broke off: " + why;
        return false;
    }
    for (auto &l : listeners) {
        writePid(l.lock);
        auto a = std::make_unique<stream::acceptor>(ioc);
        boost::system::error_code ec;
        a->assign(stream(), l.listen, ec);
        if (ec) {
            ::close(l.listen);
            ::close(l.lock);
            continue;
        }
        if (l.path == config.socketPath && !socketBound) {
            acceptor.emplace(std::move(*a));
            lockFd = l.lock;
            socketBound = true;
        }
        else {
            aliases.push_back({std::move(a), l.path, l.lock});
        }
    }
    // Wait until the old daemon has let go (it closes the connection as it exits).
    char byte;
    (void)readExact(fd, &byte, 1, std::chrono::steady_clock::now() + std::chrono::seconds(5));
    adopted += ids.size();
    return true;
}

// The giving side: called once HandOverReady has reached the asker. Blocks the
// loop while it sends (nothing is read from or written to the terminals
// meanwhile, so nothing can get lost between the two daemons).
void Daemon::Impl::giveAway(const std::shared_ptr<Connection> &to) {
    if (stopping || !acceptor)
        return to->kill();
    const int fd = to->socket_.native_handle();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    std::string why;
    auto sessions = registry->handOffs();
    std::vector<std::string> ids;
    bool ok = handover::send(fd, handover::Type::Begin,
                             handover::encode(handover::Begin{std::uint32_t(getpid()),
                                                              toString(config.version),
                                                              std::uint32_t(sessions.size())}),
                             {}, deadline, why);
    ok = ok && handover::send(fd, handover::Type::Listener,
                              handover::encode(handover::Listener{config.socketPath}),
                              {acceptor->native_handle(), lockFd}, deadline, why);
    for (auto &a : aliases)
        ok = ok && handover::send(fd, handover::Type::Listener,
                                  handover::encode(handover::Listener{a.path}),
                                  {a.acceptor->native_handle(), a.lockFd}, deadline, why);
    for (auto &session : sessions) {
        if (!ok)
            break;
        handover::Terminal t;
        t.id = session.id;
        t.name = session.name;
        t.shared = session.shared;
        t.pid = std::uint32_t(session.process.pid);
        t.ringEnd = session.ringEnd;
        t.replayStart = session.ringEnd;
        bool first = true;
        registry->forEachReplayChunk(session.id, [&](std::uint64_t offset, protocol::Time,
                                                    std::string_view) {
            if (first)
                t.replayStart = offset;
            first = false;
        });
        t.input = session.process.input;
        std::vector<int> fds{session.process.master};
        if (session.process.pidfd >= 0)
            fds.push_back(session.process.pidfd);
        ok = handover::send(fd, handover::Type::Terminal, handover::encode(t), fds, deadline, why);
        registry->forEachReplayChunk(
            session.id, [&](std::uint64_t offset, protocol::Time timestamp, std::string_view bytes) {
                while (ok && !bytes.empty()) {
                    const auto n = std::min(bytes.size(), handover::kMaxReplayData);
                    ok = handover::send(fd, handover::Type::Replay,
                                        handover::encode(handover::Replay{
                                            session.id, offset, timestamp, std::string(bytes.substr(0, n))}),
                                        {}, deadline, why);
                    offset += n;
                    bytes.remove_prefix(n);
                }
            });
        ids.push_back(session.id);
    }
    ok = ok && handover::send(fd, handover::Type::End, {}, {}, deadline, why);
    for (auto &session : sessions)
        if (session.process.pidfd >= 0)
            ::close(session.process.pidfd);
    if (ok) {
        const auto answer = handover::receive(fd, deadline, why);
        ok = answer && handover::Type(answer->type) == handover::Type::Taken;
    }
    if (!ok) {
        to->kill(); // Carry on as before: nothing was given away.
        return;
    }
    registry->releaseHandedOver(ids);
    handedOver = true;
    finish(ExitReason::HandedOver);
}

void Daemon::Impl::accept(stream::acceptor &on) {
    on.async_accept([this, &on](const boost::system::error_code &ec, stream::socket socket) {
        if (stopping) return;
        if (!ec) {
            ucred cred{};
            socklen_t len = sizeof cred;
            const bool trusted =
                ::getsockopt(socket.native_handle(), SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 &&
                cred.uid == *config.allowedUid;
            if (trusted && clients < config.maxClients) {
                auto c = std::make_shared<Connection>(*this, std::move(socket));
                connections.push_back(c);
                c->begin();
            }
            // Anyone else is closed without a word: the socket is not theirs to talk to.
            std::erase_if(connections, [](const auto &w) { return w.expired(); });
        }
        accept(on);
    });
}

void Daemon::Impl::schedulePreviewExpiry() {
    const auto next = previews.nextExpiry();
    if (!next || stopping) {
        previewDue.reset();
        if (previewTimer) {
            boost::system::error_code ignored;
            previewTimer->cancel(ignored);
            previewTimer.reset();
        }
        return;
    }
    if (next == previewDue)
        return;
    if (!previewTimer)
        previewTimer.emplace(ioc);
    previewDue = next;
    const auto maxTime = std::chrono::duration_cast<protocol::Time>(
        Clock::time_point::max().time_since_epoch());
    previewTimer->expires_at(
        *next >= maxTime
            ? Clock::time_point::max()
            : Clock::time_point(
                  std::chrono::duration_cast<Clock::duration>(*next)));
    previewTimer->async_wait([this](const boost::system::error_code &ec) {
        if (ec || stopping)
            return;
        previewDue.reset();
        previews.expire(timeNow());
        schedulePreviewExpiry();
    });
}

void Daemon::Impl::schedulePump() {
    // 10 ms while sessions exist (PTY output), slow when there is nothing to do.
    const bool busy = registry->size() > 0;
    pump->expires_after(std::chrono::milliseconds(busy ? 10 : 200));
    pump->async_wait([this](const boost::system::error_code &ec) {
        if (ec || stopping) return;
        const bool measure = measuring();
        const auto begin = measure ? Clock::now() : Clock::time_point{};
        server::SessionRegistry::TickMetrics metrics;
        try {
            registry->tick(timeNow(), measure ? &metrics : nullptr);
        }
        catch (const std::exception &) {
        }
        if (measure) {
            const auto end = Clock::now();
            perfSecond.pump.add(
                std::chrono::duration<double, std::milli>(end - begin).count());
            perfSecond.counters.ptyBytes += metrics.ptyBytes;
            perfSecond.counters.largestPtyRound =
                std::max(perfSecond.counters.largestPtyRound, metrics.ptyBytes);
            perfSecond.counters.windowBlockedSessionMs +=
                double(previousBlockedSessions) *
                std::chrono::duration<double, std::milli>(begin - perfPumpAt)
                    .count();
            perfSecond.counters.stalls += metrics.windowBlockedSessions;
            previousBlockedSessions = metrics.windowBlockedSessions;
            perfPumpAt = begin;
            if (end - perfSince >= std::chrono::seconds(1))
                flushPerf(end);
        }
        if (registry->size() == 0 && clients == 0) {
            if (!idleSince) idleSince = Clock::now();
            if (config.idleExitSeconds > 0 &&
                Clock::now() - *idleSince >= std::chrono::seconds(config.idleExitSeconds)) {
                finish(ExitReason::Idle);
                return;
            }
        }
        else {
            idleSince.reset();
        }
        schedulePump();
    });
}

void Daemon::Impl::flushPerf(Clock::time_point now) {
    if (!measuring())
        return;
    const double elapsed =
        std::chrono::duration<double>(now - perfSince).count();
    if (elapsed <= 0)
        return;
    perfSecond.counters.windowBlockedSessionMs +=
        double(previousBlockedSessions) *
        std::chrono::duration<double, std::milli>(now - perfPumpAt).count();
    perfPumpAt = now;
    // Split outstanding asynchronous writes at the reporting boundary; these
    // are socket-write pending durations, not proof of kernel backpressure.
    for (auto &weak : connections) {
        if (const auto c = weak.lock(); c && c->writeStarted_) {
            perfSecond.counters.backpressureMs +=
                std::chrono::duration<double, std::milli>(now -
                                                          *c->writeStarted_)
                    .count();
            c->writeStarted_ = now;
        }
    }
    const double cpu = perf::processCpuMs();
    perfSecond.cpuMs = std::max(0.0, cpu - perfCpu);
    perfSecond.sessions = registry->size();
    perfSecond.clients = clients;
    perfLog->add(perfSecond, elapsed);
    perfSecond = {};
    perfSince = now;
    perfCpu = cpu;
}

void Daemon::Impl::cutExposed(const std::string &id) {
    for (auto &w : connections) {
        if (const auto c = w.lock()) {
            const auto *s = c->exposedSession();
            if (s && *s == id) c->cut(protocol::ErrorCode::Replaced, "sharing stopped");
        }
    }
}

void Daemon::Impl::finish(ExitReason why) {
    if (stopping) return;
    stopping = true;
    previews.clear();
    schedulePreviewExpiry();
    if (measuring()) {
        flushPerf(Clock::now());
        perfLog->finish();
    }
    exitReason = why;
    boost::system::error_code ignored;
    acceptor->close(ignored);
    for (auto &a : aliases)
        a.acceptor->close(ignored);
    if (handedOver) {
        socketBound = false; // The names are the new daemon's: never unlink them.
    }
    else {
        for (auto &a : aliases)
            ::unlink(a.path.c_str());
    }
    if (socketBound) {
        ::unlink(config.socketPath.c_str()); // Before the lock goes, so a successor never loses its socket to us.
        socketBound = false;
    }
    pump->cancel();
    for (auto &w : connections) {
        if (const auto c = w.lock()) c->kill();
    }
    connections.clear();
    registry->closeAll(timeNow());
    // closeAll starts the termination; give the registry a few ticks to reap before stopping.
    for (int i = 0; i < 300 && registry->size() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        registry->tick(timeNow());
    }
    ioc.stop();
}

Daemon::Daemon(DaemonConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}
Daemon::~Daemon() = default;
bool Daemon::start(std::string &error) { return impl_->start(error); }
void Daemon::run() {
    impl_->ioc.run();
}
void Daemon::stop() {
    net::post(impl_->ioc, [this] { impl_->finish(ExitReason::Stopped); });
}
ExitReason Daemon::reason() const { return impl_->exitReason; }
std::size_t Daemon::takenOver() const { return impl_->adopted; }
const std::vector<std::string> &Daemon::takeOverProblems() const { return impl_->takeOverProblems; }

} // namespace mtd
