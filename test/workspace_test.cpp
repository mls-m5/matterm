#include "mls-unit-test/unittest.h"
#include "workspace.h"

#include <random>
#include <set>
#include <string>
#include <vector>

using namespace frontend;

namespace {

struct Fake {
    static int alive;
    std::string title;
    explicit Fake(std::string t = "") : title(std::move(t)) { ++alive; }
    Fake(const Fake &) = delete;
    Fake &operator=(const Fake &) = delete;
    ~Fake() { --alive; }
};
int Fake::alive = 0;

using Space = Workspace<Fake>;

struct Maker {
    int made = 0;
    bool fail = false;
    Space::Factory factory() {
        return [this]() -> std::unique_ptr<Fake> {
            if (fail) return nullptr;
            return std::make_unique<Fake>("p" + std::to_string(++made));
        };
    }
};

LayoutSpec bigSpec() {
    LayoutSpec s;
    s.area = {0, 0, 3000, 1500};
    s.cellWidth = 8;
    s.cellHeight = 16;
    s.dividerThickness = 6;
    return s;
}

std::vector<std::string> titles(const Space &w) {
    std::vector<std::string> out;
    for (const auto &i : w.tabInfos([](const Fake &f) { return f.title; })) out.push_back(i.title);
    return out;
}

} // namespace

TEST_SUIT_BEGIN(Workspace)

TEST_CASE("The first tab, new tabs after the active one, and selecting") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    EXPECT_EQ(w.tabCount(), std::size_t(0));
    EXPECT(w.apply(Command::NextTab) == Outcome::Ignored);
    EXPECT(w.apply(Command::SplitStacked) == Outcome::Ignored);
    EXPECT(w.apply(Command::ClosePane) == Outcome::Ignored);
    EXPECT(w.apply(Command::EvenOut) == Outcome::Ignored);
    EXPECT(w.apply(Command::NewTab) == Outcome::Done); // p1
    EXPECT(w.apply(Command::NewTab) == Outcome::Done); // p2
    EXPECT(w.apply(Command::SelectTab, 0) == Outcome::Done);
    EXPECT(w.apply(Command::NewTab) == Outcome::Done); // p3 goes after tab 0
    EXPECT_EQ(w.activeIndex(), std::size_t(1));
    EXPECT(titles(w) == (std::vector<std::string>{"p1", "p3", "p2"}));
    EXPECT(w.apply(Command::NextTab) == Outcome::Done);
    EXPECT_EQ(w.activeIndex(), std::size_t(2));
    EXPECT(w.apply(Command::NextTab) == Outcome::Done); // wraps
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT(w.apply(Command::PreviousTab) == Outcome::Done);
    EXPECT_EQ(w.activeIndex(), std::size_t(2));
    EXPECT(w.apply(Command::SelectTab, 2) == Outcome::Ignored); // already there
    EXPECT(w.apply(Command::SelectTab, 3) == Outcome::Ignored);
    EXPECT(w.apply(Command::SelectTab, -1) == Outcome::Ignored);
    const auto info = w.tabInfos([](const Fake &f) { return f.title; });
    EXPECT(info[2].active && !info[0].active && !info[1].active);
    EXPECT(info[0].id != info[1].id && info[1].id != info[2].id && info[0].id != 0);
}

TEST_CASE("A factory that fails changes nothing") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    m.fail = true;
    EXPECT(w.apply(Command::NewTab) == Outcome::Ignored);
    EXPECT(w.apply(Command::SplitSideBySide) == Outcome::Ignored);
    EXPECT_EQ(w.tabCount(), std::size_t(1));
    EXPECT_EQ(w.paneCount(), std::size_t(1));
    Space none(nullptr);
    EXPECT(none.apply(Command::NewTab) == Outcome::Ignored);
}

TEST_CASE("Splitting asks before it makes a pane") {
    Maker m;
    Space w(m.factory());
    LayoutSpec s = bigSpec();
    s.area = {0, 0, 200, 100}; // far too small for two panes
    w.setLayoutSpec(s);
    w.apply(Command::NewTab);
    EXPECT_EQ(m.made, 1);
    EXPECT(w.apply(Command::SplitSideBySide) == Outcome::Ignored);
    EXPECT(w.apply(Command::SplitStacked) == Outcome::Ignored);
    EXPECT_EQ(m.made, 1); // no process was started for the refused splits
    w.setLayoutSpec(bigSpec());
    for (int i = 0; i < 7; ++i) EXPECT(w.apply(i % 2 ? Command::SplitStacked : Command::SplitSideBySide) == Outcome::Done);
    EXPECT_EQ(m.made, 8);
    EXPECT(w.apply(Command::SplitSideBySide) == Outcome::Ignored); // eight is the limit
    EXPECT_EQ(m.made, 8);
    EXPECT_EQ(Fake::alive, 8);
}

