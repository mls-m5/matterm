#pragma once

// The daemon's side of the file messages (control.h, 1.3.8): listing a folder, reading a piece of
// a file, writing a piece of a file being sent. Plain POSIX calls, run by the daemon as its user.
// Listing and reading stand alone; a file being sent is an Upload the connection owns from `begin`
// to `end`. Unit-tested on a scratch folder.

#include "control.h"
#include "uniquefd.h"

#include <cstdint>
#include <memory>

#include <string>
#include <variant>
#include <vector>

namespace mtd {

// The FileList replies for `folder`, each small enough for one frame: the last has more = false.
// An error (not a folder, no permission) is the reason in `error` and no replies.
std::vector<FileList> listFiles(const std::string &folder, std::string &error);

// The answer to one ReadFile or WriteFile: the reply, or a ControlError FileFailed.
std::variant<FileData, ControlError> readFile(const ReadFile &request);

// A file being sent on one connection: its own staging file, made afresh (mkstemp) beside the
// destination as ".NAME.matterm-XXXXXX", so that two uploads to the same file, or a file that
// happens to have such a name, never share or truncate one. Going away (the connection closed,
// a failure, a new `begin` on the same connection) removes the staging file it made, nothing else.
struct Upload {
    std::string path;    // The destination.
    std::string staging; // Empty once published.
    posix::UniqueFd fd;
    std::uint64_t next = 0; // Bytes written: the offset the next piece must have.
    bool overwrite = false;

    Upload() = default;
    Upload(const Upload &) = delete;
    Upload &operator=(const Upload &) = delete;
    ~Upload();
};

// One WriteFile on a connection whose upload in progress is `upload` (null: none). `begin` starts
// a new one (ending the connection's earlier one); later pieces must name the same path and come
// in order; `end` puts the file in place: when `overwrite` is not set, never over a file that is
// there by then (renameat2 RENAME_NOREPLACE, else link). A refused piece ends the upload.
std::variant<FileWritten, ControlError> writeFile(const WriteFile &request, std::unique_ptr<Upload> &upload);

} // namespace mtd
