// Runs a fuzz target (LLVMFuzzerTestOneInput) without libFuzzer: a fixed
// number of inputs made from random bytes and the target's own tokens, from a
// seed, so that the targets run as ordinary tests with any compiler (and under
// the sanitizers). With clang and -DMATTERM_FUZZ=ON the same targets are linked
// against libFuzzer instead and this file is not used. See test/fuzz/README.md.
//
//   <target> [inputs] [seed]      files given instead are run as they are
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size);
// What the target's input is usually made of.
extern const char *const kFuzzTokens[];
extern const std::size_t kFuzzTokenCount;

namespace {
struct Random {
    std::uint64_t state;
    std::uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return std::uint32_t(state >> 33);
    }
};

bool isNumber(const char *text) {
    if (!*text) {
        return false;
    }
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
    }
    return true;
}
} // namespace

int main(int argc, char **argv) {
    if (argc > 1 && !isNumber(argv[1])) {
        for (int i = 1; i < argc; ++i) {
            std::ifstream file(argv[i], std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
            LLVMFuzzerTestOneInput(
                reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
        }
        std::printf("%d file(s) run\n", argc - 1);
        return 0;
    }
    const long inputs = argc > 1 ? std::atol(argv[1]) : 20000;
    Random random{argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1};
    std::vector<std::uint8_t> input;
    for (long n = 0; n < inputs; ++n) {
        input.clear();
        const std::size_t parts = 1 + random.next() % 40;
        for (std::size_t i = 0; i < parts; ++i) {
            const auto kind = random.next() % 10;
            if (kind < 5 && kFuzzTokenCount > 0) {
                const std::string token = kFuzzTokens[random.next() % kFuzzTokenCount];
                input.insert(input.end(), token.begin(), token.end());
            }
            else if (kind < 8) {
                input.push_back(std::uint8_t(random.next()));
            }
            else if (kind == 8) {
                // A run, long enough to pass a limit now and then.
                const std::size_t length = random.next() % (random.next() % 8 == 0 ? 1500 : 40);
                input.insert(input.end(), length, std::uint8_t(random.next()));
            }
            else if (!input.empty()) {
                // Repeat something earlier.
                const std::size_t from = random.next() % input.size();
                const std::size_t length = 1 + random.next() % (input.size() - from);
                const std::vector<std::uint8_t> copy(input.begin() + std::ptrdiff_t(from),
                                                     input.begin() + std::ptrdiff_t(from + length));
                input.insert(input.end(), copy.begin(), copy.end());
            }
        }
        LLVMFuzzerTestOneInput(input.data(), input.size());
    }
    std::printf("%ld input(s) run\n", inputs);
    return 0;
}
