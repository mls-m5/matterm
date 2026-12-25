#pragma once

// Files to and from the computer, through the daemon's file messages (src/daemon/control.h,
// 1.3.8) on a control connection of its own: list a folder, fetch a file into a file descriptor,
// send one from a file descriptor. One operation at a time, in the order asked; a fetch or a send
// keeps several pieces on the way, so that a slow link is not waited on for every piece.
//
// Single-threaded like the channel under it: poll() from the frame loop; the callbacks run there.
// The descriptors given to download() and upload() become the session's and are closed when the
// operation ends (on Android they come from the system's file picker).

#include "control.h"
#include "unixchannel.h"
#include "version.h"

#include <cerrno>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace mobile {

class FileSession {
public:
    struct Listing {
        std::string folder; // As the daemon resolved it.
        std::vector<mtd::FileEntry> entries;
        bool truncated = false;
    };
    using Listed = std::function<void(std::optional<Listing>, const std::string &error)>;
    using Progress = std::function<void(std::uint64_t done, std::uint64_t total)>;
    // `error` is empty on success, "exists" when a file sent without overwrite was there.
    using Done = std::function<void(const std::string &error)>;

    // Pieces on the way at once.
    static constexpr int kWindow = 8;

    // `fd`: a connected stream to the daemon's socket (SshLink::openStream, or a Unix socket).
    explicit FileSession(int fd)
        : channel_(fd) {
        MessageChannel::Events events;
        events.opened = [this] {
            std::string bytes;
            mtd::encode(mtd::ControlRequest(mtd::ControlHello{}), bytes);
            channel_.send(bytes);
        };
        events.message = [this](std::string_view bytes) { message(bytes); };
        events.closed = [this](int) {
            closed_ = true;
            failAll(welcomed_ ? "the connection to the daemon ended" : "the daemon did not answer");
        };
        channel_.setEvents(std::move(events));
    }
    ~FileSession() {
        for (auto &op : ops_) {
            op.closeFd();
        }
    }
    FileSession(const FileSession &) = delete;
    FileSession &operator=(const FileSession &) = delete;

    void poll() {
        if (!closed_) {
            channel_.poll();
        }
        if (welcomed_) {
            pump();
        }
    }
    bool busy() const {
        return !ops_.empty();
    }
    bool ended() const {
        return closed_;
    }
    // The daemon's version, once it said it.
    const std::optional<mtd::Version> &version() const {
        return version_;
    }

    void list(std::string folder, Listed done) {
        Op op;
        op.kind = Op::Kind::List;
        op.path = std::move(folder);
        op.listed = std::move(done);
        add(std::move(op));
    }
    void download(std::string path, int out, Progress progress, Done done) {
        Op op;
        op.kind = Op::Kind::Download;
        op.path = std::move(path);
        op.fd = out;
        op.progress = std::move(progress);
        op.done = std::move(done);
        add(std::move(op));
    }
    void upload(int in, std::uint64_t size, std::string path, bool overwrite, Progress progress, Done done) {
        Op op;
        op.kind = Op::Kind::Upload;
        op.path = std::move(path);
        op.fd = in;
        op.total = size;
        op.overwrite = overwrite;
        op.progress = std::move(progress);
        op.done = std::move(done);
        add(std::move(op));
    }
    // Stops what is going on (its callback says "stopped"); a half-sent file stays as its
    // .matterm-part on the computer, a half-fetched one is whatever was written.
    void cancel() {
        failAll("stopped");
        channel_.close(1000);
        closed_ = true;
    }

private:
    struct Op {
        enum class Kind { List, Download, Upload } kind = Kind::List;
        std::string path;
        int fd = -1;
        bool overwrite = false;
        Listed listed;
        Progress progress;
        Done done;
        Listing listing;
        std::uint64_t total = 0;   // The file's size (download: from the daemon).
        std::uint64_t next = 0;    // Offset of the next piece to ask for / send.
        std::uint64_t written = 0; // Bytes confirmed (download: written to fd).
        int waiting = 0;           // Requests sent and not answered.
        bool started = false;      // An answer came (upload: the first piece was taken).
        bool sentFirst = false;    // Upload: the first piece is on its way.
        bool sourceDone = false;   // Upload: the end was read and sent.
        void closeFd() {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
        }
    };

    void add(Op op) {
        if (closed_) {
            fail(op, "the connection to the daemon ended");
            return;
        }
        ops_.push_back(std::move(op));
        if (welcomed_) {
            pump();
        }
    }

    bool send(const mtd::ControlRequest &request) {
        std::string bytes;
        return mtd::encode(request, bytes) && channel_.send(bytes);
    }

