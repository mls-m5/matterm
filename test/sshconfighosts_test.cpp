#include "mls-unit-test/unittest.h"
#include "sshconfighosts.h"

using frontend::sshConfigHosts;
using Hosts = std::vector<std::string>;

namespace {
// The test macros print what they compare: a list as one string.
std::string join(const std::vector<std::string> &list) {
    std::string out;
    for (const auto &item : list) {
        out += (out.empty() ? "" : ",") + item;
    }
    return out;
}
} // namespace

TEST_SUIT_BEGIN(SshConfigHosts)

TEST_CASE("Host aliases in order, patterns and repeats left out") {
    const auto hosts = sshConfigHosts("# my computers\n"
                                      "Host work\n"
                                      "    HostName 10.0.0.2\n"
                                      "    User me\n"
                                      "host  home  laptop\n"
                                      "Host *.example.org !bad ?x\n"
                                      "Host work\n"
                                      "Host *\n"
                                      "    ServerAliveInterval 15\n");
    EXPECT_EQ(join(hosts), join(Hosts{"work", "home", "laptop"}));
}

TEST_CASE("Keyword with '=', quotes, tabs and Windows line ends") {
    EXPECT_EQ(join(sshConfigHosts("Host=jump\r\n\tHOST \"box\"\tother\r\n")), join(Hosts{"jump", "box", "other"}));
}

TEST_CASE("Names ssh would read as an option or that have odd characters are left out") {
    EXPECT_EQ(join(sshConfigHosts("Host -oProxyCommand=x ok a;b\n")), join(Hosts{"ok"}));
}

TEST_CASE("Match blocks and other keywords give no hosts") {
    EXPECT(sshConfigHosts("Match host foo\n  User x\nHostName bar\n").empty());
}

TEST_CASE("Include adds the hosts of the files it names, in place") {
    std::vector<std::string> asked;
    const auto include = [&](const std::string &pattern) {
        asked.push_back(pattern);
        return pattern == "config.d/*" ? std::vector<std::string>{"Host inner\n", "Host second first\n"}
                                       : std::vector<std::string>{};
    };
    EXPECT_EQ(join(sshConfigHosts("Host first\nInclude config.d/* missing\nHost last\n", include)),
              join(Hosts{"first", "inner", "second", "last"}));
    EXPECT_EQ(join(asked), join(Hosts{"config.d/*", "missing"}));
}

TEST_CASE("An Include that includes itself stops") {
    const auto include = [](const std::string &) { return std::vector<std::string>{"Host loop\nInclude self\n"}; };
    EXPECT_EQ(join(sshConfigHosts("Include self\n", include)), join(Hosts{"loop"}));
}

TEST_SUIT_END
