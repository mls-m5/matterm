#include "daemonfixture.h"
#include "filesession.h"
#include "mls-unit-test/unittest.h"

#include <fcntl.h>
#include <fstream>
#include <sstream>

namespace {
namespace fs = std::filesystem;

int connectTo(const std::string &path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::strncpy(a.sun_path, path.c_str(), sizeof a.sun_path - 1);
    if (::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Polls until `done` or the patience runs out.
template <class F>
bool until(mobile::FileSession &session, F done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(kPatience);
    while (!done()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        session.poll();
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

std::string contentOf(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::string pattern(std::size_t size) {
    std::string s(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        s[i] = char((i * 7 + i / 8191) & 0xff);
    }
    return s;
}
} // namespace

TEST_SUIT_BEGIN(FileSession)

TEST_CASE("Lists a folder, fetches a large file in pieces, sends one back, refuses to replace unasked") {
    Running r;
    EXPECT(r.started);
    const fs::path folder = fs::path(r.dir) / "work";
    fs::create_directories(folder / "src");
    const std::string big = pattern(100000);
    std::ofstream(folder / "src" / "big.bin", std::ios::binary) << big;
    mobile::FileSession session(connectTo(r.path));

    std::optional<mobile::FileSession::Listing> listing;
    std::string error = "unset";
    session.list(folder.string(), [&](std::optional<mobile::FileSession::Listing> l, const std::string &e) {
        listing = std::move(l);
        error = e;
    });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT(listing.has_value());
    bool found = false;
    for (const auto &e : listing->entries) {
        found = found || (e.path == "src/big.bin" && e.size == big.size());
    }
    EXPECT(found);

    // Fetch.
    const fs::path fetched = fs::path(r.dir) / "fetched.bin";
    const int out = ::open(fetched.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    std::uint64_t seen = 0, total = 0;
    error = "unset";
    session.download((folder / "src" / "big.bin").string(), out,
                     [&](std::uint64_t d, std::uint64_t t) {
                         seen = d;
                         total = t;
                     },
                     [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT_EQ(error, std::string());
    EXPECT_EQ(seen, std::uint64_t(big.size()));
    EXPECT_EQ(total, std::uint64_t(big.size()));
    EXPECT(contentOf(fetched) == big);

    // Send.
    const std::string small = pattern(30000);
    const fs::path source = fs::path(r.dir) / "source.bin";
    std::ofstream(source, std::ios::binary) << small;
    error = "unset";
    session.upload(::open(source.c_str(), O_RDONLY), small.size(), (folder / "sent.bin").string(), false, {},
                   [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT_EQ(error, std::string());
    EXPECT(contentOf(folder / "sent.bin") == small);

    // Again: there already.
    error = "unset";
    session.upload(::open(source.c_str(), O_RDONLY), small.size(), (folder / "sent.bin").string(), false, {},
                   [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT_EQ(error, std::string("exists"));
    // The session goes on, and replacing works when asked.
    const std::string other = "replaced";
    std::ofstream(source, std::ios::binary | std::ios::trunc) << other;
    error = "unset";
    session.upload(::open(source.c_str(), O_RDONLY), other.size(), (folder / "sent.bin").string(), true, {},
                   [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT_EQ(error, std::string());
    EXPECT(contentOf(folder / "sent.bin") == other);

    // An empty file both ways.
    const fs::path none = fs::path(r.dir) / "none";
    std::ofstream(none).close();
    error = "unset";
    session.upload(::open(none.c_str(), O_RDONLY), 0, (folder / "empty").string(), false, {},
                   [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT(error.empty() && fs::exists(folder / "empty"));
    error = "unset";
    session.download((folder / "empty").string(), ::open(none.c_str(), O_WRONLY | O_TRUNC), {},
                     [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT(error.empty());
}

TEST_CASE("A missing file is said, and the next operation still works") {
    Running r;
    EXPECT(r.started);
    mobile::FileSession session(connectTo(r.path));
    std::string error = "unset";
    const fs::path out = fs::path(r.dir) / "out";
    session.download(r.dir + "/no-such-file", ::open(out.c_str(), O_WRONLY | O_CREAT, 0600), {},
                     [&](const std::string &e) { error = e; });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT(error.find("no-such-file") != std::string::npos);
    std::optional<mobile::FileSession::Listing> listing;
    error = "unset";
    session.list(r.dir, [&](std::optional<mobile::FileSession::Listing> l, const std::string &e) {
        listing = std::move(l);
        error = e;
    });
    EXPECT(until(session, [&] { return error != "unset"; }));
    EXPECT(listing.has_value());
}

TEST_SUIT_END
