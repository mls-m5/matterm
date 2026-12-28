#include "daemonfixture.h"
#include "files.h"
#include "tempdir.h"
#include "mls-unit-test/unittest.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <fstream>
#include <initializer_list>
#include <sstream>

namespace {
namespace fs = std::filesystem;

std::vector<mtd::FileEntry> entriesOf(const std::vector<mtd::FileList> &replies) {
    std::vector<mtd::FileEntry> all;
    for (const auto &r : replies) {
        all.insert(all.end(), r.entries.begin(), r.entries.end());
    }
    return all;
}

bool has(const std::vector<mtd::FileEntry> &entries, const std::string &path, bool folder) {
    for (const auto &e : entries) {
        if (e.path == path && e.folder == folder) {
            return true;
        }
    }
    return false;
}
} // namespace

namespace {
std::variant<mtd::FileWritten, mtd::ControlError> piece(std::unique_ptr<mtd::Upload> &upload, const std::string &path,
                                                      std::uint64_t offset, std::string data, bool begin, bool end,
                                                      bool overwrite = false) {
    mtd::WriteFile w;
    w.path = path;
    w.offset = offset;
    w.begin = begin;
    w.end = end;
    w.overwrite = overwrite;
    w.data = std::move(data);
    return mtd::writeFile(w, upload);
}
bool ok(const std::variant<mtd::FileWritten, mtd::ControlError> &r) {
    return std::holds_alternative<mtd::FileWritten>(r);
}
std::string reason(const std::variant<mtd::FileWritten, mtd::ControlError> &r) {
    return std::holds_alternative<mtd::ControlError>(r) ? std::get<mtd::ControlError>(r).reason : std::string();
}
// Names in the folder other than `keep`: a staging file left behind shows here.
std::vector<std::string> others(const fs::path &folder, std::initializer_list<std::string> keep) {
    std::vector<std::string> out;
    for (const auto &e : fs::directory_iterator(folder)) {
        const auto name = e.path().filename().string();
        if (std::find(keep.begin(), keep.end(), name) == keep.end()) out.push_back(name);
    }
    return out;
}
} // namespace

TEST_SUIT_BEGIN(DaemonFiles)

TEST_CASE("The file messages round-trip, and bad ones are refused") {
    const auto again = [](const mtd::ControlRequest &m) {
        std::string bytes;
        return mtd::encode(m, bytes) ? mtd::decodeRequest(bytes) : std::nullopt;
    };
    const auto list = again(mtd::ListFiles{"/home/x"});
    EXPECT(list && std::get<mtd::ListFiles>(*list).folder == "/home/x");
    const auto read = again(mtd::ReadFile{"/a/b", 9000, 100});
    EXPECT(read && std::get<mtd::ReadFile>(*read).offset == 9000 && std::get<mtd::ReadFile>(*read).length == 100);
    mtd::WriteFile w;
    w.path = "/a/c";
    w.begin = w.end = true;
    w.data = std::string("\0\xff\x80 binary", 10);
    const auto write = again(w);
    EXPECT(write && std::get<mtd::WriteFile>(*write).data == w.data && std::get<mtd::WriteFile>(*write).end);
    std::string bytes;
    EXPECT(!mtd::encode(mtd::ControlRequest(mtd::ListFiles{"relative"}), bytes)); // Absolute only.
    EXPECT(!mtd::encode(mtd::ControlRequest(mtd::ReadFile{"/a", 0, mtd::kMaxFileChunk + 1}), bytes));
    mtd::WriteFile late = w;
    late.offset = 5; // A beginning is at 0.
    bytes.clear();
    EXPECT(mtd::encode(mtd::ControlRequest(late), bytes));
    EXPECT(!mtd::decodeRequest(bytes));

    mtd::FileList fl;
    fl.folder = "/r";
    fl.more = true;
    fl.entries = {{"a", true, 0}, {"a/b.txt", false, 42}};
    bytes.clear();
    EXPECT(mtd::encode(mtd::ControlReply(fl), bytes));
    const auto back = mtd::decodeReply(bytes);
    EXPECT(back && std::get<mtd::FileList>(*back).more && std::get<mtd::FileList>(*back).entries.size() == 2 &&
           std::get<mtd::FileList>(*back).entries[1].size == 42);
    bytes.clear();
    EXPECT(mtd::encode(mtd::ControlReply(mtd::FileData{10, 4, "abc"}), bytes));
    const auto data = mtd::decodeReply(bytes);
    EXPECT(data && std::get<mtd::FileData>(*data).data == "abc");
    bytes.clear();
    EXPECT(mtd::encode(mtd::ControlReply(mtd::ControlError{mtd::ControlErrorCode::FileFailed, "exists"}), bytes));
    EXPECT(mtd::decodeReply(bytes).has_value());
}

