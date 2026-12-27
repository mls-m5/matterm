#pragma once

// Control messages of the local daemon (docs/PROTOCOL.md "Local daemon"): a second family of
// message types next to the terminal protocol, used on a connection that starts with
// ControlHello instead of Hello. Client to daemon types are 0x40..0x4f, daemon to client 0xc0..0xcf,
// so a terminal-protocol decoder sees them as unknown types and an old peer never mistakes them.
// Pure codec: no I/O.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mtd {

// 2: CreateSession and GetSessionInfo (a version 1 daemon answers them with BadMessage).
// 3: SetName, and terminal names in the session list and the session info. The names come in
//    two new reply types that the daemon sends only to a client whose hello said version 3 or
//    more; older clients keep getting the old types, which decode to the same structs without
//    a name. An older daemon answers SetName with BadMessage.
constexpr std::uint16_t kControlVersion = 3;
// The same number under its new name (docs/tasks/daemon-versioning.md,
// version.h): the "breaking" part of format.breaking.additive. `additive`
// counts compatible extensions since breaking 3 began: 1 = the version scheme
// itself (the version in ControlWelcome::build).
constexpr std::uint16_t kControlFormat = 1;
constexpr std::uint16_t kControlBreaking = kControlVersion;
constexpr std::uint16_t kControlAdditive =
    9; // 2: activity; 3: create terminal; 4: end session; 5: bounded details;
       // 6: handover; 7: when a terminal was last used (details); 8: files;
       // 9: the program's pid (details).
constexpr std::size_t kMaxName = 64;
constexpr std::size_t kMaxListed = 256;
constexpr std::size_t kMaxPath = 4096;
constexpr std::size_t kMaxArguments = 32;
constexpr std::size_t kMaxArgument = 1024;
constexpr std::size_t kMaxDetailIds = 16;
constexpr std::size_t kMaxDetailCommand =
    4096; // Aggregate argv bytes incl. terminators.
constexpr std::size_t kMaxPreviewBytes = 1024;
constexpr std::size_t kMaxPreviewScalars = 256;
// Strict, single-line preview validation, shared with the frontend. No C0/C1
// or bidi controls; valid printable Unicode (including CJK) is retained.
bool validPreviewScalar(char32_t cp) noexcept;
bool validPreviewText(std::string_view text);

struct ControlHello { std::uint16_t version = kControlVersion; };
// First frame of a connection from the web server (`matterm-server --expose-local-sessions`).
// Such a connection sees and attaches to shared sessions only; it cannot create, end, mark or
// probe sessions, and it is cut when a session it uses stops being shared. Answered with
// ControlWelcome. Then it may send ListSessions (shared ones only) or a terminal Hello.
struct ExposedHello { std::uint16_t version = kControlVersion; };
struct ListSessions {};
struct SetShared { std::string id; bool shared = false; };
struct GetStatus {};
// How long ago a terminal client was last attached (for "stray daemon" lists).
// Additive in 1.3.2; an older daemon answers BadMessage.
struct GetActivity {};
// The owner confirmed ending `expectedSessions` sessions. Runs only when that is still the
// number of live sessions; otherwise the daemon answers with the real count and does nothing.
struct Shutdown { std::uint32_t expectedSessions = 0; };

