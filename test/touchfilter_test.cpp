#include "mls-unit-test/unittest.h"
#include "touchfilter.h"

#include <vector>

namespace {
// Feeds `ys` (an edge is 0 or 1528, as SDL clamps) and returns what came through.
std::vector<double> through(const std::vector<double> &ys) {
    frontend::TouchFilter f;
    f.down(ys.front());
    std::vector<double> out;
    for (std::size_t i = 1; i < ys.size(); ++i) {
        if (const auto y = f.move(ys[i], ys[i] <= 0 || ys[i] >= 1528)) {
            out.push_back(*y);
        }
    }
    return out;
}
bool contains(const std::vector<double> &v, double y) {
    for (const double x : v) {
        if (x == y) {
            return true;
        }
    }
    return false;
}
} // namespace

TEST_SUIT_BEGIN(TouchFilter)

TEST_CASE("A slow drag keeps every position") {
    const std::vector<double> ys{600, 606, 611, 617, 624, 630, 637, 645, 650};
    EXPECT_EQ(through(ys).size(), ys.size() - 1);
}

TEST_CASE("One position an eighth too far is dropped (recorded on a phone)") {
    const auto out = through({595.2, 603.0, 611.6, 616.8, 623.8, 629.9, 721.3, 651.2, 662.3, 670.3, 766.9, 687.4});
    EXPECT(!contains(out, 721.3));
    EXPECT(!contains(out, 766.9));
    EXPECT(contains(out, 651.2) && contains(out, 687.4));
}

TEST_CASE("A position at the edge far from the finger is dropped, also several in a row") {
    auto out = through({1050, 1060, 1069, 0, 1083.9, 1095.7});
    EXPECT(!contains(out, 0) && contains(out, 1083.9));
    out = through({1340, 1350, 1363.3, 1528, 1528, 1528, 1385.7, 1390.8});
    EXPECT(!contains(out, 1528) && contains(out, 1385.7));
}

TEST_CASE("A real fast move gets through, one position late") {
    const auto out = through({300, 305, 310, 400, 490, 580, 670});
    EXPECT(!contains(out, 400)); // Held back, then agreed with:
    EXPECT(contains(out, 490) && contains(out, 580) && contains(out, 670));
}

TEST_CASE("Dragging to the edge reaches it") {
    const auto out = through({1480, 1490, 1500, 1510, 1520, 1528});
    EXPECT(contains(out, 1528));
}

TEST_SUIT_END
