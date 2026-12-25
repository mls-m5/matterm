#include "mls-unit-test/unittest.h"
#include "scrollrecord.h"

TEST_SUIT_BEGIN(ScrollRecord)

TEST_CASE("Records fingers, scrolls and changed frames as JSON; nothing while off") {
    frontend::ScrollRecord r;
    r.finger(1, 'd', 100);
    EXPECT_EQ(r.size(), std::size_t(0));
    r.start(40, 2.5);
    r.finger(1.25, 'm', 101.5);
    r.scrolled(1.26, "drag", 0.0375);
    r.frame(1.27, 3.0375, 3.01, -12.5, 7);
    r.frame(1.28, 3.0375, 3.01, -12.5, 7); // The same frame again: not kept.
    r.frame(1.29, 3.0375, 3.0375, -1.5, 7);
    EXPECT_EQ(r.size(), std::size_t(4));
    const auto json = r.json();
    EXPECT(json.find("\"cellHeight\":40") != std::string::npos);
    EXPECT(json.find("\"pixelsPerWindowUnit\":2.5") != std::string::npos);
    EXPECT(json.find("[\"F\",1.25,\"m\",101.5,0,0,0.000000,0]") != std::string::npos);
    EXPECT(json.find("[\"S\",1.26,\"drag\",0.0375]") != std::string::npos);
    EXPECT(json.find("[\"V\",1.27,3.0375,3.01,-12.5,7]") != std::string::npos);
    r.stop();
    r.finger(2, 'u', 0);
    EXPECT_EQ(r.size(), std::size_t(4));
}

TEST_CASE("Only the newest rows are kept") {
    frontend::ScrollRecord r;
    r.start(10, 1);
    for (std::size_t i = 0; i < frontend::ScrollRecord::kMaxRows + 10; ++i) {
        r.finger(double(i), 'm', 0);
    }
    EXPECT_EQ(r.size(), frontend::ScrollRecord::kMaxRows);
    EXPECT(r.json().find("[\"F\",9,") == std::string::npos);
    EXPECT(r.json().find("[\"F\",10,") != std::string::npos);
}

TEST_SUIT_END