TEST_CASE("A listing: folders first, breadth first, hidden folders and links to folders not entered") {
    TempDir s;
    s.file("b.txt", "bb");
    s.file("src/main.cpp", "int main() {}");
    s.file("src/deep/x.h", "x");
    s.file(".git/HEAD", "ref");
    s.file("node_modules/pkg/index.js", "js");
    s.file(".env", "secret=1");
    fs::create_directory_symlink(s.root() / "src", s.root() / "loop");
    std::string error;
    const auto replies = mtd::listFiles(s.root().string(), error);
    EXPECT(error.empty());
    EXPECT(!replies.empty() && !replies.back().more && !replies.back().truncated);
    const auto all = entriesOf(replies);
    EXPECT(has(all, "src", true));
    EXPECT(has(all, "src/main.cpp", false));
    EXPECT(has(all, "src/deep/x.h", false));
    EXPECT(has(all, "b.txt", false));
    EXPECT(has(all, ".env", false));
    EXPECT(has(all, ".git", true));                       // Listed, so that it can be chosen,
    EXPECT(!has(all, ".git/HEAD", false));                // not entered.
    EXPECT(!has(all, "node_modules/pkg", true));
    EXPECT(has(all, "loop", true));
    EXPECT(!has(all, "loop/main.cpp", false));
    EXPECT(all.front().folder);                           // Folders first,
    EXPECT((all.size() >= 2 && all[all.size() - 1].path.find('/') != std::string::npos)); // deeper last.
    for (const auto &e : all) {
        if (e.path == "b.txt") {
            EXPECT_EQ(e.size, std::uint64_t(2));
        }
    }
    EXPECT(mtd::listFiles((s.root() / "b.txt").string(), error).empty());
    EXPECT(!error.empty());
}

TEST_CASE("A large listing comes in several replies that each fit a frame") {
    TempDir s;
    for (int i = 0; i < 1500; ++i) {
        s.file("many/file-with-a-rather-long-name-" + std::to_string(i) + ".txt", "");
    }
    std::string error;
    const auto replies = mtd::listFiles(s.root().string(), error);
    EXPECT(replies.size() > 1);
    EXPECT_EQ(entriesOf(replies).size(), std::size_t(1501));
    for (std::size_t i = 0; i < replies.size(); ++i) {
        std::string bytes;
        EXPECT(mtd::encode(mtd::ControlReply(replies[i]), bytes));
        EXPECT((bytes.size() <= mtd::kMaxFrame));
        EXPECT_EQ(replies[i].more, (i + 1 < replies.size()));
    }
}