TEST_CASE("Closing panes and tabs picks sensible neighbours and reports when empty") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab); // tab A
    w.apply(Command::SplitSideBySide);
    w.apply(Command::NewTab); // tab B
    w.apply(Command::NewTab); // tab C
    EXPECT_EQ(w.activeIndex(), std::size_t(2));
    EXPECT(w.apply(Command::CloseTab) == Outcome::Done); // last: previous becomes active
    EXPECT_EQ(w.activeIndex(), std::size_t(1));
    w.apply(Command::SelectTab, 0);
    // Closing the focused pane of tab A leaves one pane; closing that one closes the tab.
    EXPECT(w.apply(Command::ClosePane) == Outcome::Done);
    EXPECT_EQ(w.tabCount(), std::size_t(2));
    EXPECT_EQ(w.activeTab()->tree.size(), std::size_t(1));
    EXPECT(w.apply(Command::ClosePane) == Outcome::Done);
    EXPECT_EQ(w.tabCount(), std::size_t(1));
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT_EQ(Fake::alive, 1);
    EXPECT(w.apply(Command::ClosePane) == Outcome::Empty);
    EXPECT_EQ(w.tabCount(), std::size_t(0));
    EXPECT_EQ(Fake::alive, 0);
    EXPECT(w.apply(Command::NewTab) == Outcome::Done); // usable again
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT(w.apply(Command::CloseTab) == Outcome::Empty);
    EXPECT_EQ(Fake::alive, 0);
}

TEST_CASE("A pane in a hidden tab or the parked list can be closed where it is") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    const PaneId a = w.tab(0)->tree.ids()[0];
    const PaneId b = w.tab(0)->tree.ids()[1];
    w.apply(Command::NewTab); // tab 1 active, tab 0 hidden
    EXPECT(w.noteActivity(a));
    EXPECT(w.closePaneAnywhere(a) == Outcome::Done);
    EXPECT(!w.paneActivity(a));
    EXPECT_EQ(w.tab(0)->tree.size(), std::size_t(1));
    EXPECT_EQ(w.activeIndex(), std::size_t(1));
    EXPECT(w.closePaneAnywhere(b) == Outcome::Done); // last pane: the tab goes
    EXPECT_EQ(w.tabCount(), std::size_t(1));
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT_EQ(Fake::alive, 1);
    const PaneId c = w.focusedPaneId();
    w.apply(Command::NewTab);
    const PaneId d = w.focusedPaneId();
    w.park(c);
    EXPECT(w.closePaneAnywhere(c) == Outcome::Done);
    EXPECT_EQ(w.parkedCount(), std::size_t(0));
    EXPECT(w.closePaneAnywhere(c) == Outcome::Ignored);
    EXPECT(w.closePaneAnywhere(d) == Outcome::Empty);
    EXPECT_EQ(Fake::alive, 0);
}

TEST_CASE("Closing a tab before the active one keeps the active tab") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    for (int i = 0; i < 4; ++i) w.apply(Command::NewTab); // active is the last one, p4
    EXPECT(w.closeTabAt(0) == Outcome::Done);
    EXPECT_EQ(w.activeIndex(), std::size_t(2));
    EXPECT(titles(w) == (std::vector<std::string>{"p2", "p3", "p4"}));
    EXPECT_EQ(w.focusedPane()->title, std::string("p4"));
    EXPECT(w.closeTabAt(9) == Outcome::Ignored);
}