// Starts a session in `cwd` (empty: the daemon's folder; a folder that does not exist is
// ignored) with an initial size. The command and environment are never the client's choice:
// the daemon runs the user's shell. Answered with SessionCreated; attach with Hello{id}.
struct CreateSession {
    std::string cwd;
    std::uint16_t columns = 80;
    std::uint16_t rows = 24;
};
// CreateSession for a client that has no window (matmux): also the
// command to run (empty: the user's shell) and a name. The environment is still
// never the client's choice; the daemon adds MATTERM_SESSION=<id>. Only the
// owner of the socket can ask (the same user can run any command anyway); a web
// connection cannot. Additive 1.3.3; an older daemon answers BadMessage.
struct CreateTerminal {
    std::string cwd;
    std::uint16_t columns = 80;
    std::uint16_t rows = 24;
    std::vector<std::string>
        command;      // At most 32 words; the first is the program.
    std::string name; // See SetName; empty: none.
};
// Ends a terminal's program the way closing a pane does (hang up, kill after a
// short grace) and removes the session; clients attached to it see the program
// end. Answered with SessionEnded (the program may still be leaving: the
// session is gone from the list when it has). Additive 1.3.4; an older daemon
// answers BadMessage. Only the owner of the socket; an exposed (web) connection
// cannot.
struct EndSession {
    std::string id;
};
// What a session runs, for saving and for the close question (read from /proc by the daemon).
struct GetSessionInfo { std::string id; };
// Additive 1.3.5, socket-owner control connections only. No attach/takeover.
// IDs are 32 lowercase hex chars, unique, 1..kMaxDetailIds per request.
struct GetSessionDetails {
    std::vector<std::string> ids;
    bool includePreview = false;
    // Additive 1.3.7: rows carry usedAgeMs. Sent only to a daemon of 1.3.7 or
    // later (an older one refuses the request), and a daemon sets the field
    // only when asked (an older client refuses rows that carry it).
    bool includeUsedAge = false;
    // Additive 1.3.9: rows carry the program's pid, the same way.
    bool includePid = false;
};
// Asks the daemon to hand its terminals over to the asking daemon
// (docs/tasks/daemon-handover.md): the handover versions the asker reads. Part
// of the frozen protocol like GetStatus and Shutdown: a daemon of any breaking
// version accepts it. Answered with HandOverReady, after which the connection
// carries handover records (handover.h), or a ControlError. Additive 1.3.6; an
// older daemon answers BadMessage and cannot hand over.
struct HandOver {
    std::uint16_t minVersion = 1;
    std::uint16_t maxVersion = 1;
};
// Additive 1.3.8: files, for fetching from and sending to the computer the daemon runs on (the
// phone app). One request type (0x4e) and one reply type (0xcd), each starting with an operation
// byte, so that the last free types stay free. Only a control connection of the socket's owner,
// who can read and write these files from a shell anyway; an exposed (web) connection cannot.
// Paths are absolute. Requests may be sent ahead without waiting (the replies come in order).
constexpr std::size_t kMaxFileChunk = 8192;   // Bytes of a file in one message.
constexpr std::size_t kMaxFilePath = 2048;    // So that a path and a chunk fit one frame.
constexpr std::size_t kMaxListedFiles = 10000; // Entries of a ListFiles, in all its replies,
constexpr std::size_t kMaxListedBytes = 262144; // and their encoded bytes (half a client's queue).
// The files and folders under `folder`, folders first and breadth first, without hidden folders
// (".git") and node_modules, not following links to folders. Answered with FileList replies
// until one has more = false.
struct ListFiles {
    std::string folder;
};
// Up to `length` (at most kMaxFileChunk) bytes of a file from `offset`: answered with FileData.
struct ReadFile {
    std::string path;
    std::uint64_t offset = 0;
    std::uint32_t length = kMaxFileChunk;
};
// A piece of a file being sent. The bytes go into "<path>.matterm-part" at `offset`; `begin`
// starts it afresh (and fails when `path` exists unless `overwrite`), `end` moves it to `path`
// when it is complete. A file of one piece has both. Answered with FileWritten.
struct WriteFile {
    std::string path;
    std::uint64_t offset = 0;
    bool begin = false;
    bool end = false;
    bool overwrite = false;
    std::string data;
};
struct FileEntry {
    std::string path; // Relative to the listed folder, '/' between folders.
    bool folder = false;
    std::uint64_t size = 0;
};
struct FileList {
    std::string folder;     // The folder listed, as the daemon resolved it.
    bool more = false;      // Another FileList follows for the same request.
    bool truncated = false; // There were more than kMaxListedFiles (or kMaxListedBytes).
    std::vector<FileEntry> entries;
};
// Encoded sizes, for splitting a listing into replies that fit a frame: a FileList without
// entries, and one entry more.
std::size_t encodedSize(const FileList &withoutEntries);
std::size_t encodedSize(const FileEntry &entry);
struct FileData {
    std::uint64_t size = 0;   // The whole file's, now.
    std::uint64_t offset = 0; // Where `data` starts; empty data at `size`: the end.
    std::string data;
};
struct FileWritten {
    std::uint64_t size = 0; // Bytes in the part file after this piece (the file's, after end).
    bool done = false;      // `end` was done: the file is in place.
};

// Names a terminal so that it can be told apart in the lists (a laptop window, a browser). At
// most 64 bytes of UTF-8 without control characters; empty removes the name.
struct SetName { std::string id; std::string name; };
// True for a name the daemon stores.
bool validTerminalName(std::string_view name);

