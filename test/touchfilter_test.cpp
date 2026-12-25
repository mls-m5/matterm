#include "mls-unit-test/unittest.h"
#include "touchfilter.h"

#include "fling.h"

#include <cmath>
#include <cstdio>
#include <string>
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
// No step back and forth by more than `pixels`.
bool steady(const std::vector<double> &out, double pixels) {
    for (std::size_t i = 2; i < out.size(); ++i) {
        const double a = out[i - 1] - out[i - 2], b = out[i] - out[i - 1];
        if (a * b < 0 && std::abs(a) > pixels && std::abs(b) > pixels) {
            return false;
        }
    }
    return true;
}
} // namespace

TEST_SUIT_BEGIN(TouchFilter)

TEST_CASE("A slow drag is followed position by position (from where the first one was)") {
    const std::vector<double> ys{600, 606, 611, 617, 624, 630, 637, 645, 650, 650};
    const auto out = through(ys);
    EXPECT(out.size() >= ys.size() - 3);
    EXPECT(steady(out, 1));
    EXPECT(std::abs((out.back() - out.front()) - (650 - 606)) < 3);
}

TEST_CASE("A touch put down too far (the same fault) does not move the view when it is put right") {
    // Put down at 456, the finger really at 405, then moving on downwards.
    const auto out = through({456, 405, 422, 447, 519, 466, 473, 489});
    EXPECT(!out.empty() && std::abs(out.front() - 456) < 30); // Not back to 405 first.
    EXPECT(steady(out, 10));
}

TEST_CASE("Positions an eighth too far are not followed: one, two in a row, every other (recorded)") {
    auto out = through({595.2, 603.0, 611.6, 616.8, 623.8, 629.9, 721.3, 651.2, 662.3, 670.3, 766.9, 687.4});
    EXPECT(steady(out, 10));
    EXPECT(std::abs(out.back() - 687.4) < 5);
    out = through({473.1, 489.4, 498.8, 503.6, 572.8, 579.6, 521.4, 525.9, 535.0, 537.5});
    EXPECT(steady(out, 10));
    out = through({1053, 1077, 1100, 1124, 1290, 1156, 1318, 1183, 1199, 1215, 1228, 1239});
    EXPECT(steady(out, 10));
    EXPECT(std::abs(out.back() - 1239) < 5);
    out = through({783, 799, 812, 821, 804, 918, 822, 827, 939, 945, 842, 849, 855});
    EXPECT(steady(out, 25));
}

TEST_CASE("A position at the edge far from the finger is not followed, also several in a row") {
    auto out = through({1050, 1060, 1069, 0, 1083.9, 1095.7, 1100, 1100});
    EXPECT(steady(out, 10));
    for (const double y : out) {
        EXPECT(y > 1000);
    }
    out = through({1340, 1350, 1363.3, 1528, 1528, 1528, 1385.7, 1390.8});
    EXPECT(steady(out, 10));
    for (const double y : out) {
        EXPECT(y < 1400);
    }
}

TEST_CASE("One much nearer the top counts only when the next agrees") {
    auto out = through({1380, 1386, 1391, 1397, 1403, 1140, 1415, 1420});
    for (const double y : out) {
        EXPECT(y > 1300);
    }
    out = through({900, 905, 910, 700, 690, 680, 670}); // Really moved: followed from the second.
    EXPECT(out.back() < out.front() - 150);
}

TEST_CASE("A fast move is followed without delay, in either direction") {
    auto out = through({300, 305, 310, 400, 490, 580, 670, 760, 850});
    EXPECT(out.back() - out[out.size() - 2] > 80); // At full speed by the end.
    out = through({1200, 1150, 1080, 1000, 910, 820, 730});
    EXPECT(out[out.size() - 2] - out.back() > 80);
}

TEST_CASE("Dragging to the edge reaches it") {
    const auto out = through({1480, 1490, 1500, 1510, 1520, 1528});
    EXPECT(out.back() - out.front() > 25);
}

TEST_CASE("Four slow scrolls recorded on a phone with the fault: no step back and forth, throws thrown") {
    // test/data/touch/phone-*.txt: "d|m|u time y edge" per finger event, from the app's scroll record.
    int throws = 0;
    for (int n = 1; n <= 4; ++n) {
        const std::string path = std::string(MATTERM_TEST_DATA) + "/touch/phone-" + std::to_string(n) + ".txt";
        FILE *file = std::fopen(path.c_str(), "r");
        EXPECT(file != nullptr);
        frontend::TouchFilter filter;
        frontend::Fling fling;
        std::vector<double> out;
        char kind[4];
        double t = 0, y = 0;
        int edge = 0;
        while (file && std::fscanf(file, "%3s %lf %lf %d", kind, &t, &y, &edge) == 4) {
            if (kind[0] == 'd') {
                filter.down(y);
                fling.stop();
                out = {y};
            }
            else if (kind[0] == 'm') {
                if (const auto kept = filter.move(y, edge != 0)) {
                    fling.moved((*kept - out.back()) / 43, t);
                    out.push_back(*kept);
                }
            }
            else {
                EXPECT(steady(out, 10));
                fling.released(t);
                throws += fling.active();
            }
        }
        if (file) {
            std::fclose(file);
        }
    }
    EXPECT(throws >= 5);
}

TEST_SUIT_END
