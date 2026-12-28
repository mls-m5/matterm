#include "sshlink.h"

#include "punycode.h"
#include "remotescript.h"
#include "control.h"
#include "version.h"

#include <libssh/callbacks.h>
#include <libssh/libssh.h>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace mobile {

namespace {

using Clock = std::chrono::steady_clock;

struct Event {
    enum class Kind { Output, Status, Question, Connected, DaemonReady, Exited, Closed };
    Kind kind = Kind::Output;
    std::string text;
    int code = 0;
    SshLink::Question question;
};

std::string keyLine(ssh_key key, const std::string &comment, std::string &error) {
    char *base64 = nullptr;
    if (ssh_pki_export_pubkey_base64(key, &base64) != SSH_OK || !base64) {
        error = "cannot read the public key";
        return {};
    }
    std::string line = std::string(ssh_key_type_to_char(ssh_key_type(key))) + " " + base64 +
                       (comment.empty() ? "" : " " + comment);
    ssh_string_free_char(base64);
    return line;
}

} // namespace

namespace {
// A line for Android's log (adb logcat -s matterm), or standard error with MATTERM_SSH_DEBUG set:
// the steps of a connection with their time, never answers or passwords.
std::mutex traceMutex;
std::deque<std::string> traceLines; // The latest, for the side menu's Messages.

void trace(const std::string &text) {
    static const auto begin = Clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count();
    {
        std::lock_guard<std::mutex> lock(traceMutex);
        traceLines.push_back(std::to_string(ms) + " ms  " + text);
        if (traceLines.size() > 200) {
            traceLines.pop_front();
        }
    }
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "matterm", "%lld ms: %s", static_cast<long long>(ms), text.c_str());
#else
    if (std::getenv("MATTERM_SSH_DEBUG")) {
        std::fprintf(stderr, "matterm %lld ms: %s\n", static_cast<long long>(ms), text.c_str());
    }
#endif
}

// libssh starts itself when loaded; this says whether that worked (its crypto seeded), so that a
// broken build says so instead of crashing at the first random number. Its warnings go to trace().
bool libsshReady(std::string &error) {
    static const int started = [] {
        ssh_set_log_callback([](int, const char *, const char *buffer, void *) { trace(std::string("libssh: ") + buffer); });
        ssh_set_log_level(SSH_LOG_WARN);
        return ssh_init();
    }();
    if (started != SSH_OK) {
        error = "libssh did not start (its crypto library could not be set up)";
        return false;
    }
    return true;
}
} // namespace

std::string recentTrace() {
    std::lock_guard<std::mutex> lock(traceMutex);
    std::string out;
    for (const auto &line : traceLines) {
        out += line + "\n";
    }
    return out;
}

std::string ensureIdentity(const std::string &identity, const std::string &comment, std::string &error) {
    if (!libsshReady(error)) {
        return {};
    }
    ssh_key key = nullptr;
    if (ssh_pki_import_privkey_file(identity.c_str(), nullptr, nullptr, nullptr, &key) != SSH_OK) {
        if (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) != SSH_OK) {
            error = "cannot make a key";
            return {};
        }
        // libssh writes the file as the umask allows (0644, readable by anyone): only the owner
        // may read a private key.
        const mode_t umaskBefore = ::umask(077);
        const int written = ssh_pki_export_privkey_file(key, nullptr, nullptr, nullptr, identity.c_str());
        ::umask(umaskBefore);
        if (written != SSH_OK || ::chmod(identity.c_str(), 0600) != 0) {
            ssh_key_free(key);
            error = "cannot write the key to " + identity;
            return {};
        }
    }
    auto line = keyLine(key, comment, error);
    ssh_key_free(key);
    return line;
}

std::string publicKeyOf(const std::string &file, const std::string &comment, std::string &error) {
    ssh_key key = nullptr;
    if (ssh_pki_import_privkey_file(file.c_str(), nullptr, nullptr, nullptr, &key) != SSH_OK) {
        error = "not a private key without a passphrase (remove one with ssh-keygen -p)";
        return {};
    }
    auto line = keyLine(key, comment, error);
    ssh_key_free(key);
    return line;
}

struct SshLink::Shared {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Event> events;
    std::string input;
    std::optional<std::pair<int, int>> size;
    std::optional<std::string> answer;
    std::vector<int> streams; // New connections to the daemon: the worker's ends of socket pairs.
    bool stop = false;
    bool probe = false;
    bool connected = false;
    bool lost = false;
    bool done = false;

    void push(Event event) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back(std::move(event));
    }
    void status(std::string text) {
        trace(text);
        push({Event::Kind::Status, std::move(text)});
    }
    // Asks on the GUI thread and waits for the answer (empty when the link closes meanwhile).
    std::string ask(SshLink::Question::Kind kind, std::string text, bool secret = false) {
        trace("asks: " + text);
        Event event{Event::Kind::Question};
        event.question = {kind, std::move(text), secret};
        std::unique_lock<std::mutex> lock(mutex);
        answer.reset();
        events.push_back(std::move(event));
        wake.wait(lock, [&] { return answer.has_value() || stop; });
        return stop ? std::string() : *std::exchange(answer, std::nullopt);
    }
    bool stopping() {
        std::lock_guard<std::mutex> lock(mutex);
        return stop;
    }
};

namespace {

// The connection's thread: everything that touches libssh.
class Worker {
public:
    Worker(std::shared_ptr<SshLink::Shared> shared, SshSetup setup, int columns, int rows)
        : s_(std::move(shared)), setup_(std::move(setup)), columns_(columns), rows_(rows) {}

