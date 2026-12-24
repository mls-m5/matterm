#include "sshlink.h"

#include "remotescript.h"

#include <libssh/callbacks.h>
#include <libssh/libssh.h>

#include <sys/stat.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace mobile {

namespace {

using Clock = std::chrono::steady_clock;

struct Event {
    enum class Kind { Output, Status, Question, Connected, Exited, Closed };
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

std::string ensureIdentity(const std::string &identity, const std::string &comment, std::string &error) {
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

struct SshLink::Shared {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Event> events;
    std::string input;
    std::optional<std::pair<int, int>> size;
    std::optional<std::string> answer;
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
        push({Event::Kind::Status, std::move(text)});
    }
    // Asks on the GUI thread and waits for the answer (empty when the link closes meanwhile).
    std::string ask(SshLink::Question::Kind kind, std::string text, bool secret = false) {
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
        if (channel_) {
            ssh_channel_close(channel_);
            ssh_channel_free(channel_);
        }
        if (session_) {
            ssh_disconnect(session_);
            ssh_free(session_);
        }
        if (key_) {
            ssh_key_free(key_);
        }
        std::lock_guard<std::mutex> lock(s_->mutex);
        s_->connected = false;
        s_->done = true;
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
        session_ = ssh_new();
        if (!session_) {
            reason = "cannot start ssh";
            return false;
        }
        long timeout = 15;
        int port = c.port;
        bool no = false;
        const std::string unused = setup_.knownHosts + ".none";
        ssh_options_set(session_, SSH_OPTIONS_HOST, c.host.c_str());
        ssh_options_set(session_, SSH_OPTIONS_PORT, &port);
        ssh_options_set(session_, SSH_OPTIONS_USER, c.user.c_str());
        ssh_options_set(session_, SSH_OPTIONS_TIMEOUT, &timeout);
        ssh_options_set(session_, SSH_OPTIONS_PROCESS_CONFIG, &no); // Not ~/.ssh/config: the app's own.
        // libssh's own folder (~/.ssh by default; a phone has no such thing): the app's.
        const auto slash = setup_.identity.rfind('/');
        const std::string folder = slash == std::string::npos ? "." : setup_.identity.substr(0, slash);
        ssh_options_set(session_, SSH_OPTIONS_SSH_DIR, folder.c_str());
        ssh_options_set(session_, SSH_OPTIONS_KNOWNHOSTS, setup_.knownHosts.c_str());
        ssh_options_set(session_, SSH_OPTIONS_GLOBAL_KNOWNHOSTS, unused.c_str());
        if (!c.jump.empty()) {
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0)
            jump_.userdata = this;
            jump_.before_connection = [](ssh_session jump, void *self) {
                return static_cast<Worker *>(self)->jumpOptions(jump);
            };
            jump_.verify_knownhost = [](ssh_session jump, void *self) {
                return static_cast<Worker *>(self)->hostKey(jump, "the jump host") ? 0 : -1;
            };
            jump_.authenticate = [](ssh_session jump, void *self) {
                return static_cast<Worker *>(self)->jumpLogin(jump) ? 0 : -1;
            };
            if (ssh_options_set(session_, SSH_OPTIONS_PROXYJUMP, c.jump.c_str()) != SSH_OK ||
                ssh_options_set(session_, SSH_OPTIONS_PROXYJUMP_CB_LIST_APPEND, &jump_) != SSH_OK) {
                reason = "bad jump host: " + error();
                return false;
            }
#else
            reason = "this build's libssh cannot go through a jump host (0.11 can)";
            return false;
#endif
        }

        s_->status("Connecting to " + c.destination() + (c.jump.empty() ? "" : " via " + c.jump) + " ...");
        if (ssh_connect(session_) != SSH_OK) {
            reason = "Cannot connect: " + error();
            return false;
        }
        if (!hostKey(session_, c.host)) {
            reason = hostKeyProblem_.empty() ? "The host key was not accepted." : hostKeyProblem_;
            return false;
        }
        if (!login(reason)) {
            return false;
        }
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
        return loop(reason, code);
    }

#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0)
    int jumpOptions(ssh_session jump) {
        bool no = false;
        const std::string unused = setup_.knownHosts + ".none";
        ssh_options_set(jump, SSH_OPTIONS_PROCESS_CONFIG, &no);
        ssh_options_set(jump, SSH_OPTIONS_KNOWNHOSTS, setup_.knownHosts.c_str());
        ssh_options_set(jump, SSH_OPTIONS_GLOBAL_KNOWNHOSTS, unused.c_str());
        return 0;
    }
    bool jumpLogin(ssh_session jump) {
        // The jump host takes the same key (no password questions on the way).
        return loadKey() && ssh_userauth_publickey(jump, nullptr, key_) == SSH_AUTH_SUCCESS;
    }
#endif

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