TEST_CASE("Focus commands move between panes by geometry") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    w.apply(Command::SplitStacked); // p1 | (p2 over p3), focus on p3
    EXPECT_EQ(w.focusedPane()->title, std::string("p3"));
    EXPECT(w.apply(Command::FocusUp) == Outcome::Done);
    EXPECT_EQ(w.focusedPane()->title, std::string("p2"));
    EXPECT(w.apply(Command::FocusUp) == Outcome::Ignored);
    EXPECT(w.apply(Command::FocusLeft) == Outcome::Done);
    EXPECT_EQ(w.focusedPane()->title, std::string("p1"));
    EXPECT(w.apply(Command::FocusLeft) == Outcome::Ignored);
    EXPECT(w.apply(Command::FocusRight) == Outcome::Done);
    EXPECT(w.apply(Command::FocusDown) == Outcome::Done);
    EXPECT_EQ(w.focusedPane()->title, std::string("p3"));
    // The layout of the active tab matches the tree.
    const Layout l = w.layoutActive();
    EXPECT_EQ(l.panes.size(), std::size_t(3));
    EXPECT_EQ(l.paneAt(1, 1), w.activeTab()->tree.ids()[0]);
    // Clicking a pane focuses it.
    EXPECT(w.focusPane(w.activeTab()->tree.ids()[0]) == Outcome::Done);
    EXPECT_EQ(w.focusedPane()->title, std::string("p1"));
    EXPECT(w.focusPane(w.focusedPaneId()) == Outcome::Ignored);
    EXPECT(w.focusPane(424242) == Outcome::Ignored);
}

TEST_CASE("Activity marks only hidden panes and clears when the tab is shown") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab); // pane 1
    w.apply(Command::SplitSideBySide); // pane 2, same tab
    w.apply(Command::NewTab); // pane 3, active
    const PaneId p1 = w.tab(0)->tree.ids()[0];
    const PaneId p2 = w.tab(0)->tree.ids()[1];
    const PaneId p3 = w.tab(1)->tree.ids()[0];
    EXPECT(!w.noteActivity(p3)); // visible
    EXPECT(!w.paneActivity(p3));
    EXPECT(w.noteActivity(p1)); // hidden
    EXPECT(!w.noteActivity(p1)); // already marked
    EXPECT(w.paneActivity(p1) && !w.paneActivity(p2));
    auto info = w.tabInfos([](const Fake &f) { return f.title; });
    EXPECT(info[0].activity && !info[1].activity);
    EXPECT(!w.noteActivity(12345));
    // Showing the tab clears it.
    w.apply(Command::SelectTab, 0);
    EXPECT(!w.paneActivity(p1));
    info = w.tabInfos([](const Fake &f) { return f.title; });
    EXPECT(!info[0].activity);
    // Ignoring a select of the same tab does not matter; other tab now hidden.
    EXPECT(w.noteActivity(p3));
    w.apply(Command::NextTab);
    EXPECT(!w.paneActivity(p3));
}

TEST_CASE("A parked pane keeps running, belongs to the list, and comes back") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    const PaneId a = w.tab(0)->tree.ids()[0];
    const PaneId b = w.tab(0)->tree.ids()[1];
    Fake *pa = w.pane(a);
    EXPECT(pa != nullptr);
    EXPECT(w.park(a) == Outcome::Done);
    EXPECT_EQ(Fake::alive, 2); // not destroyed
    EXPECT_EQ(w.parkedCount(), std::size_t(1));
    EXPECT(w.pane(a) == pa); // same object, found in the parked list
    EXPECT_EQ(w.tabOfPane(a), -1);
    EXPECT_EQ(w.tab(0)->tree.size(), std::size_t(1));
    EXPECT(w.park(a) == Outcome::Ignored); // already parked
    // Output of a parked pane is noted.
    EXPECT(w.noteActivity(a));
    EXPECT(w.paneActivity(a));
    // Bring it back next to the focused pane.
    EXPECT(w.unparkSplit(a, SplitDirection::Stacked) == Outcome::Done);
    EXPECT_EQ(w.parkedCount(), std::size_t(0));
    EXPECT_EQ(w.tab(0)->tree.size(), std::size_t(2));
    EXPECT(w.pane(a) == pa);
    // Parking the last pane of a tab closes the tab but keeps the pane.
    w.apply(Command::NewTab);
    const PaneId c = w.focusedPaneId();
    EXPECT(w.park(c) == Outcome::Done);
    EXPECT_EQ(w.tabCount(), std::size_t(1));
    EXPECT_EQ(Fake::alive, 3);
    EXPECT(w.unparkToNewTab(c) == Outcome::Done);
    EXPECT_EQ(w.tabCount(), std::size_t(2));
    EXPECT_EQ(w.focusedPaneId(), c);
    EXPECT(w.unparkToNewTab(c) == Outcome::Ignored);
    // Parking the only pane of the only tab: the workspace is empty, the pane lives.
    EXPECT(w.closeTabAt(1) == Outcome::Done);
    EXPECT(w.park(a) == Outcome::Done);
    EXPECT(w.park(b) == Outcome::Empty);
    EXPECT_EQ(Fake::alive, 2);
    EXPECT_EQ(w.parkedCount(), std::size_t(2));
    EXPECT(w.closeParked(a) == Outcome::Done);
    EXPECT_EQ(Fake::alive, 1);
    EXPECT(w.closeParked(a) == Outcome::Ignored);
}