    void run() {
        std::string reason;
        int code = 0;
        const bool exited = session(reason, code);
        for (auto &bridge : bridges_) {
            ::close(bridge.fd);
            ssh_channel_close(bridge.channel);
            ssh_channel_free(bridge.channel);
        }
        for (const auto &listener : listeners_) {
            ::close(listener.fd);
        }
        {
            std::lock_guard<std::mutex> lock(s_->mutex);
            for (const int fd : s_->streams) {
                ::close(fd);
            }
            s_->streams.clear();
        }
        if (channel_) {
            ssh_channel_close(channel_);
            ssh_channel_free(channel_);
        }
        if (session_) {
            ssh_disconnect(session_);
            ssh_free(session_);
        }
        if (jumpThread_.joinable()) {
            *jumpStop_ = true;
            jumpThread_.join();
        }
        if (key_) {
            ssh_key_free(key_);
        }
        trace(exited ? "ended: the program exited with " + std::to_string(code) : "ended: " + reason);
        std::lock_guard<std::mutex> lock(s_->mutex);
        s_->connected = false;
        s_->done = true;
        s_->wake.notify_all();
        if (exited) {
            s_->events.push_back({Event::Kind::Exited, {}, code});
        }
        else {
            s_->events.push_back({Event::Kind::Closed, reason});
        }
    }

private:
    std::string error() const {
        return session_ ? ssh_get_error(session_) : "no session";
    }

