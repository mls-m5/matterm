// Threat-model checks of the chat server over real loopback sockets: a hostile
// client trying the proxy header, the Origin check, the test listener, slow
// requests, malformed HTTP and WebSocket traffic. Everything here passes; gaps
// are in chatissues_test.cpp (docs/CHAT_REVIEW.md).
#include <mutex>
#include "chatdfixture.h"
#include "mls-unit-test/unittest.h"
#include <atomic>
#include <memory>

#include <chrono>
#include <random>

namespace {
using Clock = std::chrono::steady_clock;

tcp::socket rawConnect(net::io_context &io, std::uint16_t port) {
    tcp::socket socket(io);
    socket.connect(tcp::endpoint(net::ip::make_address("127.0.0.1"), port));
    return socket;
}
void sendRaw(tcp::socket &socket, const std::string &bytes) {
    boost::system::error_code ec;
    net::write(socket, net::buffer(bytes), ec);
}
} // namespace

TEST_SUIT_BEGIN(ChatdSecurity)

TEST_CASE("X-Forwarded-For from an untrusted peer never makes a new source") {
    chatd::Options o = quick();
    o.room.maxPerSource = 3; // All of these are really 127.0.0.1.
    Running r(o);
    int joined = 0;
    std::vector<std::unique_ptr<WsClient>> clients;
    for (int i = 0; i < 6; ++i) {
        auto client = std::make_unique<WsClient>(
            r.server->wsPort(),
            kOrigin,
            WsClient::Headers{
                {"X-Forwarded-For", "10.9.8." + std::to_string(i + 1)}});
        if (!client->handshake()) {
            continue; // Refusing the header is also safe.
        }
        client->send("hello\tn" + std::to_string(i));
        if (client->expect("welcome")) {
            ++joined;
        }
        clients.push_back(std::move(client));
    }
    EXPECT(joined <= 3);
    // A forged header that is not even an address is no way in either.
    WsClient junk(r.server->wsPort(),
                  kOrigin,
                  {{"X-Forwarded-For", "\x01\x02 not an ip, 1.2.3.4"}});
    if (junk.handshake()) {
        junk.send("hello\tjunk");
        EXPECT(!junk.expect("welcome") || joined < 3);
    }
}

TEST_CASE("chatd warns once when a proxy forwards but --trust-proxy is not "
          "set") {
    auto warnings = std::make_shared<std::atomic<int>>(0);
    chatd::Options o = quick();
    o.warn = [warnings](const std::string &text) {
        if (text.find("--trust-proxy") != std::string::npos) {
            ++*warnings;
        }
    };
    Running r(o);
    { // No header: nothing to warn about.
        WsClient plain(r.server->wsPort(), kOrigin);
        EXPECT(plain.handshake());
    }
    EXPECT_EQ(warnings->load(), 0);
    for (int i = 0; i < 2; ++i) {
        WsClient proxied(
            r.server->wsPort(), kOrigin, {{"X-Forwarded-For", "203.0.113.9"}});
        EXPECT(proxied.handshake());
    }
    EXPECT_EQ(warnings->load(), 1); // Once, however many requests.

    auto quiet = std::make_shared<std::atomic<int>>(0);
    chatd::Options t = quick();
    t.trustProxy = "127.0.0.1";
    t.warn = [quiet](const std::string &) { ++*quiet; };
    Running trusted(t);
    WsClient ok(trusted.server->wsPort(),
                kOrigin,
                {{"X-Forwarded-For", "203.0.113.9"}});
    EXPECT(ok.handshake());
    EXPECT_EQ(quiet->load(), 0);
}

TEST_CASE("chatd warns once, naming the peer, when X-Forwarded-For comes from "
          "another address than the trusted proxy") {
    // The proxy as the container sees it is often not the address given (rootless podman): every
    // visitor then shares one address and the per-address cap fills the room for everybody.
    auto said = std::make_shared<std::vector<std::string>>();
    auto lock = std::make_shared<std::mutex>();
    chatd::Options o = quick();
    o.trustProxy = "10.89.0.1"; // Not where the test connects from (127.0.0.1).
    o.warn = [said, lock](const std::string &text) {
        std::lock_guard guard(*lock);
        said->push_back(text);
    };
    Running r(o);
    for (int i = 0; i < 2; ++i) {
        WsClient proxied(r.server->wsPort(), kOrigin, {{"X-Forwarded-For", "203.0.113.9"}});
        EXPECT(proxied.handshake());
    }
    std::lock_guard guard(*lock);
    EXPECT_EQ(said->size(), std::size_t(1));
    EXPECT(!said->empty() && said->front().find("--trust-proxy 127.0.0.1") != std::string::npos);
}