TEST_CASE("A refused unpark leaves the pane parked") {
    Maker m;
    Space w(m.factory());
    LayoutSpec s = bigSpec();
    w.setLayoutSpec(s);
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    const PaneId a = w.tab(0)->tree.ids()[0];
    w.park(a);
    s.area = {0, 0, 200, 100};
    w.setLayoutSpec(s);
    EXPECT(w.unparkSplit(a, SplitDirection::SideBySide) == Outcome::Ignored);
    EXPECT_EQ(w.parkedCount(), std::size_t(1));
    EXPECT(w.pane(a) != nullptr);
    EXPECT_EQ(Fake::alive, 2);
}

TEST_CASE("Tabs can be moved and the active tab follows") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    for (int i = 0; i < 4; ++i) w.apply(Command::NewTab);
    w.apply(Command::SelectTab, 1); // p2
    EXPECT(w.moveTab(1, 3) == Outcome::Done);
    EXPECT(titles(w) == (std::vector<std::string>{"p1", "p3", "p4", "p2"}));
    EXPECT_EQ(w.activeIndex(), std::size_t(3));
    EXPECT(w.moveTab(0, 2) == Outcome::Done);
    EXPECT(titles(w) == (std::vector<std::string>{"p3", "p4", "p1", "p2"}));
    EXPECT_EQ(w.activeIndex(), std::size_t(3));
    EXPECT(w.moveTab(3, 0) == Outcome::Done);
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT(w.moveTab(1, 1) == Outcome::Ignored);
    EXPECT(w.moveTab(1, 9) == Outcome::Ignored);
    EXPECT_EQ(Fake::alive, 4);
}

TEST_CASE("A tab dropped on a pane takes its place; the pane moves to a tab "
          "where the dropped one was") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);          // tab 0: p1
    w.apply(Command::SplitSideBySide); // p1 | p2
    w.apply(Command::NewTab);          // tab 1: p3
    w.apply(Command::NewTab);          // tab 2: p4
    w.apply(Command::SplitStacked);    // p4 over p5
    w.focusPane(4);
    w.setUserTitle(2, "logs");
    w.select(0);
    EXPECT(w.noteActivity(5)); // a hidden pane of the dragged tab
    const TabId draggedId = w.tab(2)->id;
    const TabId otherId = w.tab(1)->id;
    Fake *p2 = w.pane(2);
    Fake *p4 = w.pane(4);
    EXPECT(w.canMergeTabIntoPane(2, 2));
    EXPECT(w.mergeTabIntoPane(2, 2) == Outcome::Done);
    EXPECT_EQ(Fake::alive, 5); // nothing closed, nothing made
    EXPECT_EQ(m.made, 5);
    EXPECT_EQ(w.tabCount(), std::size_t(3));
    EXPECT_EQ(w.activeIndex(), std::size_t(0));
    EXPECT(w.tab(0)->tree.ids() == (std::vector<PaneId>{1, 4, 5}));
    EXPECT_EQ(w.focusedPaneId(), PaneId(4)); // the dropped tab's focus
    EXPECT(w.pane(4) == p4);
    EXPECT(w.tab(0)->activity.empty()); // now visible
    // The pane that was there has a tab of its own where the dropped tab was.
    EXPECT_EQ(w.tab(1)->id, otherId);
    EXPECT(w.tab(2)->tree.ids() == (std::vector<PaneId>{2}));
    EXPECT(w.tab(2)->id != draggedId && w.indexOfTab(draggedId) < 0);
    EXPECT(w.userTitle(2).empty());
    EXPECT(w.pane(2) == p2);
    EXPECT(titles(w) == (std::vector<std::string>{"p4", "p3", "p2"}));
    // The dropped panes share what was p2's box.
    const Layout l = w.layoutActive();
    EXPECT_EQ(l.panes.size(), std::size_t(3));
    EXPECT_EQ(l.box(4)->rect.x, l.box(5)->rect.x);
    EXPECT(l.box(4)->rect.x > l.box(1)->rect.x);
    // Dropped on a pane of a hidden tab: that tab is shown, the activity mark
    // moves along.
    w.noteActivity(3);
    EXPECT(w.mergeTabIntoPane(2, 3) == Outcome::Done);
    EXPECT_EQ(w.activeIndex(), std::size_t(1));
    EXPECT(w.tab(1)->tree.ids() == (std::vector<PaneId>{2}));
    EXPECT(w.tab(2)->tree.ids() == (std::vector<PaneId>{3}));
    EXPECT(w.paneActivity(3));
    EXPECT_EQ(Fake::alive, 5);
}