    // Returns true when the program ended (code set), false when the link closed (reason set).
    bool session(std::string &reason, int &code) {
        const auto &c = setup_.computer;
        if (!libsshReady(reason)) {
            return false;
        }
        session_ = ssh_new();
        if (!session_) {
            reason = "cannot start ssh";
            return false;
        }
        long timeout = 15;
        int port = c.port;
        bool no = false;
        const std::string unused = setup_.knownHosts + ".none";
        // A name with åäö as DNS takes it (xn--...); also what known_hosts keeps.
        const std::string host = frontend::asciiHost(c.host).value_or(c.host);
        ssh_options_set(session_, SSH_OPTIONS_HOST, host.c_str());
        ssh_options_set(session_, SSH_OPTIONS_PORT, &port);
        ssh_options_set(session_, SSH_OPTIONS_USER, c.user.c_str());
        ssh_options_set(session_, SSH_OPTIONS_TIMEOUT, &timeout);
        // MATTERM_SSH_DEBUG=1..4: libssh's own log on standard error (desktop debugging).
        if (const char *debug = std::getenv("MATTERM_SSH_DEBUG")) {
            int verbosity = std::atoi(debug);
            ssh_options_set(session_, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
        }
        ssh_options_set(session_, SSH_OPTIONS_PROCESS_CONFIG, &no); // Not ~/.ssh/config: the app's own.
        // Compression when the computer offers it (else none): terminal output, a replay above all,
        // shrinks several times; zlib costs microseconds per packet, so typing is not slowed. Through a
        // jump host this session's compression is the one that counts (the jump only passes it on).
        ssh_options_set(session_, SSH_OPTIONS_COMPRESSION, "yes");
        // libssh's own folder (~/.ssh by default; a phone has no such thing): the app's.
        const auto slash = setup_.identity.rfind('/');
        const std::string folder = slash == std::string::npos ? "." : setup_.identity.substr(0, slash);
        ssh_options_set(session_, SSH_OPTIONS_SSH_DIR, folder.c_str());
        ssh_options_set(session_, SSH_OPTIONS_KNOWNHOSTS, setup_.knownHosts.c_str());
        ssh_options_set(session_, SSH_OPTIONS_GLOBAL_KNOWNHOSTS, unused.c_str());
        // Through a jump host: a session there of our own, a direct-tcpip channel from it to the
        // computer, and this session speaking over that channel (a socket pair the jump's thread
        // copies). Not libssh's ProxyJump: its thread never passed the computer's answers back.
        if (!c.jump.empty() && !openJump(reason)) {
            return false;
        }

        s_->status("Connecting to " + c.destination() + (c.jump.empty() ? "" : " via " + c.jump) + " ...");
        if (ssh_connect(session_) != SSH_OK) {
            reason = "Cannot connect: " + error();
            return false;
        }
        trace("connected; checking the host key");
        if (!hostKey(session_, c.host)) {
            reason = hostKeyProblem_.empty() ? "The host key was not accepted." : hostKeyProblem_;
            return false;
        }
        if (!login(session_, c.destination(), reason)) {
            return false;
        }
        trace("logged in");
        if (!startForwards(reason)) {
            return false;
        }
        if (c.mode == Computer::Mode::Tabs) {
            // The daemon's protocol, through connections the GUI thread asks for (streams).
            std::string path, out, err;
            if (!findMatmux(path, reason)) {
                return false;
            }
            s_->status("Starting the daemon ...");
            const int status = run(viaSh(daemonSocketScript(path)), {}, out, &err);
            daemonSocket_ = std::string(lastLine(out));
            if (status == -2) {
                reason = "The computer stopped answering while the daemon started.";
                return false;
            }
            if (status != 0 || daemonSocket_.empty() || daemonSocket_.front() != '/') {
                reason = "Cannot start the daemon there: " + err + out;
                return false;
            }
            // What it did besides (old daemons' terminals gathered, empty ones stopped).
            for (std::size_t at = 0; at < err.size();) {
                const auto end = std::min(err.find('\n', at), err.size());
                const std::string_view line(err.data() + at, end - at);
                if (line.rfind("matterm-daemon: ", 0) == 0) {
                    s_->status("Daemon: " + std::string(line.substr(16)) + ".");
                }
                at = end + 1;
            }
            std::lock_guard<std::mutex> lock(s_->mutex);
            s_->connected = true;
            s_->events.push_back({Event::Kind::DaemonReady, daemonSocket_});
        }
        else {
            std::string command;
            if (c.mode == Computer::Mode::Matmux) {
                std::string path;
                if (!findMatmux(path, reason)) {
                    return false;
                }
                command = matmuxCommand(path);
            }
            if (!openTerminal(command, reason)) {
                return false;
            }
        }
        return loop(reason, code);
    }

    // The jump host: logged in to like the computer (its own host key, this phone's key or a
    // password), then a channel from it to the computer, joined to session_ by a socket pair.
    bool openJump(std::string &reason) {
        const auto &c = setup_.computer;
        std::string spec = frontend::asciiDestination(c.jump).value_or(c.jump), user = c.user;
        int port = 22;
        if (const auto at = spec.rfind('@'); at != std::string::npos) {
            user = spec.substr(0, at);
            spec = spec.substr(at + 1);
        }
        if (const auto colon = spec.rfind(':'); colon != std::string::npos && spec.find(':') == colon) {
            port = std::atoi(spec.c_str() + colon + 1);
            spec = spec.substr(0, colon);
        }
        if (spec.empty() || port < 1 || port > 65535) {
            reason = "bad jump host: " + c.jump;
            return false;
        }
        ssh_session jump = ssh_new();
        if (!jump) {
            reason = "cannot start ssh";
            return false;
        }
        long timeout = 15;
        bool no = false;
        const std::string unused = setup_.knownHosts + ".none";
        const auto slash = setup_.identity.rfind('/');
        const std::string folder = slash == std::string::npos ? "." : setup_.identity.substr(0, slash);
        ssh_options_set(jump, SSH_OPTIONS_HOST, spec.c_str());
        ssh_options_set(jump, SSH_OPTIONS_PORT, &port);
        ssh_options_set(jump, SSH_OPTIONS_USER, user.c_str());
        ssh_options_set(jump, SSH_OPTIONS_TIMEOUT, &timeout);
        ssh_options_set(jump, SSH_OPTIONS_PROCESS_CONFIG, &no);
        ssh_options_set(jump, SSH_OPTIONS_SSH_DIR, folder.c_str());
        ssh_options_set(jump, SSH_OPTIONS_KNOWNHOSTS, setup_.knownHosts.c_str());
        ssh_options_set(jump, SSH_OPTIONS_GLOBAL_KNOWNHOSTS, unused.c_str());
        const std::string who = user + "@" + spec + (port == 22 ? "" : ":" + std::to_string(port));
        const auto fail = [&](std::string why) {
            reason = std::move(why);
            ssh_disconnect(jump);
            ssh_free(jump);
            return false;
        };
        s_->status("Connecting to the jump host " + who + " ...");
        if (ssh_connect(jump) != SSH_OK) {
            return fail("Cannot connect to the jump host: " + std::string(ssh_get_error(jump)));
        }
        trace("jump host connected; checking its key");
        if (!hostKey(jump, "the jump host " + spec)) {
            return fail(hostKeyProblem_.empty() ? "The jump host's key was not accepted." : hostKeyProblem_);
        }
        if (!login(jump, who, reason)) {
            return fail("Jump host: " + reason);
        }
        ssh_channel channel = ssh_channel_new(jump);
        const std::string target = frontend::asciiHost(c.host).value_or(c.host);
        if (!channel || ssh_channel_open_forward(channel, target.c_str(), c.port, "127.0.0.1", 0) != SSH_OK) {
            if (channel) {
                ssh_channel_free(channel);
            }
            return fail("The jump host cannot reach " + c.host + ":" + std::to_string(c.port) + ": " +
                        ssh_get_error(jump));
        }
        trace("jump host logged in; channel to " + target + ":" + std::to_string(c.port) + " open");
        int pair[2];
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) {
            ssh_channel_free(channel);
            return fail("no socket pair");
        }
        ssh_options_set(session_, SSH_OPTIONS_FD, &pair[0]);
        // From here the jump session belongs to its thread alone.
        jumpThread_ = std::thread([jump, channel, fd = pair[1], stop = jumpStop_, shared = s_] {
            std::vector<Bridge> bridges;
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            bridges.push_back({fd, channel});
            std::string why;
            std::uint64_t sent = 0, received = 0;
            while (!*stop) {
                if (!ssh_is_connected(jump)) {
                    why = "the jump host's connection ended (" + std::string(ssh_get_error(jump)) + ")";
                    break;
                }
                const bool moved = pump(bridges, &why, &sent, &received);
                if (bridges.empty()) {
                    if (why.empty()) {
                        why = "both ends finished";
                    }
                    break;
                }
                if (!moved) {
                    pollfd waits[2] = {{ssh_get_fd(jump), POLLIN, 0},
                                       {fd, short(POLLIN | (bridges[0].toFd.empty() ? 0 : POLLOUT)), 0}};
                    ::poll(waits, 2, 15);
                }
            }
            for (const auto &b : bridges) { // Still open at the end: count them too.
                sent += b.sent;
                received += b.received;
            }
            const std::string end = "The tunnel through the jump host ended: " + (*stop ? std::string("closed") : why) +
                                    " (" + std::to_string(sent) + " bytes in, " + std::to_string(received) +
                                    " out).";
            trace(end);
            if (!*stop) {
                shared->status(end);
            }
            for (auto &b : bridges) { // Not finished: the computer's connection goes too.
                ::close(b.fd);
                ssh_channel_close(b.channel);
                ssh_channel_free(b.channel);
            }
            ssh_disconnect(jump);
            ssh_free(jump);
        });
        return true;
    }