TEST_CASE("Only the exact Origin passes, in every disguise") {
    Running r(quick());
    for (const char *origin : {"https://chat.example.org/",
                               "HTTPS://chat.example.org",
                               "https://CHAT.example.org",
                               "https://chat.example.org:443",
                               "https://chat.example.org:8443",
                               "http://chat.example.org",
                               "https://chat.example.org.evil.example",
                               "https://evilchat.example.org",
                               "https://chat.example.org@evil.example",
                               "https://evil.example/https://chat.example.org",
                               "null",
                               "*",
                               "chat.example.org",
                               "file://",
                               "https://chat.example.org\tevil"}) {
        WsClient client(r.server->wsPort(), origin);
        EXPECT(!client.handshake());
    }
    // (Spaces around the value are no disguise: HTTP drops them, the value is
    // then exact.) Two Origin headers, one of them ours, are refused rather
    // than guessed at.
    WsClient twice(
        r.server->wsPort(), kOrigin, {{"Origin", "https://evil.example"}});
    EXPECT(!twice.handshake());
    WsClient right(r.server->wsPort(), kOrigin);
    EXPECT(right.handshake());
}

TEST_CASE("The plain TCP test listener is loopback only, in every spelling") {
    for (const char *host : {"0.0.0.0",
                             "::",
                             "10.1.2.3",
                             "192.168.0.1",
                             "8.8.8.8",
                             "::ffff:10.0.0.1",
                             "::ffff:0.0.0.0",
                             "localhost",
                             "127.0.0.1 ",
                             " 127.0.0.1",
                             "127.0.0.1.evil",
                             "0",
                             "",
                             "[::1]",
                             "128.0.0.1",
                             "126.255.255.255"}) {
        net::io_context io;
        chatd::Options o;
        o.origins = {kOrigin};
        o.tcpEnabled = true;
        o.tcpHost = host;
        bool refused = false;
        try {
            chatd::ChatServer server(io, o);
        }
        catch (const std::invalid_argument &) {
            refused = true;
        }
        EXPECT(refused);
    }
    for (const char *host : {"127.0.0.1", "127.5.5.5", "::ffff:127.0.0.1"}) {
        net::io_context io;
        chatd::Options o;
        o.origins = {kOrigin};
        o.tcpEnabled = true;
        o.tcpHost = host;
        bool accepted = true;
        try {
            chatd::ChatServer server(io, o);
        }
        catch (const std::exception &) {
            accepted = false;
        }
        EXPECT(accepted);
    }
}

TEST_CASE("Without the test flag nothing listens for plain TCP") {
    net::io_context io;
    chatd::Options o;
    o.origins = {kOrigin};
    chatd::ChatServer server(io, o);
    EXPECT_EQ(server.tcpPort(), 0);
}

