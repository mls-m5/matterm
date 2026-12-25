#pragma once

// A folder of its own for a test, removed with everything in it at the end.

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

struct TempDir {
    std::string path;
    explicit TempDir(const std::string &prefix = "matterm-test") {
        std::string t = (std::filesystem::temp_directory_path() / (prefix + "-XXXXXX")).string();
        path = ::mkdtemp(t.data()) ? t : std::string();
    }
    ~TempDir() {
        std::error_code ignored;
        if (!path.empty()) {
            std::filesystem::remove_all(path, ignored);
        }
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;

    std::filesystem::path root() const {
        return path;
    }
    // Writes `content` to `relative` (its folders made first).
    void file(const std::string &relative, const std::string &content) const {
        std::filesystem::create_directories((root() / relative).parent_path());
        std::ofstream(root() / relative, std::ios::binary) << content;
    }
    std::string read(const std::string &relative) const {
        std::ifstream in(root() / relative, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }
};
