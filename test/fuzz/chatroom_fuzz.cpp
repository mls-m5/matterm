// Fuzz target: the chat room and the two line parsers.
//
// The input is a script for a small room: connections come and go from a few
// addresses, send frames made of the input's bytes, time passes, the operator
// types. After every step the room's promises are checked: every line it sends
// fits a frame, parses, and holds no control byte; the caps hold. Every frame
// is also given to a client as if a hostile server had sent it, and what the
// client would show is checked the same way. A broken promise aborts.
#include "chatclient.h"
#include "chatproto.h"
#include "chatroom.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

extern const char *const kFuzzTokens[] = {
    "hello\t",   "nick\t",    "draft\t",   "lock\t",     "\t",        "1",          "2",
    "999999999", "0",         "ada",       "bo",         "Admin",     "l1ke",       "like",
    " ",         "hi there",  "\xc3\xa5",  "\xe2\x80\xae", "\x1b[2J", "\xff",       "\n",
    "msg\t",     "hist\t",    "welcome\t", "users\t",    "ready",     "error\t",    "full",
    "name-taken", "ack\t",    "join\t",    "leave\t",    "gone\t",    "hide\t",     "notice\t",
    "online\t",  "typers\t",  ",",         "\x01",       "\x03",      "\x05",       "\x06",
    "\x07",      "\x00",
};
extern const std::size_t kFuzzTokenCount = sizeof kFuzzTokens / sizeof *kFuzzTokens;

namespace {
[[noreturn]] void broken(const char *what, const std::string &detail = {}) {
    std::fprintf(stderr, "chatroom_fuzz: %s %s\n", what, detail.c_str());
    std::abort();
}

void checkShown(const std::string &text, const char *what) {
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7f) {
            broken(what, "holds a control byte");
        }
    }
}

struct Input {
    const std::uint8_t *data;
    std::size_t size, at = 0;
    bool done() const {
        return at >= size;
    }
    std::uint8_t byte() {
        return at < size ? data[at++] : 0;
    }
    std::string bytes(std::size_t length) {
        length = std::min(length, size - at);
        std::string out(reinterpret_cast<const char *>(data + at), length);
        at += length;
        return out;
    }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    using namespace chat;
    RoomConfig config; // Small, so that every cap is reached.
    config.maxConnections = 6;
    config.maxPerSource = 3;
    config.maxPerNetwork = 4;
    config.maxUnhelloed = 3;
    config.ringSlots = 8;
    config.maxTableEntries = 4;
    config.seatGrace = 2000;
    config.seatHold = 20000;
    config.connectBurst = 50;
    ChatRoom room(config);
    ChatClient::Config clientConfig;
    clientConfig.name = "ada";
    ChatClient client(clientConfig);
    client.connect(0);
    client.opened(0);
    Millis now = 1000;
    ConnId nextId = 1;
    Input in{data, size};

    const auto check = [&](const Actions &actions) {
        for (const auto &a : actions) {
            if (a.close) {
                continue;
            }
            if (a.line.size() > kMaxFrameBytes) {
                broken("a line from the room is longer than a frame");
            }
            if (parseServerLine(a.line).error != ProtoError::None) {
                broken("a line from the room does not parse:", a.line);
            }
            for (const char c : a.line) {
                const auto u = static_cast<unsigned char>(c);
                if ((u < 0x20 && u != '\t') || u == 0x7f) {
                    broken("a line from the room holds a control byte");
                }
            }
        }
        const auto stats = room.stats();
        if (stats.connections > config.maxConnections || stats.online > stats.connections ||
            stats.ring > config.ringSlots || stats.bans > config.maxTableEntries) {
            broken("a cap of the room does not hold");
        }
    };

    static const char *const sources[] = {"10.0.0.1", "10.0.0.2", "2001:db8:0:1::/64",
                                          "2001:db8:0:2::/64", "2001:db8:0:3::/64"};
    static const char *const networks[] = {"", "", "2001:db8::/48", "2001:db8::/48", "2001:db8::/48"};
    static const char *const commands[] = {"list",       "stats",     "kick ada",  "ban bo 1",
                                           "ban 10.0.0.1", "unban 10.0.0.1", "mute ada 1", "unmute ada",
                                           "delete 1",   "clear",     "lock",      "unlock",
                                           "say hello",  "help",      "nonsense"};
    while (!in.done()) {
        const auto op = in.byte() % 8;
        // One of the last dozen connections (or one that does not exist).
        const ConnId back = in.byte() % 12;
        const ConnId conn = nextId > back ? nextId - back : 1;
        switch (op) {
        case 0: {
            const auto which = in.byte() % 5;
            check(room.connected(nextId++, sources[which], now, networks[which]));
            break;
        }
        case 1:
        case 2:
        case 3:
        case 4: {
            const std::string frame = in.bytes(in.byte());
            check(room.line(conn, frame, now));
            // The same bytes as if a server had sent them to a client.
            client.receive(frame, now);
            break;
        }
        case 5:
            now += Millis(in.byte()) * 50;
            check(room.tick(now));
            client.tick(now);
            break;
        case 6:
            check(room.closed(conn, now));
            break;
        default: {
            const auto what = in.byte();
            if (what % 4 == 0) {
                check(room.badFrame(conn, now));
            }
            else if (what % 4 == 1) {
                check(room.backlog(conn, std::size_t(what) * 1024, now));
            }
            else {
                std::string reply;
                check(room.admin(commands[what % (sizeof commands / sizeof *commands)], now, reply));
                for (const char c : reply) {
                    const auto u = static_cast<unsigned char>(c);
                    if ((u < 0x20 && c != '\n') || u == 0x7f) {
                        broken("the console shows a control byte");
                    }
                }
            }
            break;
        }
        }
    }
    // What the client would put on a screen.
    for (const auto &b : client.history()) {
        checkShown(b.name, "a name in the client's history");
        checkShown(b.text, "a text in the client's history");
    }
    for (const auto &t : client.typers()) {
        checkShown(t.name, "a typer's name");
        checkShown(t.text, "a typer's text");
    }
    for (const auto &e : client.takeEvents()) {
        checkShown(e.name, "an event's name");
        checkShown(e.text, "an event's text");
        checkShown(e.bubble.text, "an event's bubble");
    }
    checkShown(client.closeReason(), "the close reason");
    if (client.history().size() > clientConfig.maxHistory || client.typers().size() > 16 ||
        client.users().size() > clientConfig.maxUsers) {
        broken("a cap of the client does not hold");
    }
    return 0;
}