TEST_CASE("A listing larger than a client's queue is cut short, and the daemon still sends it") {
    // Long names: kMaxListedBytes is reached long before kMaxListedFiles.
    TempDir s;
    const std::string longName(180, 'n');
    for (int i = 0; i < 2000; ++i) {
        s.file("deep/" + longName + std::to_string(i), "");
    }
    std::string error;
    const auto replies = mtd::listFiles(s.root().string(), error);
    EXPECT(!replies.empty() && replies.back().truncated);
    std::size_t bytes = 0;
    for (const auto &r : replies) {
        std::string encoded;
        EXPECT(mtd::encode(mtd::ControlReply(r), encoded));
        bytes += encoded.size();
    }
    EXPECT((bytes <= mtd::kMaxListedBytes + 64 * replies.size()));

    Running r;
    EXPECT(r.started);
    DaemonClient c(r.path);
    EXPECT(c.sendControl(mtd::ControlHello{}));
    EXPECT(c.controlReply().has_value());
    EXPECT(c.sendControl(mtd::ListFiles{s.root().string()}));
    bool more = true, truncated = false;
    while (more) {
        const auto reply = c.controlReply();
        EXPECT(reply && std::holds_alternative<mtd::FileList>(*reply));
        more = std::get<mtd::FileList>(*reply).more;
        truncated = std::get<mtd::FileList>(*reply).truncated;
    }
    EXPECT(truncated);
}

TEST_CASE("A reason about a long path is cut between characters") {
    TempDir s;
    // Folders named with 'å' (two bytes), deep enough to be cut, and once more one byte longer:
    // in one of the two the cut falls inside a character.
    std::string name;
    for (int i = 0; i < 100; ++i) {
        name += "\xc3\xa5";
    }
    for (const fs::path &folder : {s.root() / name / name, s.root() / ("a" + name) / name}) {
        fs::create_directories(folder);
        const auto r = mtd::readFile({folder.string(), 0, 10});
        EXPECT(std::holds_alternative<mtd::ControlError>(r));
        std::string bytes;
        EXPECT(mtd::encode(mtd::ControlReply(std::get<mtd::ControlError>(r)), bytes)); // Valid UTF-8.
    }
    EXPECT_EQ(std::string(protocol::utf8Prefix("a\xc3\xa5", 2)), std::string("a"));
    EXPECT_EQ(std::string(protocol::utf8Prefix("a\xc3\xa5", 3)), std::string("a\xc3\xa5"));
}

TEST_CASE("Reading in pieces, and the end; a folder is not a file") {
    TempDir s;
    std::string content;
    for (int i = 0; i < 20000; ++i) {
        content += char('a' + i % 26);
    }
    s.file("big.bin", content);
    std::string got;
    for (std::uint64_t offset = 0;;) {
        const auto r = mtd::readFile({(s.root() / "big.bin").string(), offset, mtd::kMaxFileChunk});
        const auto *data = std::get_if<mtd::FileData>(&r);
        EXPECT(data != nullptr);
        EXPECT_EQ(data->size, std::uint64_t(content.size()));
        if (data->data.empty()) {
            break;
        }
        got += data->data;
        offset += data->data.size();
    }
    EXPECT(got == content);
    EXPECT(std::holds_alternative<mtd::ControlError>(mtd::readFile({s.root().string(), 0, 10})));
    EXPECT(std::holds_alternative<mtd::ControlError>(mtd::readFile({(s.root() / "none").string(), 0, 10})));
}

TEST_CASE("Writing in pieces: nothing in place until the end; an existing file only when allowed") {
    TempDir s;
    const std::string path = (s.root() / "sent.txt").string();
    std::unique_ptr<mtd::Upload> u;
    EXPECT(ok(piece(u, path, 0, "hello ", true, false)));
    EXPECT(!fs::exists(path));
    const auto done = piece(u, path, 6, "world", false, true);
    EXPECT(ok(done) && std::get<mtd::FileWritten>(done).done && std::get<mtd::FileWritten>(done).size == 11);
    EXPECT(s.read("sent.txt") == "hello world");
    EXPECT(others(s.root(), {"sent.txt"}).empty());
    EXPECT(!u);
    EXPECT(((fs::status(path).permissions() & fs::perms::owner_read) != fs::perms::none));

    EXPECT(reason(piece(u, path, 0, "new", true, true)) == "exists");
    EXPECT(s.read("sent.txt") == "hello world");
    EXPECT(ok(piece(u, path, 0, "new", true, true, true)));
    EXPECT(s.read("sent.txt") == "new");
    const std::string empty = (s.root() / "empty").string();
    EXPECT(ok(piece(u, empty, 0, "", true, true)));
    EXPECT(fs::exists(empty) && fs::file_size(empty) == 0);
    EXPECT(others(s.root(), {"sent.txt", "empty"}).empty());
}