    // Sends what the first operation may send now.
    void pump() {
        if (ops_.empty() || closed_) {
            return;
        }
        Op &op = ops_.front();
        if (op.kind == Op::Kind::List) {
            if (!op.started) {
                op.started = true;
                op.waiting = 1;
                if (!send(mtd::ListFiles{op.path})) {
                    finish("cannot ask for " + op.path);
                }
            }
            return;
        }
        if (op.kind == Op::Kind::Download) {
            // The size is known after the first answer; until then one piece at a time.
            while (op.waiting < (op.started ? kWindow : 1) && (!op.started || op.next < op.total)) {
                if (!send(mtd::ReadFile{op.path, op.next, std::uint32_t(mtd::kMaxFileChunk)})) {
                    return finish("cannot ask for " + op.path);
                }
                op.next += mtd::kMaxFileChunk;
                ++op.waiting;
                if (!op.started) {
                    break;
                }
            }
            return;
        }
        // Upload.
        while (op.waiting < (op.started ? kWindow : 1) && !op.sourceDone) {
            std::string piece(mtd::kMaxFileChunk, '\0');
            std::size_t have = 0;
            while (have < piece.size()) {
                const auto n = ::read(op.fd, piece.data() + have, piece.size() - have);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n < 0) {
                    return finish("cannot read the file on this phone");
                }
                if (n == 0) {
                    op.sourceDone = true;
                    break;
                }
                have += std::size_t(n);
            }
            piece.resize(have);
            mtd::WriteFile w;
            w.path = op.path;
            w.offset = op.next;
            w.begin = !op.sentFirst;
            w.end = op.sourceDone;
            w.overwrite = op.overwrite;
            w.data = std::move(piece);
            if (!send(w)) {
                return finish("cannot send to the computer");
            }
            op.sentFirst = true;
            op.next += have;
            ++op.waiting;
        }
    }

    void message(std::string_view bytes) {
        const auto reply = mtd::decodeReply(bytes);
        if (!reply) {
            return failAll("the daemon said something this app does not understand");
        }
        if (!welcomed_) {
            const auto *welcome = std::get_if<mtd::ControlWelcome>(&*reply);
            if (!welcome) {
                return failAll("the daemon did not welcome this app");
            }
            welcomed_ = true;
            version_ = mtd::versionFromWelcome(welcome->build, welcome->version);
            if (version_->breaking != mtd::kControlBreaking || version_->additive < 8) {
                return failAll("the daemon on the computer is " + mtd::toString(*version_) +
                               "; files need 1.3.8 or newer (connect again: the app updates it)");
            }
            return pump();
        }
        if (ops_.empty()) {
            return;
        }
        Op &op = ops_.front();
        --op.waiting;
        if (const auto *error = std::get_if<mtd::ControlError>(&*reply)) {
            return finish(error->reason.empty() ? std::string("the daemon refused") : error->reason);
        }
        if (op.kind == Op::Kind::List) {
            const auto *list = std::get_if<mtd::FileList>(&*reply);
            if (!list) {
                return finish("an unexpected answer");
            }
            op.listing.folder = list->folder;
            op.listing.entries.insert(op.listing.entries.end(), list->entries.begin(), list->entries.end());
            op.listing.truncated = op.listing.truncated || list->truncated;
            if (list->more) {
                op.waiting = 1;
                return;
            }
            return finish({});
        }
        if (op.kind == Op::Kind::Download) {
            const auto *data = std::get_if<mtd::FileData>(&*reply);
            if (data && op.sourceDone) { // Asked past the end: only waited for.
                if (op.waiting == 0) {
                    return finish({});
                }
                return;
            }
            if (!data || data->offset != op.written) {
                return finish("an unexpected answer");
            }
            op.started = true;
            op.total = data->size;
            std::size_t at = 0;
            while (at < data->data.size()) {
                const auto n = ::write(op.fd, data->data.data() + at, data->data.size() - at);
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n <= 0) {
                    return finish("cannot write the file on this phone");
                }
                at += std::size_t(n);
            }
            op.written += data->data.size();
            if (op.progress) {
                op.progress(op.written, op.total);
            }
            if (data->data.empty() || op.written >= op.total) {
                if (op.written < op.total) {
                    return finish("the file got shorter while it was fetched");
                }
                // Answers still on their way (asked past the end) are dropped with the session's
                // order intact: wait for them.
                op.sourceDone = true;
                if (op.waiting == 0) {
                    return finish({});
                }
                return;
            }
            if (op.sourceDone && op.waiting == 0) {
                return finish({});
            }
            return pump();
        }
        const auto *written = std::get_if<mtd::FileWritten>(&*reply);
        if (!written) {
            return finish("an unexpected answer");
        }
        op.started = true;
        op.written = written->size;
        if (op.progress) {
            op.progress(op.written, std::max(op.total, op.written));
        }
        if (written->done) {
            return finish({});
        }
        pump();
    }

    // Ends the first operation and starts the next.
    void finish(const std::string &error) {
        if (ops_.empty()) {
            return;
        }
        Op op = std::move(ops_.front());
        ops_.pop_front();
        op.closeFd();
        // Answers to what it had already asked would be taken for the next one's: the rest
        // cannot go on this connection.
        const bool broken = !error.empty() && op.waiting > 0;
        if (op.kind == Op::Kind::List) {
            if (op.listed) {
                if (error.empty()) {
                    op.listed(std::move(op.listing), {});
                }
                else {
                    op.listed(std::nullopt, error);
                }
            }
        }
        else if (op.done) {
            op.done(error);
        }
        if (broken) {
            failAll("stopped after: " + error);
        }
        else if (!closed_) {
            pump();
        }
    }

    void fail(Op &op, const std::string &error) {
        op.closeFd();
        if (op.kind == Op::Kind::List) {
            if (op.listed) {
                op.listed(std::nullopt, error);
            }
        }
        else if (op.done) {
            op.done(error);
        }
    }
    void failAll(const std::string &error) {
        auto ops = std::move(ops_);
        ops_.clear();
        for (auto &op : ops) {
            fail(op, error);
        }
        closeQuietly();
    }
    void closeQuietly() {
        if (!closed_) {
            closed_ = true;
            channel_.close(1000);
        }
    }

    UnixSocketChannel channel_;
    std::deque<Op> ops_;
    bool welcomed_ = false;
    bool closed_ = false;
    std::optional<mtd::Version> version_;
};

} // namespace mobile