    // L: a listening socket on the phone's 127.0.0.1; R: the computer listens (sshd's
    // GatewayPorts decides on which addresses) and offers each connection back.
    bool startForwards(std::string &reason) {
        for (const auto &f : setup_.computer.forwards) {
            if (f.remote) {
                int bound = 0;
                if (ssh_channel_listen_forward(session_, "localhost", f.listen, &bound) != SSH_OK) {
                    s_->status("The computer would not listen on port " + std::to_string(f.listen) + ": " + error());
                    continue;
                }
                s_->status("Forwarding the computer's port " + std::to_string(f.listen) + " to " + f.host + ":" +
                           std::to_string(f.port) + " here.");
                continue;
            }
            const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            const int one = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(std::uint16_t(f.listen));
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (fd < 0 || ::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) != 0 ||
                ::listen(fd, 8) != 0) {
                if (fd >= 0) {
                    ::close(fd);
                }
                s_->status("Port " + std::to_string(f.listen) + " here is taken: not forwarded.");
                continue;
            }
            listeners_.push_back({fd, f});
            s_->status("Forwarding port " + std::to_string(f.listen) + " here to " + f.host + ":" +
                       std::to_string(f.port) + " there.");
        }
        (void)reason;
        return true;
    }


    // Trust on first use: an unknown key is asked about, a changed one refused unless the person
    // types "yes" after a warning.
    bool hostKey(ssh_session session, const std::string &what) {
        ssh_key server = nullptr;
        if (ssh_get_server_publickey(session, &server) != SSH_OK) {
            hostKeyProblem_ = "No host key from " + what + ".";
            return false;
        }
        unsigned char *hash = nullptr;
        std::size_t length = 0;
        std::string fingerprint;
        if (ssh_get_publickey_hash(server, SSH_PUBLICKEY_HASH_SHA256, &hash, &length) == SSH_OK) {
            char *text = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, length);
            if (text) {
                fingerprint = text;
                ssh_string_free_char(text);
            }
            ssh_clean_pubkey_hash(&hash);
        }
        const std::string type = ssh_key_type_to_char(ssh_key_type(server));
        ssh_key_free(server);
        switch (ssh_session_is_known_server(session)) {
        case SSH_KNOWN_HOSTS_OK:
            return true;
        case SSH_KNOWN_HOSTS_CHANGED:
        case SSH_KNOWN_HOSTS_OTHER: {
            const auto reply = s_->ask(
                SshLink::Question::Kind::HostKeyChanged,
                "WARNING: the key of " + what + " has changed. Someone may be listening in between,\r\n"
                "or the computer was reinstalled. New key: " + type + " " + fingerprint +
                    "\r\nType yes to trust the new key, anything else to stop: ");
            if (reply != "yes") {
                hostKeyProblem_ = "Stopped: the host key of " + what + " has changed.";
                return false;
            }
            break;
        }
        case SSH_KNOWN_HOSTS_NOT_FOUND:
        case SSH_KNOWN_HOSTS_UNKNOWN: {
            const auto reply = s_->ask(SshLink::Question::Kind::HostKey,
                                       "First connection to " + what + ". Its key: " + type + " " +
                                           fingerprint + "\r\nTrust it? y/n: ");
            if (reply != "y" && reply != "yes") {
                hostKeyProblem_ = "The host key of " + what + " was not trusted.";
                return false;
            }
            break;
        }
        default:
            hostKeyProblem_ = "Cannot check the host key: " + std::string(ssh_get_error(session));
            return false;
        }
        if (ssh_session_update_known_hosts(session) != SSH_OK) {
            s_->status("(could not save the host key: " + std::string(ssh_get_error(session)) + ")");
        }
        return true;
    }

    bool loadKey() {
        if (key_) {
            return true;
        }
        return ssh_pki_import_privkey_file(setup_.identity.c_str(), nullptr, nullptr, nullptr, &key_) ==
               SSH_OK;
    }

    // Logs `s` in as `who`: this phone's key, else a password (then the key is offered).
    bool login(ssh_session s, const std::string &who, std::string &reason) {
        int rc = ssh_userauth_none(s, nullptr);
        if (rc == SSH_AUTH_SUCCESS) {
            return true;
        }
        const int methods = ssh_userauth_list(s, nullptr);
        if ((methods & SSH_AUTH_METHOD_PUBLICKEY) && loadKey()) {
            rc = ssh_userauth_publickey(s, nullptr, key_);
            if (rc == SSH_AUTH_SUCCESS) {
                return true;
            }
        }
        if (!(methods & (SSH_AUTH_METHOD_PASSWORD | SSH_AUTH_METHOD_INTERACTIVE))) {
            reason = "The computer did not take this phone's key, and does not take a password.\r\n"
                     "Put the key (k in the list) into ~/.ssh/authorized_keys there.";
            return false;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto password = s_->ask(SshLink::Question::Kind::Password,
                                          "Password for " + who + ": ", true);
            if (password.empty()) {
                reason = "Login cancelled.";
                return false;
            }
            rc = SSH_AUTH_DENIED;
            if (methods & SSH_AUTH_METHOD_PASSWORD) {
                rc = ssh_userauth_password(s, nullptr, password.c_str());
            }
            if (rc != SSH_AUTH_SUCCESS && (methods & SSH_AUTH_METHOD_INTERACTIVE)) {
                rc = interactive(s, password);
            }
            if (rc == SSH_AUTH_SUCCESS) {
                offerKey(s);
                return true;
            }
            if (rc == SSH_AUTH_ERROR) {
                reason = "Login failed: " + std::string(ssh_get_error(s));
                return false;
            }
            s_->status("Wrong password.");
        }
        reason = "Login failed.";
        return false;
    }

    // keyboard-interactive with one question (the usual "Password:"), answered with `password`.
    int interactive(ssh_session s, const std::string &password) {
        int rc = ssh_userauth_kbdint(s, nullptr, nullptr);
        for (int round = 0; rc == SSH_AUTH_INFO && round < 4; ++round) {
            const int prompts = ssh_userauth_kbdint_getnprompts(s);
            for (int i = 0; i < prompts; ++i) {
                ssh_userauth_kbdint_setanswer(s, unsigned(i), password.c_str());
            }
            rc = ssh_userauth_kbdint(s, nullptr, nullptr);
        }
        return rc;
    }

    void offerKey(ssh_session s) {
        std::string why;
        const auto line = ensureIdentity(setup_.identity, "matterm-phone", why);
        if (line.empty()) {
            return;
        }
        const auto reply = s_->ask(SshLink::Question::Kind::AuthorizeKey,
                                   "Log in with this phone's key from now on, without the password?\r\n"
                                   "(adds it to ~/.ssh/authorized_keys there) y/n: ");
        if (reply != "y" && reply != "yes") {
            return;
        }
        std::string out;
        if (run(s, viaSh(authorizeKeyScript(line)), {}, out) == 0 && out.find("authorized") != std::string::npos) {
            s_->status("The key is authorized.");
        }
        else {
            s_->status("Could not authorize the key: " + out);
        }
    }

    // Runs a command; its standard output in `out` (and its error output too, or in `err` when
    // given), `input` as its standard input. The exit status, or -1 when the command could not run.
    // A command that says nothing and does not end for `quiet` (else setup_.quiet) counts as lost
    // (-2, `silent_` set): a connection can die without a word (the phone woke on another network,
    // a jump host's connection with it), and a blocking read would then wait for good.
    int run(const std::string &command, const std::string &input, std::string &out, std::string *err = nullptr,
            std::optional<std::chrono::seconds> quiet = {}) {
        return run(session_, command, input, out, err, quiet);
    }
    int run(ssh_session s, const std::string &command, const std::string &input, std::string &out,
            std::string *err = nullptr, std::optional<std::chrono::seconds> wait = {}) {
        const auto quiet = wait.value_or(setup_.quiet);
        ssh_channel channel = ssh_channel_new(s);
        if (!channel) {
            return -1;
        }
        int status = -1;
        if (ssh_channel_open_session(channel) == SSH_OK && ssh_channel_request_exec(channel, command.c_str()) == SSH_OK) {
            std::size_t sent = 0;
            while (sent < input.size()) {
                const auto chunk = std::min<std::size_t>(input.size() - sent, 32768);
                const int n = ssh_channel_write(channel, input.data() + sent, uint32_t(chunk));
                if (n <= 0) {
                    break;
                }
                sent += std::size_t(n);
            }
            ssh_channel_send_eof(channel);
            char buffer[4096];
            auto heard = Clock::now();
            bool lost = false;
            // Both outputs as they come (one left unread could fill the window and stop the other).
            while (!lost && !ssh_channel_is_eof(channel) && !ssh_channel_is_closed(channel)) {
                bool any = false;
                for (int stream = 0; stream < 2; ++stream) {
                    std::string &to = stream == 1 && err ? *err : out;
                    const int n = ssh_channel_read_timeout(channel, buffer, sizeof buffer, stream, stream ? 0 : 250);
                    if (n == SSH_ERROR) {
                        lost = true;
                        break;
                    }
                    if (n > 0) {
                        any = true;
                        if (to.size() < 65536) {
                            to.append(buffer, std::size_t(n));
                        }
                    }
                }
                if (any) {
                    heard = Clock::now();
                }
                else if (Clock::now() - heard > quiet) {
                    lost = true;
                    silent_ = true;
                    {
                        std::lock_guard<std::mutex> lock(s_->mutex);
                        s_->lost = !s_->stop; // Connecting again may well work.
                    }
                    trace("no answer for " + std::to_string(quiet.count()) + " s to: " + command.substr(0, 60));
                }
            }
            for (int stream = 0; !lost && stream < 2; ++stream) { // What came with the end.
                std::string &to = stream == 1 && err ? *err : out;
                int n = 0;
                while ((n = ssh_channel_read_nonblocking(channel, buffer, sizeof buffer, stream)) > 0) {
                    if (to.size() < 65536) {
                        to.append(buffer, std::size_t(n));
                    }
                }
            }
            status = lost ? (silent_ ? -2 : -1) : exitStatus(channel);
        }
        ssh_channel_close(channel);
        ssh_channel_free(channel);
        return status;
    }

    static int exitStatus(ssh_channel channel) {
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0)
        uint32_t code = 0;
        char *signal = nullptr;
        int core = 0;
        if (ssh_channel_get_exit_state(channel, &code, &signal, &core) != SSH_OK) {
            return -1;
        }
        if (signal) {
            ssh_string_free_char(signal);
            return -1;
        }
        return int(code);
