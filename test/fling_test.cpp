#include "mls-unit-test/unittest.h"
#include "fling.h"

#include <cmath>

using frontend::Fling;

namespace {
// The rows a throw goes in total, stepped at 60 frames a second.
double throwDistance(Fling &fling) {
    double rows = 0;
    for (int i = 0; i < 600 && fling.active(); ++i) {
        rows += fling.step(1.0 / 60);
    }
    return rows;
}
} // namespace

TEST_SUIT_BEGIN(Fling)

TEST_CASE("A finger still moving when it lifts throws the scroll on, slowing down") {
    Fling fling;
    for (int i = 0; i < 6; ++i) {
        fling.moved(1.0, i * 0.016); // About 60 rows a second.
    }
    fling.released(5 * 0.016 + 0.01);
    EXPECT(fling.active());
    const double first = fling.step(1.0 / 60);
    EXPECT(first > 0.5 && first < 1.5);
    const double later = fling.step(1.0 / 60);
    EXPECT(later < first);
    const double rest = throwDistance(fling);
    EXPECT(rest > 5 && rest < 40); // speed / friction in all, about 21.
    EXPECT(!fling.active());
}

TEST_CASE("Up and down: the throw goes the way the finger went") {
    Fling fling;
    for (int i = 0; i < 6; ++i) {
        fling.moved(-1.0, i * 0.016);
    }
    fling.released(0.09);
    EXPECT(fling.step(1.0 / 60) < 0);
}

TEST_CASE("A finger that stopped before lifting throws nothing") {
    Fling fling;
    for (int i = 0; i < 6; ++i) {
        fling.moved(1.0, i * 0.016);
    }
    fling.released(0.08 + 0.2);
    EXPECT(!fling.active());
    EXPECT_EQ(fling.step(1.0 / 60), 0.0);
}

TEST_CASE("A slow drag and a tap throw nothing; a touch stops a throw") {
    Fling slow;
    slow.moved(0.1, 0.0);
    slow.moved(0.1, 0.05);
    slow.released(0.06);
    EXPECT(!slow.active());
    Fling tap;
    tap.released(0.0);
    EXPECT(!tap.active());
    Fling fast;
    for (int i = 0; i < 6; ++i) {
        fast.moved(2.0, i * 0.016);
    }
    fast.released(0.09);
    EXPECT(fast.active());
    fast.stop();
    EXPECT(!fast.active());
}

TEST_CASE("A wild flick is capped, and a long pause is not a long throw") {
    Fling fling;
    fling.moved(100, 0.0);
    fling.moved(100, 0.016);
    fling.released(0.02);
    const double step = fling.step(10.0); // The app was away for ten seconds.
    EXPECT(std::abs(step) <= 400 * 0.1 + 1e-9);
}

TEST_CASE("A slow drag whose finger rolls back as it lifts does not throw the view back") {
    Fling fling;
    for (int i = 0; i < 8; ++i) {
        fling.moved(0.08, i * 0.012); // About 7 rows a second, downwards.
    }
    fling.moved(-0.3, 0.1); // The finger rolls as it leaves the glass.
    fling.released(0.105);
    EXPECT(!fling.active() || fling.step(1.0 / 60) > 0);
    Fling back;
    for (int i = 0; i < 8; ++i) {
        back.moved(0.08, i * 0.012);
    }
    back.moved(-0.3, 0.1);
    back.released(0.105);
    EXPECT(!back.active());
}

TEST_CASE("Moves that came in together, without time between them, are not a fast throw") {
    Fling fling;
    for (int i = 0; i < 5; ++i) {
        fling.moved(0.2, 1.0); // All with the same time.
    }
    fling.released(1.005);
    EXPECT(!fling.active());
}

TEST_CASE("The speed is the slope of the drag, not its last jitter") {
    Fling fling;
    const double rows[] = {1.0, 1.2, 0.8, 1.1, 0.9, 1.0, 1.0};
    for (int i = 0; i < 7; ++i) {
        fling.moved(rows[i], i * 0.016); // About 62 rows a second.
    }
    fling.released(6 * 0.016 + 0.005);
    EXPECT(fling.active());
    const double first = fling.step(1.0 / 60);
    EXPECT(first > 0.6 && first < 1.3);
}

TEST_SUIT_END
