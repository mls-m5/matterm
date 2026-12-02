#pragma once

#include "chatproto.h"
#include "chattext.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The whole server side of the chat as a state machine: connections, names,
// validation, rate limits, caps, live drafts, the ring of messages, bans and
// the operator's commands. It does no I/O and reads no clock: the adapter
// (chatd) feeds it events with the current time and executes the actions it
// returns, in order. See docs/CHAT.md.
namespace chat {

using Millis = std::int64_t; // From an arbitrary start; only differences count.
using ConnId = std::uint32_t;

struct RoomConfig {
    std::size_t ringSlots = 200;
    Millis ttl = 45 * 60 * 1000; // Messages older than this leave the ring.
    std::size_t maxConnections = 64;
    std::size_t maxPerSource = 3;
    std::size_t maxUnhelloed = 16; // Connections that have not said hello yet.
    std::size_t maxUnhelloedPerSource = 2; // ... and how many of them one source may hold.
    // A network is a wider key than a source (an IPv6 /48 around its /64s; the
    // same as the source for IPv4): somebody with a whole range is not that
    // many visitors.
    std::size_t maxPerNetwork = 8;
    // Seats go to people who talk. When the room is full and somebody new
    // arrives, a member who has never posted leaves first (the one who has
    // been here longest, but nobody newer than `seatGrace`), then the one whose
    // last post is oldest, if it is older than `seatHold`. A room full of
    // people who are talking is full.
    Millis seatGrace = 30 * 1000;
    Millis seatHold = 10 * 60 * 1000;
    Millis helloDeadline = 5000;
    Millis lockBackstop = 6500; // The server locks a still bubble after this.
    // Messages: one token per `messageRefill`, at most `messageBurst` saved.
    Millis messageRefill = 2000;
    int messageBurst = 3;
    std::size_t messagesPerMinute = 120; // The whole room.
    // Drafts: forwarded at most this often per connection; more than
    // `draftFloodPerSecond` lines in a second is a violation.
    Millis draftForward = 333;
    int draftFloodPerSecond = 10;
    std::size_t maxTypersShown = 6;
    Millis onlineInterval = 1000;
    Millis nickInterval = 10000;
    // A slower reader is dropped. Must hold the whole history a newcomer gets
    // in one go (ringSlots lines of up to about 260 bytes).
    std::size_t maxBacklogBytes = 64 * 1024;
    int violationsToKick = 5; // Within violationWindow.
    Millis violationWindow = 60 * 1000;
    Millis kickBan = 5 * 60 * 1000;
    // New connections per source: `connectBurst` at once, then one per
    // `connectRefill`.
    int connectBurst = 5;
    Millis connectRefill = 6000;
    // Bound of the tables of bans, mutes and per-source buckets.
    std::size_t maxTableEntries = 4096;
};

struct Action {
    ConnId conn = 0;
    std::string line; // Sent as one text frame when `close` is false.
    bool close = false;
};
using Actions = std::vector<Action>;

class ChatRoom {
public:
    explicit ChatRoom(RoomConfig config = {});

    // A new connection from `source` (a key such as sourceKey()), inside
    // `network` (a wider key; empty: the source is its own network).
    Actions connected(ConnId id,
                      const std::string &source,
                      Millis now,
                      const std::string &network = {});
    // A text frame from a connection.
    Actions line(ConnId id, std::string_view frame, Millis now);
    // A frame the room must not accept (binary, fragmented, too large).
    Actions badFrame(ConnId id, Millis now);
    // How many bytes are waiting to be written to the connection.
    Actions backlog(ConnId id, std::size_t bytes, Millis now);
    Actions closed(ConnId id, Millis now);
    Actions tick(Millis now);
    // An operator command (docs/CHAT.md, section 7); `reply` is for the
    // console.
    Actions admin(std::string_view command, Millis now, std::string &reply);
    // When tick() next has something to do; empty when nothing is pending.
    std::optional<Millis> nextDeadline() const;

    struct Stats {
        std::size_t connections = 0, online = 0, ring = 0, bans = 0;
        std::uint64_t messages = 0, violations = 0;
    };
    Stats stats() const;
    bool locked() const noexcept {
        return locked_;
    }

private:
    struct Entry {
        std::uint64_t serial = 0;
        Millis time = 0;
        std::string name, text;
    };
    struct Conn {
        std::string source, network;
        Millis lastPost = -1; // Never.
        bool joined = false;
        std::string name;
        Millis connectedAt = 0, joinedAt = 0;
        // The live bubble.
        std::uint32_t bubble = 0;
        bool bubbleLocked = true; // No open bubble yet.
        std::string draft;
        Millis changedAt = 0;
        bool dirty = false; // The draft changed since it was forwarded.
        Millis forwardedAt = -1000000;
        bool shown = false; // Others currently see this draft.
        // Limits.
        int draftsThisSecond = 0;
        Millis draftSecondStart = 0;
        int violations = 0;
        Millis violationStart = 0;
        Millis lastNick = -1000000;
    };

    // A token bucket; messages share one per source, so that three connections
    // are not three times the rate.
    struct Bucket {
        double tokens = 0;
        Millis at = 0;
    };

    void send(Actions &out, ConnId id, const ServerLine &line);
    void sendError(Actions &out, ConnId id, ErrorCode code, const char *text);
    void sendAll(Actions &out, const ServerLine &line, ConnId except = 0);
    void drop(Actions &out, ConnId id, Millis now, bool announce);
    void violation(Actions &out, ConnId id, Millis now, const char *why);
    bool takeToken(Bucket &b, double burst, Millis refill, Millis now);
    void setUntil(std::map<std::string, Millis> &table,
                  const std::string &source,
                  Millis until);
    bool lockBubble(
        Actions &out, ConnId id, Conn &c, Millis now, bool explicitLock);
    void clearDraft(Actions &out, ConnId id, Conn &c);
    void join(
        Actions &out, ConnId id, Conn &c, const std::string &name, Millis now);
    void expireRing(Millis now);
    std::size_t joinedCount() const;
    ConnId findByName(const std::string &name) const;

    RoomConfig config_;
    std::map<ConnId, Conn> conns_;
    std::map<std::string, std::size_t> perSource_;
    std::map<std::string, std::size_t> perNetwork_;
    // Who gives up a seat for a newcomer when the room is full; 0: nobody.
    ConnId seatToFree(Millis now) const;
    std::map<std::string, Millis> bans_;  // Source to the time the ban ends.
    std::map<std::string, Millis> mutes_; // Source to the time the mute ends.
    std::map<std::string, Bucket> messageBuckets_; // By source.
    std::map<std::string, Bucket> connectBuckets_; // By source.
    std::vector<Entry> ring_;                      // Oldest first.
    std::vector<Millis> recentMessages_; // For the room's per-minute cap.
    std::uint64_t nextSerial_ = 1;
    std::uint64_t messages_ = 0, violations_ = 0;
    bool locked_ = false;
    std::uint32_t lastOnline_ = 0;
    Millis onlineSentAt_ = -1000000;
    std::uint32_t lastTypers_ = 0;
    Millis now_ = 0;
};

} // namespace chat
