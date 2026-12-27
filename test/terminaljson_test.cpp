#include "mls-unit-test/unittest.h"
#include "terminaljson.h"

TEST_SUIT_BEGIN(TerminalJson)

TEST_CASE("The list is one terminal per line, keys in order, unknown fields null") {
    EXPECT_EQ(frontend::terminalsJson({}), std::string("[]\n"));
    frontend::ScriptTerminal named;
    named.id = "ab";
    named.name = "pis-app-main";
    named.attached = true;
    named.pid = 42;
    named.cwd = "/home/x";
    named.command = {"claude", "--resume"};
    frontend::ScriptTerminal bare;
    bare.id = "cd";
    EXPECT_EQ(frontend::terminalsJson({named, bare}),
              std::string("[\n"
                          "{\"id\":\"ab\",\"name\":\"pis-app-main\",\"attached\":true,\"pid\":42,\"cwd\":\"/home/x\","
                          "\"command\":[\"claude\",\"--resume\"]},\n"
                          "{\"id\":\"cd\",\"name\":null,\"attached\":false,\"pid\":null,\"cwd\":null,\"command\":[]}\n"
                          "]\n"));
    EXPECT_EQ(frontend::terminalNames({named, bare}), std::string("pis-app-main\n"));
}

TEST_CASE("Strings escape quotes, backslashes and control characters, and keep UTF-8") {
    EXPECT_EQ(frontend::jsonString("a\"b\\c"), std::string("\"a\\\"b\\\\c\""));
    EXPECT_EQ(frontend::jsonString("x\ny\tz\x1b\x7f"), std::string("\"x\\ny\\tz\\u001b\\u007f\""));
    EXPECT_EQ(frontend::jsonString("lasersköld"), std::string("\"lasersköld\""));
}

TEST_SUIT_END
