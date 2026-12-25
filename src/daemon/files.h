#pragma once

// The daemon's side of the file messages (control.h, 1.3.8): listing a folder, reading a piece of
// a file, writing a piece of a file being sent. Plain POSIX calls, run by the daemon as its user;
// each request stands alone (nothing is kept open between them). Unit-tested on a scratch folder.

#include "control.h"

#include <string>
#include <variant>
#include <vector>

namespace mtd {

// The FileList replies for `folder`, each small enough for one frame: the last has more = false.
// An error (not a folder, no permission) is the reason in `error` and no replies.
std::vector<FileList> listFiles(const std::string &folder, std::string &error);

// The answer to one ReadFile or WriteFile: the reply, or a ControlError FileFailed.
std::variant<FileData, ControlError> readFile(const ReadFile &request);
std::variant<FileWritten, ControlError> writeFile(const WriteFile &request);

} // namespace mtd