TEST_CASE("Dropping a tab on a pane is refused on itself, beyond the pane "
          "limit and where it cannot fit") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);             // tab 0: p1
    w.apply(Command::NewTab);             // tab 1: p2
    EXPECT(!w.canMergeTabIntoPane(1, 2)); // its own pane
    EXPECT(w.mergeTabIntoPane(1, 2) == Outcome::Ignored);
    EXPECT(w.mergeTabIntoPane(5, 1) == Outcome::Ignored);  // no such tab
    EXPECT(w.mergeTabIntoPane(1, 99) == Outcome::Ignored); // no such pane
    for (int i = 0; i < 7; ++i)
        w.apply(i % 2 ? Command::SplitStacked
                      : Command::SplitSideBySide); // 8 panes
    EXPECT_EQ(w.tab(1)->tree.size(), kMaxPanesPerTab);
    w.select(0);
    w.apply(Command::SplitSideBySide);    // tab 0: p1 | p10
    EXPECT(!w.canMergeTabIntoPane(1, 1)); // 1 + 8 > 8
    EXPECT(w.mergeTabIntoPane(1, 1) == Outcome::Ignored);
    EXPECT_EQ(w.tab(1)->tree.size(), kMaxPanesPerTab);
    // A two-pane tab cannot squeeze into a pane smaller than its minimum.
    w.apply(Command::NewTab);       // tab 1: p11
    w.apply(Command::SplitStacked); // p11 over p12
    LayoutSpec small = bigSpec();
    small.area = {
        0, 0, 400, 150}; // one pane of 5 rows fits, two and a gutter do not
    w.setLayoutSpec(small);
    EXPECT(!w.canMergeTabIntoPane(1, 1));
    w.setLayoutSpec(bigSpec());
    EXPECT(w.canMergeTabIntoPane(1, 1));
    EXPECT_EQ(Fake::alive, 12);
}

TEST_CASE("Divider drag and even out go through the workspace") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    const Layout l = w.layoutActive();
    EXPECT(w.dragDivider(l.dividerSplits[0], 400, false) == Outcome::Done);
    EXPECT(w.layoutActive().panes[0].rect.w != l.panes[0].rect.w);
    EXPECT(w.apply(Command::EvenOut) == Outcome::Done);
    const Layout e = w.layoutActive();
    EXPECT(std::abs(e.panes[0].rect.w - e.panes[1].rect.w) <= 8 + 6);
}

