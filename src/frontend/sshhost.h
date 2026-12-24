#pragma once

#include "punycode.h"

#include <string_view>

namespace frontend {
// Shared by saved hosts and the SSH tunnel: never accept options or shell text.
inline bool safeSshHost(std::string_view s) {
    if (s.empty() || s.size() > 1024 || s.front() == '-')
        return false;
    // Letters beyond ASCII (lasersköld.se) are allowed as valid UTF-8; what reaches ssh is the
    // Punycode form (asciiHost in punycode.h).
    if (!punycode::decodeUtf8(s)) {
        return false;
    }
    for (char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) {
            continue;
        }
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                           c == '-' || c == '+' || c == '@' || c == ':' ||
                           c == '%' || c == '[' || c == ']' || c == '=' ||
                           c == ',';
        if (!plain)
            return false;
    }
    return true;
}
} // namespace frontend
