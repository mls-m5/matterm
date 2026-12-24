#include "mls-unit-test/unittest.h"
#include "punycode.h"
#include "sshhost.h"

using frontend::asciiDestination;
using frontend::asciiHost;

TEST_SUIT_BEGIN(Punycode)

TEST_CASE("Labels with letters beyond ASCII become xn-- Punycode, the others stay") {
    EXPECT_EQ(asciiHost("bücher.example").value_or("?"), std::string("xn--bcher-kva.example"));
    EXPECT_EQ(asciiHost("münchen.de").value_or("?"), std::string("xn--mnchen-3ya.de"));
    EXPECT_EQ(asciiHost("räksmörgås.se").value_or("?"), std::string("xn--rksmrgs-5wao1o.se"));
    EXPECT_EQ(asciiHost("example.com").value_or("?"), std::string("example.com"));
    EXPECT_EQ(asciiHost("192.168.0.1").value_or("?"), std::string("192.168.0.1"));
}

TEST_CASE("Capitals are made small first, as DNS compares them") {
    EXPECT_EQ(asciiHost("Bücher.example").value_or("?"), std::string("xn--bcher-kva.example"));
    EXPECT_EQ(asciiHost("ÅÄÖ.se").value_or("?"), asciiHost("åäö.se").value_or("!"));
}

TEST_CASE("Not UTF-8, or a label too long, is no host") {
    EXPECT(!asciiHost("b\xfc" "cher.example"));
    EXPECT(!asciiHost(std::string(60, 'a') + "ö"));
}

TEST_CASE("A destination keeps its user and port") {
    EXPECT_EQ(asciiDestination("me@bücher.example:2222").value_or("?"),
              std::string("me@xn--bcher-kva.example:2222"));
    EXPECT_EQ(asciiDestination("bücher.example").value_or("?"), std::string("xn--bcher-kva.example"));
}

TEST_CASE("Host names with åäö are safe to hand on; bytes that are not UTF-8 are not") {
    EXPECT(frontend::safeSshHost("me@räksmörgås.se"));
    EXPECT(!frontend::safeSshHost("r\xe4ksm\xf6rg\xe5s.se"));
    EXPECT(!frontend::safeSshHost("-oProxyCommand=x"));
    EXPECT(!frontend::safeSshHost("a b"));
}

TEST_SUIT_END
