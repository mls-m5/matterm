// matterm's own messages are shown over a terminal, never written into it: a
// program's screen and cursor stay where the program put them (a stalled Claude
// Code session must not find its cursor moved after a reconnect).
#include "mls-unit-test/unittest.h"
#include "notice.h"
#include "terminalview.h"

#include <string>
#include <vector>

using frontend::Notices;
using frontend::NoticeOverlay;
using frontend::TerminalView;

namespace {

class Link final : public TerminalLink {
public:
    void setEvents(Events e) override { events = std::move(e); }
    bool sendInput(std::string_view) override { return true; }
    void resize(int, int, int, int) override {}
    void close() override {}
    Events events;
};

// The model's cells and cursor, to compare before and after.
std::string snapshot(const TerminalModel &model) {
    std::string text;
    for (std::size_t y = 0; y < model.rows(); ++y) {
        for (std::size_t x = 0; x < model.columns(); ++x) {
            text += char(model.cell(x, y).codePoint < 128 ? model.cell(x, y).codePoint : '?');
        }
        text += '\n';
    }
    const auto c = model.cursor();
    return text + "cursor " + std::to_string(c.column) + "," + std::to_string(c.row);
}

TerminalView::Config config() {
    TerminalView::Config c;
    c.columns = 40;
    c.rows = 6;
    return c;
}

std::string rowText(const RenderFrame &frame, std::size_t y) {
    std::string text;
    const auto row = frame.cells.row(y);
    for (std::size_t x = 0; x < frame.cells.columns(); ++x) {
        const auto c = row.data()[x].codePoint;
        text += char(c < 128 ? c : '?');
    }
    return text;
}

} // namespace

TEST_SUIT_BEGIN(Notice)

TEST_CASE("A note on a live terminal leaves the program's screen and cursor alone") {
    Link link;
    TerminalView view(config());
    view.attach(link);
    link.events.output("claude> thinking\x1b[2;5H");
    const auto before = snapshot(view.model());
    view.note("reconnecting to the daemon");
    EXPECT_EQ(snapshot(view.model()), before);
    EXPECT(view.notices().visible() == std::optional<std::string>("reconnecting to the daemon"));
    EXPECT_EQ(view.notices().log().size(), std::size_t(1));
}

TEST_CASE("A lost connection is said over the terminal; reattaching takes it away") {
    Link link, again; // Before the view, which lets go of them when it goes.
    TerminalView view(config());
    view.attach(link);
    link.events.output("output\x1b[3;7H");
    const auto before = snapshot(view.model());
    link.events.closed("the daemon went away");
    EXPECT(view.ended());
    EXPECT_EQ(snapshot(view.model()), before);
    const auto shown = view.notices().visible();
    EXPECT(shown && shown->find("disconnected: the daemon went away") != std::string::npos);
    view.attach(again); // Resumed from where its output stopped.
    EXPECT(!view.notices().visible());
    EXPECT_EQ(snapshot(view.model()), before);
}

TEST_CASE("A program that ended still gets its line in the terminal") {
    Link link;
    TerminalView view(config());
    view.attach(link);
    link.events.output("done\r\n");
    link.events.exited(3, 0);
    EXPECT(snapshot(view.model()).find("[process exited: 3]") != std::string::npos);
    view.note("Press Enter to close this pane");
    EXPECT(snapshot(view.model()).find("[Press Enter to close this pane]") != std::string::npos);
}

TEST_CASE("A passing note goes after a few seconds, a lasting one stays") {
    Notices notices;
    notices.post("short", 10.0);
    EXPECT(notices.visible(11.0) == std::optional<std::string>("short"));
    EXPECT(!notices.visible(10.0 + Notices::kShowSeconds + 0.1));
    notices.post("lasting", 20.0, true);
    EXPECT(notices.visible(100.0) == std::optional<std::string>("lasting"));
    notices.clearLasting();
    EXPECT(!notices.visible(100.0));
    EXPECT_EQ(notices.log().size(), std::size_t(2));
    for (int i = 0; i < 200; ++i) {
        notices.post("n" + std::to_string(i), 30.0);
    }
    EXPECT_EQ(notices.log().size(), Notices::kLogSize);
}

TEST_CASE("The overlay draws over the frame's top right in reverse video, not into the model") {
    Link link;
    TerminalView view(config());
    view.attach(link);
    link.events.output("first row of text");
    auto frame = view.model().frame(16);
    const auto modelRow = rowText(frame, 0);
    NoticeOverlay overlay;
    overlay.apply(frame, "hello");
    const auto shown = rowText(frame, 0);
    EXPECT_EQ(shown.substr(shown.size() - 8, 7), std::string(" hello ")); // A column of margin.
    EXPECT_EQ(shown.substr(0, 17), std::string("first row of text"));
    const auto cell = frame.cells.row(0).data()[frame.cells.columns() - 3];
    EXPECT((std::uint16_t(cell.attributes) & std::uint16_t(CellAttribute::Inverse)) != 0);
    // The model itself is unchanged.
    auto again = view.model().frame(16);
    EXPECT_EQ(rowText(again, 0), modelRow);
    // A long note wraps onto the next rows, at most three.
    overlay.apply(frame, std::string(100, 'x'));
    EXPECT(rowText(frame, 1).find("xxxx") != std::string::npos);
    EXPECT(rowText(frame, 2).find("xxxx") != std::string::npos);
    EXPECT(rowText(frame, 3).find("xxxx") == std::string::npos);
}

TEST_SUIT_END
