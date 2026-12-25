#include "mls-unit-test/unittest.h"
#include "tidy.h"

namespace {
mtd::Version v(std::uint16_t additive, std::uint16_t breaking = 3) {
    mtd::Version version;
    version.breaking = breaking;
    version.additive = additive;
    return version;
}
mtd::DaemonSeen seen(const std::string &socket, mtd::Version version, std::uint32_t pid, std::uint32_t sessions,
                     std::uint32_t clients = 0) {
    return {socket, version, pid, sessions, clients};
}
} // namespace

TEST_SUIT_BEGIN(DaemonTidy)

TEST_CASE("Nothing running: a new daemon, nothing else") {
    const auto plan = mtd::planTidy({}, v(8));
    EXPECT(plan.use.empty() && plan.takeOverFrom.empty() && plan.stop.empty() && plan.left.empty());
}

TEST_CASE("This version runs alone: used as it is") {
    const auto plan = mtd::planTidy({seen("/s/8", v(8), 10, 3)}, v(8));
    EXPECT_EQ(plan.use, std::string("/s/8"));
}

TEST_CASE("Older daemons with terminals are gathered into a new one; empty ones are stopped") {
    const auto plan = mtd::planTidy({seen("/s/6", v(6), 6, 2), seen("/s/7", v(7), 7, 1), seen("/s/5", v(5), 5, 0),
                                     seen("/s/7b", v(7), 7, 1)},
                                    v(8));
    EXPECT(plan.use.empty());
    EXPECT_EQ(plan.takeOverFrom, std::string("/s/7")); // The newest first.
    EXPECT(plan.alsoTakeOver == std::vector<std::string>{"/s/6"}); // /s/7b is /s/7's (same pid).
    EXPECT(plan.stop == std::vector<std::string>{"/s/5"});
}

TEST_CASE("This version runs beside an old one with terminals: a new one takes both over") {
    const auto plan = mtd::planTidy({seen("/s/8", v(8), 10, 3), seen("/s/7", v(7), 7, 1)}, v(8));
    EXPECT_EQ(plan.takeOverFrom, std::string("/s/8"));
    EXPECT(plan.alsoTakeOver == std::vector<std::string>{"/s/7"});
}

TEST_CASE("Too old to hand over: left when it has terminals, used when it is all there is") {
    auto plan = mtd::planTidy({seen("/s/8", v(8), 10, 3), seen("/s/4", v(4), 4, 2)}, v(8));
    EXPECT_EQ(plan.use, std::string("/s/8"));
    EXPECT_EQ(plan.left.size(), std::size_t(1));
    plan = mtd::planTidy({seen("/s/4", v(4), 4, 2)}, v(8));
    EXPECT_EQ(plan.use, std::string("/s/4"));
    plan = mtd::planTidy({seen("/s/old", v(0, 2), 4, 2)}, v(8)); // Another breaking version.
    EXPECT(plan.use.empty() && plan.left.size() == 1);
}

TEST_CASE("A newer daemon is left alone, and so are the old ones then") {
    const auto plan = mtd::planTidy({seen("/s/9", v(9), 9, 1), seen("/s/7", v(7), 7, 1)}, v(8));
    EXPECT_EQ(plan.use, std::string("/s/9"));
    EXPECT(plan.takeOverFrom.empty());
    EXPECT_EQ(plan.left.size(), std::size_t(1));
}

TEST_CASE("An old daemon with a client but no terminals is not stopped under it") {
    const auto plan = mtd::planTidy({seen("/s/7", v(7), 7, 0, 1)}, v(8));
    EXPECT(plan.stop.empty());
    EXPECT_EQ(plan.takeOverFrom, std::string("/s/7"));
}

TEST_SUIT_END