    bool login(std::string &reason) {
        int rc = ssh_userauth_none(session_, nullptr);
        if (rc == SSH_AUTH_SUCCESS) {
            return true;
        }
        const int methods = ssh_userauth_list(session_, nullptr);
        if ((methods & SSH_AUTH_METHOD_PUBLICKEY) && loadKey()) {
            rc = ssh_userauth_publickey(session_, nullptr, key_);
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
                                          "Password for " + setup_.computer.destination() + ": ", true);
            if (password.empty()) {
                reason = "Login cancelled.";
                return false;
            }
            rc = SSH_AUTH_DENIED;
            if (methods & SSH_AUTH_METHOD_PASSWORD) {
                rc = ssh_userauth_password(session_, nullptr, password.c_str());
            }
            if (rc != SSH_AUTH_SUCCESS && (methods & SSH_AUTH_METHOD_INTERACTIVE)) {
                rc = interactive(password);
            }
            if (rc == SSH_AUTH_SUCCESS) {
                offerKey();
                return true;
            }
            if (rc == SSH_AUTH_ERROR) {
                reason = "Login failed: " + error();
                return false;
            }
            s_->status("Wrong password.");
        }
        reason = "Login failed.";
        return false;
    }

    // keyboard-interactive with one question (the usual "Password:"), answered with `password`.
    int interactive(const std::string &password) {
        int rc = ssh_userauth_kbdint(session_, nullptr, nullptr);
        for (int round = 0; rc == SSH_AUTH_INFO && round < 4; ++round) {
            const int prompts = ssh_userauth_kbdint_getnprompts(session_);
            for (int i = 0; i < prompts; ++i) {
                ssh_userauth_kbdint_setanswer(session_, unsigned(i), password.c_str());
            }
            rc = ssh_userauth_kbdint(session_, nullptr, nullptr);
        }
        return rc;
    }

    void offerKey() {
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
        if (run(viaSh(authorizeKeyScript(line)), {}, out) == 0 && out.find("authorized") != std::string::npos) {
            s_->status("The key is authorized.");
        }
        else {
            s_->status("Could not authorize the key: " + out);
        }
    }

    // Runs a command; its standard output (and error) in `out`, `input` as its standard input.
    // The exit status, or -1 when the command could not run.
    int run(const std::string &command, const std::string &input, std::string &out) {
        ssh_channel channel = ssh_channel_new(session_);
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
            for (int stream = 0; stream < 2; ++stream) {
                int n = 0;
                while ((n = ssh_channel_read(channel, buffer, sizeof buffer, stream)) > 0) {
                    if (out.size() < 65536) {
                        out.append(buffer, std::size_t(n));
                    }
                }
            }
            status = exitStatus(channel);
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
        if (!probe->matmux.empty()) {
            path = probe->matmux;
            return true;
        }
        auto programs = bundleRuns(*probe) && setup_.bundle ? setup_.bundle() : std::vector<SshSetup::Program>{};
        if (programs.empty()) {
            reason = "There is no matmux on the computer (" + probe->system +
                     "), and this app has none for it.\r\nInstall matterm there, or choose a plain shell.";
            return false;
        }
        std::size_t bytes = 0;
        for (const auto &p : programs) {
            bytes += p.data.size();
        }
        const auto reply = s_->ask(SshLink::Question::Kind::Install,
                                   "There is no matmux on the computer. Install matmux and matterm-daemon\r\n"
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

    bool loop(std::string &reason, int &code) {
        char buffer[16384];
        auto lastCheck = Clock::now();
        while (true) {
            std::string input;
            std::optional<std::pair<int, int>> size;
            bool probe = false;
            {
                std::lock_guard<std::mutex> lock(s_->mutex);
                if (s_->stop) {
                    reason = "closed";
                    return false;
                }
                input.swap(s_->input);
                size = std::exchange(s_->size, std::nullopt);
                probe = std::exchange(s_->probe, false);
            }
            if (size) {
                ssh_channel_change_pty_size(channel_, size->first, size->second);
            }
            std::size_t sent = 0;
            while (sent < input.size()) {
                const int n = ssh_channel_write(channel_, input.data() + sent, uint32_t(input.size() - sent));
                if (n <= 0) {
                    return lost(reason);
                }
                sent += std::size_t(n);
            }
            const int n = ssh_channel_read_timeout(channel_, buffer, sizeof buffer, 0, 15);
            if (n > 0) {
                s_->push({Event::Kind::Output, std::string(buffer, std::size_t(n))});
                lastCheck = Clock::now();
                continue;
            }
            if (n == SSH_ERROR) {
                return lost(reason);
            }
            if (ssh_channel_is_eof(channel_) || ssh_channel_is_closed(channel_)) {
                code = exitStatus(channel_);
                return true;
            }
            // Quiet: a keepalive now and then, at once when asked (the phone woke).
            if (probe || Clock::now() - lastCheck > std::chrono::seconds(30)) {
                lastCheck = Clock::now();
                if (!alive()) {
                    return lost(reason);
                }
            }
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
    ssh_key key_ = nullptr;
    std::string hostKeyProblem_;
#if LIBSSH_VERSION_INT >= SSH_VERSION_INT(0, 11, 0)
    ssh_jump_callbacks_struct jump_{};
#endif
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