TEST_CASE("Two uploads to the same file never mix; without overwrite only the first in place stays") {
    TempDir s;
    const std::string path = (s.root() / "same.txt").string();
    std::unique_ptr<mtd::Upload> a, b;
    EXPECT(ok(piece(a, path, 0, "AAAA", true, false)));
    EXPECT(ok(piece(b, path, 0, "BBBB", true, false)));
    EXPECT(a->staging != b->staging);
    EXPECT(ok(piece(a, path, 4, "CCCC", false, true)));
    EXPECT(s.read("same.txt") == "AAAACCCC");
    EXPECT(reason(piece(b, path, 4, "DDDD", false, true)) == "exists"); // Created after b began.
    EXPECT(s.read("same.txt") == "AAAACCCC");
    EXPECT(!b);
    EXPECT(others(s.root(), {"same.txt"}).empty()); // b's staging file went with it.
    // With overwrite, the later one replaces it whole.
    EXPECT(ok(piece(a, path, 0, "1111", true, false, true)));
    EXPECT(ok(piece(b, path, 0, "2222", true, false, true)));
    EXPECT(ok(piece(b, path, 4, "22", false, true, true)));
    EXPECT(ok(piece(a, path, 4, "11", false, true, true)));
    EXPECT(s.read("same.txt") == "111111");
}

TEST_CASE("A file named like a staging file, and other uploads, are never touched") {
    TempDir s;
    s.file("x.txt.matterm-part", "keep me");
    s.file(".x.txt.matterm-abcdef", "me too");
    const std::string path = (s.root() / "x.txt").string();
    std::unique_ptr<mtd::Upload> a, b;
    EXPECT(ok(piece(a, path, 0, "one", true, false)));
    // Pieces that are not a's: unknown path, out of order, no begin on another connection.
    EXPECT(!reason(piece(b, path, 3, "zzz", false, false)).empty());
    EXPECT(!b);
    EXPECT(!reason(piece(b, (s.root() / "y.txt").string(), 0, "y", false, true)).empty());
    EXPECT(a && a->next == 3);
    // A new begin on b, and b closing, leave a alone.
    EXPECT(ok(piece(b, path, 0, "two", true, false)));
    b.reset();
    EXPECT(ok(piece(a, path, 3, "!", false, true)));
    EXPECT(s.read("x.txt") == "one!");
    EXPECT(s.read("x.txt.matterm-part") == "keep me");
    EXPECT(s.read(".x.txt.matterm-abcdef") == "me too");
    EXPECT(others(s.root(), {"x.txt", "x.txt.matterm-part", ".x.txt.matterm-abcdef"}).empty());
    // A piece out of order ends the upload and removes only its own file.
    EXPECT(ok(piece(a, path, 0, "abc", true, false, true)));
    EXPECT(reason(piece(a, path, 7, "x", false, true, true)) == "a piece out of order");
    EXPECT(!a);
    EXPECT(s.read("x.txt") == "one!");
    EXPECT(others(s.root(), {"x.txt", "x.txt.matterm-part", ".x.txt.matterm-abcdef"}).empty());
}