TEST_CASE("Random commands keep every pane owned exactly once") {
    std::mt19937 rng(99);
    for (int round = 0; round < 25; ++round) {
        Maker m;
        const int aliveAtStart = Fake::alive;
        {
            Space w(m.factory());
            LayoutSpec s = bigSpec();
            s.area = {0, 0, 400 + int(rng() % 2600), 150 + int(rng() % 1300)};
            w.setLayoutSpec(s);
            std::set<const Fake *> seen;
            for (int step = 0; step < 150; ++step) {
                switch (rng() % 12) {
                case 0: w.apply(Command::NewTab); break;
                case 1: w.apply(Command::CloseTab); break;
                case 2: w.apply(Command::NextTab); break;
                case 3: w.apply(Command::SelectTab, int(rng() % 5)); break;
                case 4:
                case 5: w.apply(rng() % 2 ? Command::SplitSideBySide : Command::SplitStacked); break;
                case 6: w.apply(Command::ClosePane); break;
                case 7: w.apply(static_cast<Command>(int(Command::FocusLeft) + int(rng() % 4))); break;
                case 8:
                    if (w.focusedPaneId() != 0 && rng() % 2) w.park(w.focusedPaneId());
                    break;
                case 9: {
                    const auto parked = w.parkedIds();
                    if (!parked.empty()) {
                        const PaneId id = parked[rng() % parked.size()];
                        switch (rng() % 3) {
                        case 0: w.unparkToNewTab(id); break;
                        case 1: w.unparkSplit(id, SplitDirection::SideBySide); break;
                        default: w.closeParked(id); break;
                        }
                    }
                    break;
                }
                case 10: {
                    const PaneId id = w.focusedPaneId();
                    if (id != 0) w.noteActivity(id);
                    if (w.tabCount() > 1) w.noteActivity(w.tab((w.activeIndex() + 1) % w.tabCount())->tree.focus());
                    break;
                }
                default: w.apply(Command::EvenOut); break;
                }
                // Invariants: every live pane is reachable exactly once.
                std::set<PaneId> ids;
                std::size_t count = 0;
                w.forEachPane([&](PaneId id, Fake &f, bool) {
                    EXPECT(ids.insert(id).second);
                    EXPECT(&f == w.pane(id));
                    ++count;
                });
                EXPECT_EQ(count, w.paneCount());
                EXPECT_EQ(Fake::alive, aliveAtStart + int(count));
                if (w.tabCount() > 0) {
                    EXPECT(w.activeIndex() < w.tabCount());
                    EXPECT(w.activeTab()->tree.contains(w.focusedPaneId()));
                    for (std::size_t i = 0; i < w.tabCount(); ++i) EXPECT(!w.tab(i)->tree.empty());
                }
            }
        }
        EXPECT_EQ(Fake::alive, aliveAtStart);
    }
}

TEST_CASE("foldTabs gives every tab's shape in tab order") {
    Maker m;
    Space w(m.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    w.apply(Command::NewTab);
    const auto shapes = w.foldTabs<std::string>(
        [](PaneId, const Fake &f) { return f.title; },
        [](SplitDirection, double, std::string a, std::string b) { return "(" + a + "," + b + ")"; });
    EXPECT_EQ(shapes.size(), std::size_t(2));
    EXPECT_EQ(shapes[0], std::string("(p1,p2)"));
    EXPECT_EQ(shapes[1], std::string("p3"));
    EXPECT(w.setParentRatio(2, 0.3));  // Pane 2 is in the first tab, which is not active.
    EXPECT(!w.setParentRatio(3, 0.3)); // A single pane has no split above it.
    EXPECT(!w.setParentRatio(77, 0.3));
}

TEST_CASE("Atomic pane replacement preserves ID, split, focus and old ownership until commit") {
    Maker maker;
    Space w(maker.factory());
    w.setLayoutSpec(bigSpec());
    w.apply(Command::NewTab);
    w.apply(Command::SplitSideBySide);
    const auto target = w.focusedPaneId();
    auto *original = w.pane(target);
    const auto before = w.layoutActive();
    const auto tab = w.activeTab()->id;
    std::unique_ptr<Fake> absent;
    EXPECT(!w.replacePaneAnywhere(target, absent));
    EXPECT(w.pane(target) == original);
    auto staged = std::make_unique<Fake>("staged-ready");
    EXPECT(!w.replacePaneAnywhere(999999, staged));
    EXPECT(staged && w.pane(target) == original);
    auto old = w.replacePaneAnywhere(target, staged);
    EXPECT(old.get() == original && !staged);
    EXPECT(w.pane(target)->title == "staged-ready");
    EXPECT(w.focusedPaneId() == target && w.activeTab()->id == tab);
    const auto after = w.layoutActive();
    EXPECT(after.panes.size() == before.panes.size());
    for (std::size_t i = 0; i < before.panes.size(); ++i) {
        EXPECT(after.panes[i].pane == before.panes[i].pane);
        EXPECT(after.panes[i].rect.x == before.panes[i].rect.x);
        EXPECT(after.panes[i].rect.w == before.panes[i].rect.w);
    }
    // Hidden and parked targets use the same stable-ID operation.
    w.apply(Command::NewTab);
    auto hidden = std::make_unique<Fake>("hidden-ready");
    EXPECT(w.replacePaneAnywhere(target, hidden) != nullptr);
    EXPECT(w.activeIndex() == 1);
    w.park(target);
    auto parked = std::make_unique<Fake>("parked-ready");
    EXPECT(w.replacePaneAnywhere(target, parked) != nullptr);
    EXPECT(w.pane(target)->title == "parked-ready");
}
TEST_SUIT_END
