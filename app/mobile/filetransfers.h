#pragma once

// Files to and from the computer, in the phone app's palette (android/README.md, "Files"): the
// folder the shown terminal is in is listed (src/mobile/filesession.h, over the app's ssh
// connection); a file chosen there is fetched to where Android's picker says, and a file the
// picker gives is sent into a folder chosen there. On the desktop the picker is a typed path and
// the Downloads folder.
//
// The app (app/mobile/main.cpp) gives what it shares through Host, puts commands() into its
// palette and hands the chosen ones to run(); poll() runs from its frame loop.

#include "daemonsession.h"
#include "filesession.h"
#include "palette.h"
#include "uniquefd.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileTransfers {
public:
    struct Host {
        std::function<int()> openStream;          // To the daemon; -1 when not connected to it.
        std::function<std::string()> terminal;    // The id of the terminal shown, or empty.
        std::function<void(std::unique_ptr<mobile::ControlCall>)> call; // Kept until answered.
        std::function<void(std::function<void()>)> later; // Once no callback runs.
        std::function<void(const std::string &)> note;
        // The palette: a list of choices with a title, or one question.
        std::function<void(std::vector<mobile::Palette::Item>, const std::string &title)> show;
        std::function<void(const mobile::Palette::Item &)> ask;
        std::string downloads; // Desktop: where fetched files go without a Downloads folder.
    };

    explicit FileTransfers(Host host);

    // The palette's commands while a terminal is shown.
    void commands(std::vector<mobile::Palette::Item> &items) const;
    // A palette choice (its id, and the words after ':'): true when it was one of these.
    bool run(const std::string &id, const std::string &words);
    // From the frame loop: the transfers, and what Android's picker answered.
    void poll();
    // Everything stopped and forgotten (the connection went, or back to the list).
    void reset();

    // MattermActivity.nativeDocument, on Android's UI thread: the picker's answer for
    // android::kDocumentSend or kDocumentSave (fd -1: none, with the error in `name`, or nothing
    // when the owner cancelled); its size, -1 when unknown.
    static void picked(int purpose, int fd, std::string name, long long size);

private:
    mobile::FileSession *session();
    void filesAt(const std::string &folder, bool sending);
    void showListing(mobile::FileSession::Listing listing, bool sending);
    void progress(const std::string &what, std::uint64_t done, std::uint64_t total);
    void fetchInto(const std::string &path, int fd, const std::string &shownAs);
    void outgoing(int fd, const std::string &name, std::uint64_t size);
    void sendInto(const std::string &folder, bool replace);
    std::string relativeToListed(const std::string &folder, const std::string &name) const;
    void pickToSend();
    void sendLocalPath(const std::string &typed);
    void pickToSave(const std::string &remote);
    void takeDocuments();

    Host host_;
    std::unique_ptr<mobile::FileSession> session_;
    std::string listedFolder_;
    std::vector<std::string> listedPaths_;
    posix::UniqueFd outgoingFd_; // The file chosen to send, until a folder is chosen.
    std::string outgoingName_;
    std::uint64_t outgoingSize_ = 0;
    std::string replaceFolder_;
    std::string pendingFetch_; // Waits for the picker to say where.
    std::uint64_t progressAt_ = 0;
};