#else
        return ssh_channel_get_exit_status(channel);
#endif
    }

    bool findMatmux(std::string &path, std::string &reason) {
        std::string out;
        run(viaSh(probeScript()), {}, out);
        auto probe = parseProbe(out);
        if (!probe) {
            reason = "Cannot look for matmux on the computer: " + out;
            return false;
        }
        // A matmux is there: kept, unless its daemon is older than this app's (it would lack what
        // the app uses, such as files). The copy an app installed is updated by itself; one the
        // owner put there only after asking.
        mtd::Version mine;
        mine.format = mtd::kControlFormat;
        mine.breaking = mtd::kControlBreaking;
        mine.additive = mtd::kControlAdditive;
        const auto version = mtd::findVersionInText(probe->daemonVersion);
        const bool older = version && mtd::compatibility(mine, *version) == mtd::Compatibility::DaemonOlder;
        if (!probe->matmux.empty() && !older) {
            path = probe->matmux;
            return true;
        }
        const bool own = probe->ownDaemon;
        const std::string why = probe->matmux.empty()
                                    ? "There is no matmux on the computer."
                                    : "matterm on the computer is older (" + mtd::toString(*version) +
                                          ") than this app's (" + mtd::toString(mine) + ").";
        // Updating the app's own copy is not asked about: the app put it there.
        const auto ask = [&](const std::string &question) {
            if (!probe->matmux.empty() && own) {
                s_->status(why + " Updating it ...");
                return std::string("y");
            }
            return s_->ask(SshLink::Question::Kind::Install, question);
        };
        auto programs = bundleRuns(*probe) && setup_.bundle ? setup_.bundle() : std::vector<SshSetup::Program>{};
        if (programs.empty() && bundleRuns(*probe) && !setup_.release.empty()) {
            // No copy in the app: the computer fetches the release of this app's version.
            const std::string base = setup_.releaseBase.empty() ? std::string(releaseBase) : setup_.releaseBase;
            const auto reply = ask(why + " Download matmux and matterm-daemon " +
                                           setup_.release + "\r\nfrom matterm's releases there (" + base +
                                           "), checked by SHA256SUMS? y/n: ");
            if (reply != "y" && reply != "yes") {
                reason = "Not installed.";
                return false;
            }
            s_->status("Downloading on the computer ...");
            out.clear();
            if (run(viaSh(downloadScript(base, setup_.release)), {}, out, nullptr, std::chrono::seconds(300)) != 0 ||
                out.find("installed") == std::string::npos) {
                reason = "Downloading matmux failed there: " + out;
                return false;
            }
            out.clear();
            run(viaSh(probeScript()), {}, out);
            probe = parseProbe(out);
            if (!probe || probe->matmux.empty()) {
                reason = "matmux is still not there after downloading: " + out;
                return false;
            }
            path = probe->matmux;
            return true;
        }
        if (programs.empty() && !probe->matmux.empty()) {
            s_->status("This app carries no programs for " + probe->system + "; using " + probe->matmux + ".");
            path = probe->matmux;
            return true;
        }
        if (programs.empty()) {
            reason = "There is no matmux on the computer (" + probe->system +
                     "), and this app has none for it.\r\nInstall matterm there, or choose a plain shell.";
            return false;
        }
        std::size_t bytes = 0;
        for (const auto &p : programs) {
            bytes += p.data.size();
        }
        const auto reply = ask(why + " Install this app's matmux and matterm-daemon\r\n"
                                   "(" + std::to_string(bytes / 1000000 + 1) +
                                       " MB) into ~/.local/share/matterm/bin there? y/n: ");
        if (reply != "y" && reply != "yes") {
            reason = "Not installed.";
            return false;
        }
        for (const auto &p : programs) {
            if (!safeFileName(p.name) || !safeFileName(p.link)) {
                reason = "a bad file name in the app: " + p.name;
                return false;
            }
            s_->status("Copying " + p.name + " ...");
            out.clear();
            if (run(viaSh(installScript(p.name, p.link)), p.data, out) != 0 ||
                out.find("installed") == std::string::npos) {
                reason = "Installing " + p.name + " failed: " + out;
                return false;
            }
        }
        out.clear();
        run(viaSh(probeScript()), {}, out);
        probe = parseProbe(out);
        if (!probe || probe->matmux.empty()) {
            reason = "matmux is still not there after installing: " + out;
            return false;
        }
        path = probe->matmux;
        return true;
    }

    bool openTerminal(const std::string &command, std::string &reason) {
        channel_ = ssh_channel_new(session_);
        if (!channel_ || ssh_channel_open_session(channel_) != SSH_OK ||
            ssh_channel_request_pty_size(channel_, "xterm-256color", columns_, rows_) != SSH_OK) {
            reason = "Cannot open a terminal: " + error();
            return false;
        }
        const int rc = command.empty() ? ssh_channel_request_shell(channel_)
                                       : ssh_channel_request_exec(channel_, command.c_str());
        if (rc != SSH_OK) {
            reason = "Cannot start " + std::string(command.empty() ? "the shell" : "matmux") + ": " + error();
            return false;
        }
        std::lock_guard<std::mutex> lock(s_->mutex);
        s_->connected = true;
        s_->events.push_back({Event::Kind::Connected});
        return true;
    }

    // Is anybody there? A new channel is a request the computer must answer; a dead connection
    // gives no answer within the time.
    bool alive() {
        long shortWait = 4;
        long usual = 15;
        ssh_options_set(session_, SSH_OPTIONS_TIMEOUT, &shortWait);
        ssh_channel probe = ssh_channel_new(session_);
        const bool ok = probe && ssh_channel_open_session(probe) == SSH_OK;
        if (probe) {
            if (ok) {
                ssh_channel_close(probe);
            }
            ssh_channel_free(probe);
        }
        ssh_options_set(session_, SSH_OPTIONS_TIMEOUT, &usual);
        return ok;
    }

    // A local socket and an ssh channel, copied both ways until both ends are done.
    struct Bridge {
        int fd;
        ssh_channel channel;
        std::string toFd; // From the channel, not yet written.
        bool fdDone = false, channelDone = false;
        std::uint64_t sent = 0, received = 0; // To the channel, from it.
        std::string why;                      // Why it broke, when it did.
    };
    struct Listener {
        int fd;
        Forward forward;
    };

    void bridge(int fd, ssh_channel channel) {
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
        bridges_.push_back({fd, channel});
    }

    // New connections: to the daemon (asked for by the GUI thread), on a forwarded port here,
    // and from a port forwarded on the computer. True when something happened.
    bool acceptConnections(std::vector<int> streams) {
        bool any = !streams.empty();
        for (const int fd : streams) {
            ssh_channel channel = ssh_channel_new(session_);
            if (!channel || ssh_channel_open_forward_unix(channel, daemonSocket_.c_str(), "127.0.0.1", 0) != SSH_OK) {
                if (!streamProblemTold_) {
                    // Usually sshd: AllowStreamLocalForwarding (or DisableForwarding) in sshd_config.
                    streamProblemTold_ = true;
                    s_->status("The computer's sshd would not open a channel to the daemon's socket " +
                               daemonSocket_ + ": " + error());
                }
                if (channel) {
                    ssh_channel_free(channel);
                }
                ::close(fd); // The GUI side sees the connection end.
                continue;
            }
            bridge(fd, channel);
        }
        for (const auto &listener : listeners_) {
            sockaddr_in from{};
            socklen_t length = sizeof from;
            const int fd = ::accept4(listener.fd, reinterpret_cast<sockaddr *>(&from), &length, SOCK_CLOEXEC);
            if (fd < 0) {
                continue;
            }
            any = true;
            ssh_channel channel = ssh_channel_new(session_);
            if (!channel || ssh_channel_open_forward(channel, listener.forward.host.c_str(), listener.forward.port,
                                                     "127.0.0.1", ntohs(from.sin_port)) != SSH_OK) {
                if (channel) {
                    ssh_channel_free(channel);
                }
                ::close(fd);
                continue;
            }
            bridge(fd, channel);
        }
        int port = 0;
        while (ssh_channel accepted = ssh_channel_open_forward_port(session_, 0, &port, nullptr, nullptr)) {
            any = true;
            const Forward *to = nullptr;
            for (const auto &f : setup_.computer.forwards) {
                if (f.remote && f.listen == port) {
                    to = &f;
                }
            }
            const int fd = to ? connectHere(*to) : -1;
            if (fd < 0) {
                ssh_channel_close(accepted);
                ssh_channel_free(accepted);
                continue;
            }
            bridge(fd, accepted);
        }
        return any;
    }

    // A connection on this side for a remote forward (blocking, a few seconds at most).
    static int connectHere(const Forward &f) {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *found = nullptr;
        if (::getaddrinfo(f.host.c_str(), std::to_string(f.port).c_str(), &hints, &found) != 0) {
            return -1;
        }
        int fd = -1;
        for (auto *a = found; a && fd < 0; a = a->ai_next) {
            fd = ::socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
            if (fd >= 0 && ::connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
                ::close(fd);
                fd = -1;
            }
        }
        ::freeaddrinfo(found);
        return fd;
    }

    // Copies what can be copied without waiting; true when something moved. A bridge whose ends
    // are both done is closed.
    bool pumpBridges() {
        return pump(bridges_);
    }
    // `why`, `sent`, `received`: what happened to the bridges that went (the jump host's tunnel).
    static bool pump(std::vector<Bridge> &bridges_, std::string *why = nullptr, std::uint64_t *sent = nullptr,
                     std::uint64_t *received = nullptr) {
        bool any = false;
        char buffer[16384];
        for (std::size_t i = 0; i < bridges_.size();) {
            auto &b = bridges_[i];
            bool broken = false;
            // Socket -> channel, as much as the channel's window takes.
            const std::uint32_t window = ssh_channel_window_size(b.channel);
            if (!b.fdDone && window > 0) {
                const ssize_t n = ::read(b.fd, buffer, std::min<std::size_t>(sizeof buffer, window));
                if (n > 0) {
                    any = true;
                    const int written = ssh_channel_write(b.channel, buffer, std::uint32_t(n));
                    b.sent += std::uint64_t(std::max(written, 0));
                    if (written != int(n)) {
                        broken = true;
                        b.why = "writing to the channel failed (" + std::to_string(written) + ")";
                    }
                }
                else if (n == 0) {
                    b.fdDone = true;
                    ssh_channel_send_eof(b.channel);
                }
                else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    broken = true;
                    b.why = std::string("reading this side failed: ") + std::strerror(errno);
                }
            }
            // Channel -> socket.
            if (!broken && b.toFd.empty() && !b.channelDone) {
                const int n = ssh_channel_read_nonblocking(b.channel, buffer, sizeof buffer, 0);
                if (n > 0) {
                    any = true;
                    b.toFd.assign(buffer, std::size_t(n));
                    b.received += std::uint64_t(n);
                }
                else if (n == SSH_ERROR) {
                    broken = true;
                    b.why = "reading the channel failed";
                }
                else if (ssh_channel_is_eof(b.channel) || ssh_channel_is_closed(b.channel)) {
                    b.channelDone = true;
                    ::shutdown(b.fd, SHUT_WR);
                }
            }
            if (!broken && !b.toFd.empty()) {
                const ssize_t n = ::send(b.fd, b.toFd.data(), b.toFd.size(), MSG_NOSIGNAL);
                if (n > 0) {
                    b.toFd.erase(0, std::size_t(n));
                }
                else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    broken = true;
                    b.why = std::string("writing this side failed: ") + std::strerror(errno);
                }
            }
            if (broken || (b.fdDone && b.channelDone && b.toFd.empty())) {
                if (why) {
                    *why = !b.why.empty() ? b.why
                           : b.fdDone && b.channelDone ? "both ends finished"
                                                       : "";
                }
                if (sent) {
                    *sent += b.sent;
                    *received += b.received;
                }
                ::close(b.fd);
                ssh_channel_close(b.channel);
                ssh_channel_free(b.channel);
                bridges_.erase(bridges_.begin() + std::ptrdiff_t(i));
                any = true;
                continue;
            }
            ++i;
        }
        return any;
    }

    // Until the program ends, the link is closed or the connection is lost.
    bool loop(std::string &reason, int &code) {
        char buffer[16384];
        auto lastCheck = Clock::now();
        while (true) {
            std::string input;
            std::optional<std::pair<int, int>> size;
            std::vector<int> streams;
            bool probe = false;
            {
                std::lock_guard<std::mutex> lock(s_->mutex);
                if (s_->stop) {
                    reason = "closed";
                    return false;
                }
                input.swap(s_->input);
                streams.swap(s_->streams);
                size = std::exchange(s_->size, std::nullopt);
                probe = std::exchange(s_->probe, false);
            }
            bool active = acceptConnections(std::move(streams));
            if (channel_) {
                if (size) {
                    ssh_channel_change_pty_size(channel_, size->first, size->second);
                }
                std::size_t sent = 0;
                while (sent < input.size()) {
                    const int n =
                        ssh_channel_write(channel_, input.data() + sent, uint32_t(input.size() - sent));
                    if (n <= 0) {
                        return lost(reason);
                    }
                    sent += std::size_t(n);
                }
                const int n = ssh_channel_read_nonblocking(channel_, buffer, sizeof buffer, 0);
                if (n > 0) {
                    s_->push({Event::Kind::Output, std::string(buffer, std::size_t(n))});
                    active = true;
                }
                else if (n == SSH_ERROR) {
                    return lost(reason);
                }
                else if (ssh_channel_is_eof(channel_) || ssh_channel_is_closed(channel_)) {
                    code = exitStatus(channel_);
                    return true;
                }
            }
            const std::size_t bridgesBefore = bridges_.size();
            active = pumpBridges() || active;
            // A connection that died shows here first (a dead socket breaks the bridges, which are
            // not themselves a reason to stop).
            if (!ssh_is_connected(session_) || (ssh_get_status(session_) & (SSH_CLOSED | SSH_CLOSED_ERROR))) {
                return lost(reason);
            }
            if (bridges_.size() < bridgesBefore) {
                probe = true; // A stream ended: is the connection still there?
            }
            if (active && !probe) {
                lastCheck = Clock::now();
                continue;
            }
            // Quiet: a keepalive now and then, at once when asked (the phone woke).
            if (probe || Clock::now() - lastCheck > std::chrono::seconds(30)) {
                lastCheck = Clock::now();
                if (!alive()) {
                    return lost(reason);
                }
            }
            // Wait for the computer or a local socket, briefly (keys and resizes come by flag).
            std::vector<pollfd> waits;
            waits.push_back({ssh_get_fd(session_), POLLIN, 0});
            for (const auto &b : bridges_) {
                waits.push_back({b.fd, short((b.fdDone ? 0 : POLLIN) | (b.toFd.empty() ? 0 : POLLOUT)), 0});
            }
            for (const auto &l : listeners_) {
                waits.push_back({l.fd, POLLIN, 0});
            }
            ::poll(waits.data(), waits.size(), 15);
        }
    }

    bool lost(std::string &reason) {
        reason = "Connection lost: " + error();
        std::lock_guard<std::mutex> lock(s_->mutex);
        s_->lost = !s_->stop;
        return false;
    }

    std::shared_ptr<SshLink::Shared> s_;
    SshSetup setup_;
    int columns_, rows_;
    ssh_session session_ = nullptr;
    ssh_channel channel_ = nullptr;
    bool silent_ = false; // A command got no answer at all (run): the connection is taken as lost.
    ssh_key key_ = nullptr;
    std::string hostKeyProblem_;
    std::string daemonSocket_;
    bool streamProblemTold_ = false;
    std::vector<Bridge> bridges_;
    std::vector<Listener> listeners_;
    std::thread jumpThread_;
    std::shared_ptr<std::atomic<bool>> jumpStop_ = std::make_shared<std::atomic<bool>>(false);
};

} // namespace