TEST_CASE("A client that never finishes its request is dropped, however slowly "
          "it types") {
    Running r(quick());
    net::io_context io;
    auto silent = rawConnect(io, r.server->wsPort());
    sendRaw(silent, "GET / HTTP/1.1\r\nHost: x\r\n");
    const auto start = Clock::now();
    EXPECT(closedWithin(silent, 9));
    EXPECT(Clock::now() - start < std::chrono::seconds(8));
    // One byte every half second does not extend the deadline.
    auto trickle = rawConnect(io, r.server->wsPort());
    sendRaw(trickle, "GET / HTTP/1.1\r\n");
    setReadTimeout(trickle.native_handle(), 1);
    const auto begin = Clock::now();
    boost::system::error_code ec;
    while (!ec && Clock::now() - begin < std::chrono::seconds(9)) {
        net::write(trickle, net::buffer(std::string("X: a\r\n")), ec);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    EXPECT(ec);
    EXPECT(Clock::now() - begin < std::chrono::seconds(8));
}

TEST_CASE("Malformed or oversized HTTP is refused, not parsed") {
    Running r(quick());
    net::io_context io;
    const std::string upgrade =
        "Host: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\nOrigin: https://chat.example.org\r\n";
    // A header that is too big.
    {
        auto socket = rawConnect(io, r.server->wsPort());
        sendRaw(socket,
                "GET / HTTP/1.1\r\n" + upgrade +
                    "X-Big: " + std::string(20000, 'a') + "\r\n\r\n");
        EXPECT(closedWithin(socket, 3));
    }
    // A body on the upgrade request.
    {
        auto socket = rawConnect(io, r.server->wsPort());
        sendRaw(socket,
                "GET / HTTP/1.1\r\n" + upgrade +
                    "Content-Length: 5\r\n\r\nhello");
        EXPECT(closedWithin(socket, 3));
    }
    // Another method, another path, garbage.
    for (const char *request : {"POST / HTTP/1.1\r\n",
                                "GET /chat HTTP/1.1\r\n",
                                "GET / HTTP/1.0\r\n",
                                "\x16\x03\x01\x02\x00\x01\x00\x01\xfc\x03\x03",
                                "GET / HTTP/1.1\r\nHost: x\r\n\r\n"}) {
        auto socket = rawConnect(io, r.server->wsPort());
        std::string text = request;
        if (text.back() == '\n' && text.find("\r\n\r\n") == std::string::npos) {
            text += upgrade + "\r\n";
        }
        sendRaw(socket, text);
        EXPECT(closedWithin(socket, 3));
    }
}

TEST_CASE(
    "Fragmented messages are bounded as a whole, and a ping flood is cheap") {
    Running r(quick());
    WsClient a(r.server->wsPort(), kOrigin);
    EXPECT(a.handshake());
    // Two fragments that together are over the frame limit.
    a.stream.text(true);
    beast::error_code ec;
    a.stream.write_some(false, net::buffer(std::string(600, 'x')), ec);
    a.stream.write_some(true, net::buffer(std::string(600, 'y')), ec);
    std::string reply = a.read();
    while (reply != "<closed>" && reply.compare(0, 5, "error") == 0) {
        reply = a.read();
    }
    EXPECT(reply == "<closed>");
    // Thousands of pings from one client leave the room usable for others.
    WsClient flooder(r.server->wsPort(), kOrigin);
    EXPECT(flooder.handshake());
    for (int i = 0; i < 3000; ++i) {
        flooder.stream.ping({}, ec);
        if (ec) {
            break;
        }
    }
    WsClient b(r.server->wsPort(), kOrigin);
    EXPECT(b.handshake());
    b.send("hello\tbo");
    EXPECT(b.expect("ready"));
}

TEST_CASE("Fuzz: garbage over many connections leaves the server and its room "
          "sound") {
    chatd::Options o = quick();
    o.room.violationsToKick = 1000000; // Everything here is 127.0.0.1.
    o.room.connectBurst = 1000000;     // Many connections from one address.
    o.maxPendingPerPeer = 1000;
    o.room.draftFloodPerSecond = 1000000;
    Running r(o);
    Line bystander(r.server->tcpPort(), 5);
    bystander.send("hello\tbystander");
    EXPECT(bystander.expect("ready"));
    std::mt19937 rng(424242);
    const std::string pieces[] = {"hello\t",
                                  "draft\t",
                                  "lock\t",
                                  "nick\t",
                                  "1",
                                  "99999999999999999999",
                                  "\t",
                                  "ada",
                                  "x",
                                  "\x1b[2J",
                                  "\xc3\xa5",
                                  "\xff",
                                  "\xe2\x80\xae",
                                  std::string(300, 'a'),
                                  "-1",
                                  "0",
                                  "bo"};
    for (int round = 0; round < 60; ++round) {
        Line junk(r.server->tcpPort(), 1);
        const auto lines = rng() % 12 + 1;
        for (std::size_t i = 0; i < lines; ++i) {
            std::string line;
            const auto parts = rng() % 5 + 1;
            for (std::size_t k = 0; k < parts; ++k) {
                line += pieces[rng() % std::size(pieces)];
            }
            for (char &c : line) {
                if (c == '\n') {
                    c = ' '; // One line stays one line.
                }
            }
            junk.send(line);
        }
        if (round % 3 == 0) {
            junk.send(std::string(rng() % 3000, 'z')); // Possibly too long.
        }
    }
    // The bystander has only ever been sent valid lines, and a newcomer still
    // gets in.
    for (const auto &line : bystander.seen) {
        EXPECT(chat::parseServerLine(line).error == chat::ProtoError::None);
    }
    Line late(r.server->tcpPort(), 5);
    late.send("hello\tlate");
    EXPECT(late.expect("ready"));
    EXPECT(r.console("stats").find("connections") != std::string::npos);
}

TEST_CASE(
    "The console never shows anything a client chose except a valid name") {
    Running r(quick());
    Line a(r.server->tcpPort());
    a.send("hello\tada");
    EXPECT(a.expect("ready"));
    Line eve(r.server->tcpPort());
    eve.send("hello\t\x1b[2Jeve");
    EXPECT(eve.expect("error"));
    const auto listing = r.console("list");
    for (const char c : listing) {
        EXPECT(c == '\n' || (c >= 0x20 && c < 0x7f));
    }
}

TEST_CASE("A connection the room dropped is gone from the server too, also when "
          "it never reads and keeps sending") {
    auto options = quick();
    options.room.maxBacklogBytes = 8 * 1024;
    Running r(options);
    WsClient zed(r.server->wsPort(), kOrigin);
    // A small receive buffer, so that what the server writes soon has nowhere to go.
    const int small = 1024;
    setsockopt(zed.stream.next_layer().native_handle(), SOL_SOCKET, SO_RCVBUF, &small, sizeof small);
    EXPECT(zed.handshake());
    zed.send("hello\tzed");
    EXPECT(zed.expect("ready"));
    EXPECT_EQ(r.sessions(), std::size_t(1));
    // zed stops reading; the operator talks until the room drops it for its backlog.
    const std::string text(190, 'x');
    bool dropped = false;
    for (int round = 0; round < 2000 && !dropped; ++round) {
        for (int i = 0; i < 100; ++i) {
            std::string line = "say ";
            for (int k = 0; k < 190; ++k) {
                line += char('a' + (i + k) % 26);
            }
            r.console(line);
        }
        dropped = r.console("list").find(" zed ") == std::string::npos;
    }
    EXPECT(dropped);
    // It keeps the connection busy (pings count as life) and never reads.
    const auto until = Clock::now() + std::chrono::seconds(5);
    beast::error_code ec;
    while (Clock::now() < until && r.sessions() != 0) {
        zed.stream.ping({}, ec);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_EQ(r.sessions(), std::size_t(0));
}

TEST_SUIT_END