TEST_CASE("An upload in many pieces, and one left unfinished, which goes with its connection") {
    TempDir s;
    const std::string path = (s.root() / "big.bin").string();
    std::unique_ptr<mtd::Upload> u;
    std::string all;
    for (int i = 0; i < 20; ++i) {
        const std::string chunk(mtd::kMaxFileChunk, char('a' + i));
        EXPECT(ok(piece(u, path, all.size(), chunk, i == 0, i == 19)));
        all += chunk;
    }
    EXPECT(s.read("big.bin") == all);
    EXPECT(ok(piece(u, (s.root() / "half").string(), 0, "half", true, false)));
    EXPECT(others(s.root(), {"big.bin"}).size() == 1);
    u.reset(); // The connection closed.
    EXPECT(others(s.root(), {"big.bin"}).empty());
    EXPECT(!fs::exists(s.root() / "half"));
}

TEST_CASE("Through the daemon: the owner's control connection lists, reads and writes; the web's cannot") {
    TempDir s;
    s.file("notes.txt", "remember");
    Running r;
    EXPECT(r.started);
    DaemonClient c(r.path);
    EXPECT(c.sendControl(mtd::ControlHello{}));
    EXPECT(c.controlReply().has_value()); // The welcome.
    EXPECT(c.sendControl(mtd::ListFiles{s.root().string()}));
    const auto list = c.controlReply();
    EXPECT(list && std::holds_alternative<mtd::FileList>(*list));
    EXPECT(has(std::get<mtd::FileList>(*list).entries, "notes.txt", false));
    // Sent ahead without waiting: the replies come in order.
    EXPECT(c.sendControl(mtd::ReadFile{(s.root() / "notes.txt").string(), 0, 4}));
    EXPECT(c.sendControl(mtd::ReadFile{(s.root() / "notes.txt").string(), 4, 100}));
    const auto first = c.controlReply(), second = c.controlReply();
    EXPECT(first && std::get<mtd::FileData>(*first).data == "reme");
    EXPECT(second && std::get<mtd::FileData>(*second).data == "mber");
    mtd::WriteFile w;
    w.path = (s.root() / "from-phone.txt").string();
    w.begin = w.end = true;
    w.data = "hi";
    EXPECT(c.sendControl(w));
    const auto written = c.controlReply();
    EXPECT(written && std::holds_alternative<mtd::FileWritten>(*written));
    EXPECT(s.read("from-phone.txt") == "hi");
    EXPECT(c.sendControl(mtd::ReadFile{(s.root() / "none").string(), 0, 4}));
    const auto missing = c.controlReply();
    EXPECT(missing && std::holds_alternative<mtd::ControlError>(*missing) &&
           std::get<mtd::ControlError>(*missing).code == mtd::ControlErrorCode::FileFailed);

    {
        // A file half sent when the connection closes: its staging file goes with it.
        DaemonClient half(r.path);
        EXPECT(half.sendControl(mtd::ControlHello{}));
        EXPECT(half.controlReply().has_value());
        mtd::WriteFile begun;
        begun.path = (s.root() / "half.txt").string();
        begun.begin = true;
        begun.data = "half";
        EXPECT(half.sendControl(begun));
        const auto r1 = half.controlReply();
        EXPECT(r1 && std::holds_alternative<mtd::FileWritten>(*r1));
        EXPECT(others(s.root(), {"notes.txt", "from-phone.txt"}).size() == 1);
    }
    for (int i = 0; i < 100 && !others(s.root(), {"notes.txt", "from-phone.txt"}).empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT(others(s.root(), {"notes.txt", "from-phone.txt"}).empty());

    DaemonClient web(r.path);
    EXPECT(web.sendControl(mtd::ExposedHello{}));
    EXPECT(web.controlReply().has_value());
    EXPECT(web.sendControl(mtd::ReadFile{(s.root() / "notes.txt").string(), 0, 4}));
    const auto refused = web.controlReply();
    EXPECT(refused && std::holds_alternative<mtd::ControlError>(*refused));
    EXPECT(web.atEof());
}

TEST_SUIT_END