SshLink::SshLink(SshSetup setup, int columns, int rows)
    : shared_(std::make_shared<Shared>()) {
    // The thread outlives this object if it is still connecting when the link goes (a connect
    // can take its whole timeout); it owns what it uses.
    std::thread([shared = shared_, setup = std::move(setup), columns, rows]() mutable {
        Worker(shared, std::move(setup), columns, rows).run();
    }).detach();
}

SshLink::~SshLink() {
    close();
    // Let the connection's thread end (it notices within a few milliseconds) so that it is not
    // still in libssh when the program ends. One still connecting may take its timeout: it is
    // left to finish alone.
    std::unique_lock<std::mutex> lock(shared_->mutex);
    shared_->wake.wait_for(lock, std::chrono::seconds(1), [this] { return shared_->done; });
}

void SshLink::setEvents(Events events) {
    events_ = std::move(events);
}

bool SshLink::sendInput(std::string_view bytes) {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (!shared_->connected || shared_->input.size() + bytes.size() > 1 << 20) {
        return false;
    }
    shared_->input.append(bytes);
    return true;
}

void SshLink::resize(int columns, int rows, int, int) {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->size = std::make_pair(columns, rows);
}

void SshLink::close() {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->stop = true;
    shared_->wake.notify_all();
}

void SshLink::answer(std::string reply) {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->answer = std::move(reply);
    shared_->wake.notify_all();
}

