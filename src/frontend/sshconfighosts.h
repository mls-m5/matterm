#pragma once

// The hosts named in the user's ssh configuration (~/.ssh/config and the files it Includes), for
// "Connect to server": each `Host` alias without a pattern can be connected to by its name, since
// matterm hands the name to ssh, which applies the configuration (HostName, User, ProxyJump...).
// sshConfigHosts() reads only the text and is unit-tested; readSshConfigHosts() reads the files.

#include "sshhost.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <glob.h>
#endif

namespace frontend {

namespace sshconfig {
inline std::string lower(std::string_view text) {
    std::string out(text);
    for (auto &c : out) {
        c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

// The words of a line as ssh reads them: blanks separate, double quotes group, `#` starts a
// comment; the keyword may also end with `=` ("Host=a b").
inline std::vector<std::string> words(std::string_view line) {
    std::vector<std::string> out;
    std::string word;
    bool quoted = false, any = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            quoted = !quoted;
            any = true;
        }
        else if (!quoted && c == '#' && !any) {
            break;
        }
        else if (!quoted && (c == ' ' || c == '\t' || c == '\r' || (c == '=' && out.empty()))) {
            if (any) {
                out.push_back(word);
                word.clear();
                any = false;
            }
        }
        else {
            word += c;
            any = true;
        }
    }
    if (any) {
        out.push_back(word);
    }
    return out;
}
} // namespace sshconfig

// Host aliases in the order written, each once; patterns (`*`, `?`, negated `!`) and names ssh
// would not take as a destination are left out. `include` is asked for the text of each file an
// Include line names (a path as written: the caller resolves `~` and globs) and returns them.
inline std::vector<std::string> sshConfigHosts(
    std::string_view text,
    const std::function<std::vector<std::string>(const std::string &)> &include = {},
    int depth = 0) {
    std::vector<std::string> hosts;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        const auto parts = sshconfig::words(line);
        if (parts.empty()) {
            continue;
        }
        const auto keyword = sshconfig::lower(parts[0]);
        if (keyword == "host") {
            for (std::size_t i = 1; i < parts.size(); ++i) {
                const auto &name = parts[i];
                if (name.find_first_of("*?!") == std::string::npos && safeSshHost(name) &&
                    std::find(hosts.begin(), hosts.end(), name) == hosts.end()) {
                    hosts.push_back(name);
                }
            }
        }
        else if (keyword == "include" && include && depth < 8) {
            for (std::size_t i = 1; i < parts.size(); ++i) {
                for (const auto &file : include(parts[i])) {
                    for (auto &name : sshConfigHosts(file, include, depth + 1)) {
                        if (std::find(hosts.begin(), hosts.end(), name) == hosts.end()) {
                            hosts.push_back(std::move(name));
                        }
                    }
                }
            }
        }
    }
    return hosts;
}

// ~/.ssh/config of this user, with its Includes (relative paths are in ~/.ssh, as for ssh).
// Empty when there is none or it cannot be read.
inline std::vector<std::string> readSshConfigHosts() {
#ifdef _WIN32
    return {};
#else
    const char *home = std::getenv("HOME");
    if (!home || !*home) {
        return {};
    }
    const std::string dir = std::string(home) + "/.ssh/";
    const auto read = [](const std::string &path) {
        std::ifstream in(path);
        std::ostringstream text;
        if (in) {
            text << in.rdbuf();
        }
        return text.str();
    };
    const auto include = [&](const std::string &pattern) {
        std::string path = pattern;
        if (path.rfind("~/", 0) == 0) {
            path = std::string(home) + path.substr(1);
        }
        else if (path.empty() || path.front() != '/') {
            path = dir + path;
        }
        std::vector<std::string> texts;
        glob_t found{};
        if (::glob(path.c_str(), 0, nullptr, &found) == 0) {
            for (std::size_t i = 0; i < found.gl_pathc && texts.size() < 64; ++i) {
                texts.push_back(read(found.gl_pathv[i]));
            }
        }
        ::globfree(&found);
        return texts;
    };
    return sshConfigHosts(read(dir + "config"), include);
#endif
}

} // namespace frontend
