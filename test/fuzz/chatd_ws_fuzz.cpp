// Fuzz target: chatd's network side (the HTTP upgrade and the WebSocket
// frames) over real loopback sockets.
//
// One chatd runs for the whole process. Each input is one visit: raw bytes, or
// a correct upgrade request followed by raw bytes, or by the input cut into
// correctly framed (masked) messages. Then the visitor hangs up. Every so often
// an honest visitor must still be able to join, and the server must not be
// holding on to the visits before. A crash, a sanitizer report or a broken
// promise is the finding.
#include "chatdfixture.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <poll.h>
#include <string>

extern const char *const kFuzzTokens[] = {
    "\x00", "\x01", "\x02", "GET / HTTP/1.1\r\n", "Host: x\r\n", "Upgrade: websocket\r\n",
    "Connection: Upgrade\r\n", "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n",
    "Sec-WebSocket-Version: 13\r\n", "Origin: https://chat.example.org\r\n", "\r\n",
    "X-Forwarded-For: 1.2.3.4\r\n", "Content-Length: 99999\r\n", "Transfer-Encoding: chunked\r\n",
    "Sec-WebSocket-Extensions: permessage-deflate\r\n", "POST ", "HTTP/1.0", "hello\tada",
    "draft\t1\thi", "lock\t1", "nick\tbo", "\t", "\x81", "\x82", "\x88", "\x89", "\x8a",
    "\xfe", "\xff", "\x7e", "\x7f", "\x80",
};
extern const std::size_t kFuzzTokenCount = sizeof kFuzzTokens / sizeof *kFuzzTokens;

namespace {
[[noreturn]] void broken(const char *what) {
    std::fprintf(stderr, "chatd_ws_fuzz: %s\n", what);
    std::abort();
}

Running &server() {
    static Running *running = [] {
        chatd::Options o;
        // Every visit is 127.0.0.1: the limits per address would end the run.
        o.room.maxPerSource = 64;
        o.room.maxPerNetwork = 64;
        o.room.maxUnhelloed = 64;
        o.room.maxUnhelloedPerSource = 64;
        o.room.connectBurst = 1000000;
        o.room.violationsToKick = 1000000;
        o.maxPendingPerPeer = 128;
        return new Running(o); // Lives until the process ends.
    }();
    return *running;
}

// One masked client frame around `payload` (at most 125 bytes are used).
std::string frame(std::uint8_t first, std::string payload) {
    if (payload.size() > 125) {
        payload.resize(125);
    }
    std::string out;
    out += char(first);
    out += char(0x80 | payload.size());
    const char mask[4] = {0x11, 0x22, 0x33, 0x44};
    out.append(mask, 4);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        out += char(payload[i] ^ mask[i % 4]);
    }
    return out;
}

// Reads what the server says until it is silent for `milliseconds` (plain
// poll and recv: a blocking Asio read waits for ever).
void drain(tcp::socket &socket, int milliseconds) {
    char chunk[2048];
    for (int i = 0; i < 64; ++i) {
        pollfd p{socket.native_handle(), POLLIN, 0};
        if (::poll(&p, 1, milliseconds) <= 0 ||
            ::recv(socket.native_handle(), chunk, sizeof chunk, 0) <= 0) {
            return;
        }
    }
}

void honestVisit(Running &r) {
    WsClient visitor(r.server->wsPort(), kOrigin);
    if (!visitor.handshake()) {
        broken("an honest visitor cannot connect any more");
    }
    static int number = 0;
    visitor.send("hello\tvisitor" + std::to_string(++number % 1000));
    if (!visitor.expect("ready")) {
        broken("an honest visitor cannot join any more");
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    Running &r = server();
    static long visits = 0;
    if (size > 0) {
        const std::string bytes(reinterpret_cast<const char *>(data + 1), size - 1);
        const int mode = data[0] % 3;
        net::io_context io;
        tcp::socket socket(io);
        boost::system::error_code ec;
        socket.connect(tcp::endpoint(net::ip::make_address("127.0.0.1"), r.server->wsPort()), ec);
        if (ec) {
            broken("the server does not accept connections any more");
        }
        std::string out;
        if (mode != 0) {
            out = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
                  "Origin: " + std::string(kOrigin) + "\r\n\r\n";
            net::write(socket, net::buffer(out), ec);
            drain(socket, 20); // The 101 answer.
            out.clear();
        }
        if (mode == 2) {
            // Correct frames: a first byte (text, mostly) and a length from the
            // input, then that much of it as the payload.
            std::size_t at = 0;
            while (at + 2 <= bytes.size()) {
                const auto kind = static_cast<std::uint8_t>(bytes[at]);
                const std::size_t length = static_cast<std::uint8_t>(bytes[at + 1]) % 126;
                const std::uint8_t first = kind % 4 == 0 ? kind : 0x81;
                out += frame(first, bytes.substr(at + 2, length));
                at += 2 + length;
            }
        }
        else {
            out = bytes;
        }
        net::write(socket, net::buffer(out), ec);
        drain(socket, 5);
        socket.close(ec);
    }
    if (++visits % 200 == 0) {
        honestVisit(r);
        // Everything before has hung up: the server lets go of it.
        for (int i = 0; i < 100 && r.sessions() > 8; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (r.sessions() > 8) {
            broken("the server still holds connections that are gone");
        }
    }
    return 0;
}