bool SshLink::connected() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->connected;
}

bool SshLink::lost() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->lost;
}

int SshLink::openStream() {
    int pair[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) {
        return -1;
    }
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (shared_->done || shared_->stop) {
        ::close(pair[0]);
        ::close(pair[1]);
        return -1;
    }
    shared_->streams.push_back(pair[1]);
    return pair[0];
}

void SshLink::probe() {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->probe = true;
}

bool SshLink::pending() const {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return !shared_->events.empty();
}

void SshLink::poll() {
    std::deque<Event> events;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        events.swap(shared_->events);
    }
    for (auto &event : events) {
        switch (event.kind) {
        case Event::Kind::Output:
            if (events_.output) {
                events_.output(event.text);
            }
            break;
        case Event::Kind::Status:
            if (onStatus) {
                onStatus(event.text);
            }
            break;
        case Event::Kind::Question:
            if (onQuestion) {
                onQuestion(event.question);
            }
            break;
        case Event::Kind::Connected:
            break;
        case Event::Kind::DaemonReady:
            if (onDaemon) {
                onDaemon(event.text);
            }
            break;
        case Event::Kind::Exited:
            if (events_.exited) {
                events_.exited(event.code, 0);
            }
            break;
        case Event::Kind::Closed:
            if (events_.closed) {
                events_.closed(event.text);
            }
            break;
        }
    }
}

} // namespace mobile
