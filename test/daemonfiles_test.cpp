#include "daemonfixture.h"
#include "files.h"
#include "mls-unit-test/unittest.h"

#include <fstream>
#include <sstream>

namespace {
namespace fs = std::filesystem;

struct Scratch {
    fs::path root;
    Scratch() {
        std::string t = (fs::temp_directory_path() / "mtfXXXXXX").string();
        root = ::mkdtemp(t.data());
    }
    ~Scratch() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void file(const std::string &relative, const std::string &content) const {
        fs::create_directories((root / relative).parent_path());
        std::ofstream(root / relative, std::ios::binary) << content;
    }
    std::string read(const std::string &relative) const {
        std::ifstream in(root / relative, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }
};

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
    Scratch s;
    s.file("b.txt", "bb");
    s.file("src/main.cpp", "int main() {}");
    s.file("src/deep/x.h", "x");
    s.file(".git/HEAD", "ref");
    s.file("node_modules/pkg/index.js", "js");
    s.file(".env", "secret=1");
    fs::create_directory_symlink(s.root / "src", s.root / "loop");
    std::string error;
    const auto replies = mtd::listFiles(s.root.string(), error);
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
    EXPECT(mtd::listFiles((s.root / "b.txt").string(), error).empty());
    EXPECT(!error.empty());
}

TEST_CASE("A large listing comes in several replies that each fit a frame") {
    Scratch s;
    for (int i = 0; i < 1500; ++i) {
        s.file("many/file-with-a-rather-long-name-" + std::to_string(i) + ".txt", "");
    }
    std::string error;
    const auto replies = mtd::listFiles(s.root.string(), error);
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
    Scratch s;
    const std::string longName(180, 'n');
    for (int i = 0; i < 2000; ++i) {
        s.file("deep/" + longName + std::to_string(i), "");
    }
    std::string error;
    const auto replies = mtd::listFiles(s.root.string(), error);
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
    EXPECT(c.sendControl(mtd::ListFiles{s.root.string()}));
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
    Scratch s;
    // Folders named with 'å' (two bytes), deep enough to be cut, and once more one byte longer:
    // in one of the two the cut falls inside a character.
    std::string name;
    for (int i = 0; i < 100; ++i) {
        name += "\xc3\xa5";
    }
    for (const fs::path folder : {s.root / name / name, s.root / ("a" + name) / name}) {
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
    Scratch s;
    std::string content;
    for (int i = 0; i < 20000; ++i) {
        content += char('a' + i % 26);
    }
    s.file("big.bin", content);
    std::string got;
    for (std::uint64_t offset = 0;;) {
        const auto r = mtd::readFile({(s.root / "big.bin").string(), offset, mtd::kMaxFileChunk});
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
    EXPECT(std::holds_alternative<mtd::ControlError>(mtd::readFile({s.root.string(), 0, 10})));
    EXPECT(std::holds_alternative<mtd::ControlError>(mtd::readFile({(s.root / "none").string(), 0, 10})));
}

TEST_CASE("Writing in pieces: nothing in place until the end; an existing file only when allowed") {
    Scratch s;
    const std::string path = (s.root / "sent.txt").string();
    mtd::WriteFile w;
    w.path = path;
    w.begin = true;
    w.data = "hello ";
    EXPECT(std::holds_alternative<mtd::FileWritten>(mtd::writeFile(w)));
    EXPECT(!fs::exists(path));
    w.begin = false;
    w.offset = 6;
    w.end = true;
    w.data = "world";
    const auto done = mtd::writeFile(w);
    EXPECT(std::holds_alternative<mtd::FileWritten>(done) && std::get<mtd::FileWritten>(done).done);
    EXPECT(s.read("sent.txt") == "hello world");
    EXPECT(!fs::exists(path + ".matterm-part"));

    mtd::WriteFile again;
    again.path = path;
    again.begin = again.end = true;
    again.data = "new";
    const auto refused = mtd::writeFile(again);
    EXPECT(std::holds_alternative<mtd::ControlError>(refused) &&
           std::get<mtd::ControlError>(refused).reason == "exists");
    EXPECT(s.read("sent.txt") == "hello world");
    again.overwrite = true;
    EXPECT(std::holds_alternative<mtd::FileWritten>(mtd::writeFile(again)));
    EXPECT(s.read("sent.txt") == "new");
    mtd::WriteFile empty;
    empty.path = (s.root / "empty").string();
    empty.begin = empty.end = true;
    EXPECT(std::holds_alternative<mtd::FileWritten>(mtd::writeFile(empty)));
    EXPECT(fs::exists(empty.path) && fs::file_size(empty.path) == 0);
}

TEST_CASE("Through the daemon: the owner's control connection lists, reads and writes; the web's cannot") {
    Scratch s;
    s.file("notes.txt", "remember");
    Running r;
    EXPECT(r.started);
    DaemonClient c(r.path);
    EXPECT(c.sendControl(mtd::ControlHello{}));
    EXPECT(c.controlReply().has_value()); // The welcome.
    EXPECT(c.sendControl(mtd::ListFiles{s.root.string()}));
    const auto list = c.controlReply();
    EXPECT(list && std::holds_alternative<mtd::FileList>(*list));
    EXPECT(has(std::get<mtd::FileList>(*list).entries, "notes.txt", false));
    // Sent ahead without waiting: the replies come in order.
    EXPECT(c.sendControl(mtd::ReadFile{(s.root / "notes.txt").string(), 0, 4}));
    EXPECT(c.sendControl(mtd::ReadFile{(s.root / "notes.txt").string(), 4, 100}));
    const auto first = c.controlReply(), second = c.controlReply();
    EXPECT(first && std::get<mtd::FileData>(*first).data == "reme");
    EXPECT(second && std::get<mtd::FileData>(*second).data == "mber");
    mtd::WriteFile w;
    w.path = (s.root / "from-phone.txt").string();
    w.begin = w.end = true;
    w.data = "hi";
    EXPECT(c.sendControl(w));
    const auto written = c.controlReply();
    EXPECT(written && std::holds_alternative<mtd::FileWritten>(*written));
    EXPECT(s.read("from-phone.txt") == "hi");
    EXPECT(c.sendControl(mtd::ReadFile{(s.root / "none").string(), 0, 4}));
    const auto missing = c.controlReply();
    EXPECT(missing && std::holds_alternative<mtd::ControlError>(*missing) &&
           std::get<mtd::ControlError>(*missing).code == mtd::ControlErrorCode::FileFailed);

    DaemonClient web(r.path);
    EXPECT(web.sendControl(mtd::ExposedHello{}));
    EXPECT(web.controlReply().has_value());
    EXPECT(web.sendControl(mtd::ReadFile{(s.root / "notes.txt").string(), 0, 4}));
    const auto refused = web.controlReply();
    EXPECT(refused && std::holds_alternative<mtd::ControlError>(*refused));
    EXPECT(web.atEof());
}

TEST_SUIT_END