struct ControlWelcome {
    std::uint16_t version = kControlVersion;
    std::uint32_t pid = 0;
    std::uint32_t features = 0;
    std::string build; // Free text, for "Show daemon status".
};
struct SessionEntry {
    std::string id;
    bool attached = false;
    bool shared = false;
    std::uint64_t outputEnd = 0;
    std::string name; // Empty: none (or the peer is older than version 3).
};
struct SessionList { std::vector<SessionEntry> sessions; };
struct Status {
    std::uint32_t pid = 0;
    std::uint32_t sessions = 0;
    std::uint32_t attached = 0;
    std::uint32_t shared = 0;
    std::uint32_t clients = 0;
    std::uint64_t uptimeMs = 0;
    std::uint32_t idleExitSeconds = 0;
};
struct SessionCreated { std::string id; };
struct SessionEnded {
    std::string id;
};
struct Activity {
    bool attachedNow = false; // A terminal client is attached at this moment.
    std::uint32_t secondsSinceClient =
        0; // Since the last one left (or since the daemon started).
};
struct SessionInfo {
    std::string id;
    std::string cwd;                  // Absolute, empty when unknown.
    bool busy = false;                // The foreground process is not a shell.
    std::vector<std::string> command; // Its command line when busy and safe to keep.
    std::string name;                 // See SetName.
};
struct SessionDetail {
    std::string id, name, cwd;
    std::vector<std::string> command;
    // False means identified shell foreground, NOT proof of an idle prompt.
    std::optional<bool> foregroundBusy;
    // Time since the daemon read the latest retained PTY output; never replay.
    std::optional<std::uint64_t> outputAgeMs;
    // Time since a client last left the terminal; 0 while one is attached
    // (since it was started, when nobody ever attached). Only when asked.
    std::optional<std::uint64_t> usedAgeMs;
    // The process the terminal started (its shell or command). Only when asked.
    std::optional<std::uint32_t> pid;
    // null = unavailable, present empty = known empty. Decoded output fragment,
    // NOT the last command, visible screen row or a secrecy filter.
    std::optional<std::string> preview;
};
struct SessionDetails {
    // Prefix of requested IDs consumed, including IDs that disappeared.
    // Rows stop before exceeding the unchanged 16-KiB daemon frame cap.
    std::uint16_t processedCount = 0;
    std::vector<SessionDetail> rows;
};
struct HandOverReady {
    std::uint16_t version = 1; // The handover version the records use.
};
struct ShutdownReply {
    bool done = false;           // false: refused because the count was not current
    std::uint32_t sessions = 0;  // The live sessions at that moment
};
enum class ControlErrorCode : std::uint16_t {
    BadMessage = 1,
    NotControl = 2,
    UnknownSession = 3,
    Busy = 4,
    StartFailed = 5, // CreateSession: registry full or the shell did not start.
    FileFailed = 6   // 1.3.8: a file could not be listed, read or written (the reason says why).
};
struct ControlError {
    ControlErrorCode code = ControlErrorCode::BadMessage;
    std::string reason;
};

using ControlRequest = std::variant<ControlHello,
                                    ExposedHello,
                                    ListSessions,
                                    SetShared,
                                    GetStatus,
                                    Shutdown,
                                    CreateSession,
                                    GetSessionInfo,
                                    SetName,
                                    GetActivity,
                                    CreateTerminal,
                                    EndSession,
                                    GetSessionDetails,
                                    HandOver,
                                    ListFiles,
                                    ReadFile,
                                    WriteFile>;
using ControlReply = std::variant<ControlWelcome,
                                  SessionList,
                                  Status,
                                  ShutdownReply,
                                  ControlError,
                                  SessionCreated,
                                  SessionInfo,
                                  Activity,
                                  SessionEnded,
                                  SessionDetails,
                                  HandOverReady,
                                  FileList,
                                  FileData,
                                  FileWritten>;

// True for a first byte in the control range (either direction).
inline bool isControlType(std::uint8_t type) { return (type & 0xf0) == 0x40 || (type & 0xf0) == 0xc0; }

bool encode(const ControlRequest &message, std::string &out);
// `peerVersion`: the version the other side said; below 3 the names are left out (old types).
bool encode(const ControlReply &message, std::string &out, std::uint16_t peerVersion = kControlVersion);
// Exactly one complete message; nullopt for anything malformed (truncated, trailing bytes, bad
// UTF-8, out-of-range value, wrong direction).
std::optional<ControlRequest> decodeRequest(std::string_view bytes);
std::optional<ControlReply> decodeReply(std::string_view bytes);

} // namespace mtd
