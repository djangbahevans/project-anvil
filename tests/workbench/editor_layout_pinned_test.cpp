// The pinned tabs of a group: the first tabs, which stay at its left, as VS Code's pinned editors.
#include "anvil/workbench/editor_layout.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <string>
#include <vector>

using namespace anvil::workbench;
using anvil::core::Uri;
using nlohmann::json;

namespace {

Uri doc(const std::string& name) {
    return Uri{"file", "", "/work/" + name, "", ""};
}

GroupId id(std::uint32_t value) {
    return GroupId{value};
}

using Names = std::vector<std::string>;

Names tabs_of(const EditorGroup& group) {
    Names result;
    for (const Uri& uri : group.tabs) {
        result.push_back(uri.path.substr(6));
    }
    return result;
}

class Recorder : public EditorLayout::Observer {
public:
    void tabs_changed(GroupId group) override {
        events.push_back("tabs " + std::to_string(static_cast<unsigned>(group)));
    }
    void pinned_changed(GroupId group) override {
        events.push_back("pinned " + std::to_string(static_cast<unsigned>(group)));
    }
    void preview_changed(GroupId group) override {
        events.push_back("preview " + std::to_string(static_cast<unsigned>(group)));
    }
    std::vector<std::string> events;
};

class PinnedTest : public ::testing::Test {
protected:
    void SetUp() override {
        layout_.add_observer(&recorder_);
    }

    void open(GroupId group, std::initializer_list<const char*> files) {
        for (const char* file : files) {
            ASSERT_TRUE(layout_.open(group, doc(file)).has_value());
        }
        recorder_.events.clear();
    }

    Names tabs(GroupId group) const {
        return tabs_of(*layout_.group(group));
    }

    std::size_t pinned(GroupId group) const {
        return layout_.group(group)->pinned;
    }

    std::size_t position_of(GroupId group, const char* name) const {
        const auto& tabs = layout_.group(group)->tabs;
        return static_cast<std::size_t>(std::ranges::find(tabs, doc(name)) - tabs.begin());
    }

    std::string active(GroupId group) const {
        const EditorGroup& state = *layout_.group(group);
        return state.tabs[*state.active].path.substr(6);
    }

    void expect_consistent() {
        EXPECT_EQ(layout_.find_inconsistency(), std::nullopt);
    }

    EditorLayout layout_;
    Recorder recorder_;
};

TEST_F(PinnedTest, ATabIsNotPinnedWhenItOpens) {
    open(id(1), {"a", "b"});
    EXPECT_EQ(pinned(id(1)), 0U);
}

TEST_F(PinnedTest, PinningATabMovesItAfterThePinnedTabs) {
    open(id(1), {"a", "b", "c", "d"});
    EXPECT_TRUE(layout_.pin(id(1), 3));
    EXPECT_EQ(tabs(id(1)), (Names{"d", "a", "b", "c"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    EXPECT_TRUE(layout_.pin(id(1), 3));
    EXPECT_EQ(tabs(id(1)), (Names{"d", "c", "a", "b"}));
    EXPECT_EQ(pinned(id(1)), 2U);
    expect_consistent();
}

TEST_F(PinnedTest, PinningTheTabRightAfterThePinnedOnesMovesNothing) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    recorder_.events.clear();
    EXPECT_TRUE(layout_.pin(id(1), 1));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "c"}));
    EXPECT_EQ(pinned(id(1)), 2U);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"pinned 1"}));
}

TEST_F(PinnedTest, PinningAPinnedTabChangesNothing) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 1);
    recorder_.events.clear();
    EXPECT_TRUE(layout_.pin(id(1), 0));
    EXPECT_EQ(tabs(id(1)), (Names{"b", "a"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    EXPECT_TRUE(recorder_.events.empty());
}

TEST_F(PinnedTest, UnpinningATabMovesItBeforeTheTabsThatAreNotPinned) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 3);
    layout_.pin(id(1), 3);
    ASSERT_EQ(tabs(id(1)), (Names{"d", "c", "a", "b"}));
    EXPECT_TRUE(layout_.unpin(id(1), 0));
    EXPECT_EQ(tabs(id(1)), (Names{"c", "d", "a", "b"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    EXPECT_TRUE(layout_.unpin(id(1), 0));
    EXPECT_EQ(tabs(id(1)), (Names{"c", "d", "a", "b"}));
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, UnpinningATabThatIsNotPinnedChangesNothing) {
    open(id(1), {"a", "b"});
    EXPECT_TRUE(layout_.unpin(id(1), 1));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b"}));
    EXPECT_TRUE(recorder_.events.empty());
}

TEST_F(PinnedTest, PinAndUnpinRefuseATabThatDoesNotExist) {
    open(id(1), {"a"});
    EXPECT_FALSE(layout_.pin(id(1), 1));
    EXPECT_FALSE(layout_.unpin(id(1), 1));
    EXPECT_FALSE(layout_.pin(id(9), 0));
    EXPECT_FALSE(layout_.unpin(id(9), 0));
}

TEST_F(PinnedTest, PinningAndUnpinningKeepTheActiveTab) {
    open(id(1), {"a", "b", "c"});
    layout_.activate(id(1), 1);
    layout_.pin(id(1), 2);
    EXPECT_EQ(active(id(1)), "b");
    layout_.pin(id(1), 0);
    EXPECT_EQ(active(id(1)), "b");
    layout_.unpin(id(1), 0);
    EXPECT_EQ(active(id(1)), "b");
    layout_.pin(id(1), position_of(id(1), "b"));
    EXPECT_EQ(active(id(1)), "b");
    expect_consistent();
}

TEST_F(PinnedTest, PinningTheActiveTabLeavesTheOrderOfUseAlone) {
    open(id(1), {"a", "b", "c"});
    layout_.activate(id(1), 0);
    layout_.pin(id(1), 2);
    EXPECT_EQ(layout_.group(id(1))->recent, (std::vector<Uri>{doc("a"), doc("c"), doc("b")}));
}

TEST_F(PinnedTest, PinningAPreviewTabKeepsIt) {
    open(id(1), {"a", "b"});
    layout_.open_preview(id(1), doc("c"));
    recorder_.events.clear();
    layout_.pin(id(1), 2);
    EXPECT_EQ(layout_.group(id(1))->preview, std::nullopt);
    EXPECT_EQ(tabs(id(1)), (Names{"c", "a", "b"}));
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"tabs 1", "preview 1", "pinned 1"}));
    expect_consistent();
}

TEST_F(PinnedTest, APinnedTabIsNotReplacedByAPreview) {
    open(id(1), {"a", "b"});
    layout_.open_preview(id(1), doc("c"));
    layout_.pin(id(1), 2);
    layout_.open_preview(id(1), doc("d"));
    layout_.open_preview(id(1), doc("e"));
    EXPECT_EQ(tabs(id(1)), (Names{"c", "e", "a", "b"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    expect_consistent();
}

TEST_F(PinnedTest, ANewTabOpensAfterThePinnedTabsWhenTheActiveOneIsPinned) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.activate(id(1), 0);
    layout_.open(id(1), doc("d"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "d", "c"}));
    EXPECT_EQ(pinned(id(1)), 2U);
}

TEST_F(PinnedTest, ANewPreviewOpensAfterThePinnedTabs) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.activate(id(1), 0);
    layout_.open_preview(id(1), doc("d"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "d", "c"}));
    EXPECT_EQ(layout_.group(id(1))->preview, doc("d"));
    expect_consistent();
}

TEST_F(PinnedTest, ANewTabOpensAtTheEndWhenEveryTabIsPinned) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.activate(id(1), 0);
    layout_.open(id(1), doc("c"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "c"}));
}

TEST_F(PinnedTest, ShowingADocumentThatIsNotOpenPlacesItAfterThePinnedTabs) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.activate(id(1), 0);
    layout_.show(doc("c"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "c"}));
    EXPECT_EQ(pinned(id(1)), 2U);
}

TEST_F(PinnedTest, ClosingAPinnedTabLeavesOneFewer) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.close_tab(id(1), 0);
    EXPECT_EQ(tabs(id(1)), (Names{"b", "c"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    layout_.close_tab(id(1), 1);
    EXPECT_EQ(pinned(id(1)), 1U);
    layout_.close_tab(id(1), 0);
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, MovingAPinnedTabAmongThePinnedOnesKeepsItPinned) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 0, id(1), 1);
    EXPECT_EQ(tabs(id(1)), (Names{"b", "a", "c"}));
    EXPECT_EQ(pinned(id(1)), 2U);
}

TEST_F(PinnedTest, MovingAPinnedTabPastThePinnedOnesUnpinsIt) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 0, id(1), 3);
    EXPECT_EQ(tabs(id(1)), (Names{"b", "c", "d", "a"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    layout_.move_tab(id(1), 0, id(1), 2);
    EXPECT_EQ(tabs(id(1)), (Names{"c", "d", "b", "a"}));
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, MovingAPinnedTabJustPastThePinnedOnesUnpinsIt) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 1, id(1), 2);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "c", "b"}));
    EXPECT_EQ(pinned(id(1)), 1U);
}

TEST_F(PinnedTest, MovingATabAmongThePinnedOnesPinsIt) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 3, id(1), 1);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "d", "b", "c"}));
    EXPECT_EQ(pinned(id(1)), 3U);
    layout_.move_tab(id(1), 3, id(1), 0);
    EXPECT_EQ(tabs(id(1)), (Names{"c", "a", "d", "b"}));
    EXPECT_EQ(pinned(id(1)), 4U);
    expect_consistent();
}

TEST_F(PinnedTest, MovingATabToTheFirstPositionAfterThePinnedOnesDoesNotPinIt) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 3, id(1), 2);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "d", "c"}));
    EXPECT_EQ(pinned(id(1)), 2U);
}

TEST_F(PinnedTest, MovingATabAmongTheOthersLeavesThePinnedOnesAlone) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 0);
    layout_.move_tab(id(1), 1, id(1), 3);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "c", "d", "b"}));
    EXPECT_EQ(pinned(id(1)), 1U);
    EXPECT_EQ(active(id(1)), "d");
}

TEST_F(PinnedTest, MovingAPreviewTabAmongThePinnedOnesKeepsIt) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 0);
    layout_.open_preview(id(1), doc("c"));
    layout_.move_tab(id(1), 2, id(1), 0);
    EXPECT_EQ(tabs(id(1)), (Names{"c", "a", "b"}));
    EXPECT_EQ(pinned(id(1)), 2U);
    EXPECT_EQ(layout_.group(id(1))->preview, std::nullopt);
    expect_consistent();
}

TEST_F(PinnedTest, MovingAPreviewTabPastThePinnedOnesLeavesItAPreview) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 0);
    layout_.open_preview(id(1), doc("c"));
    layout_.move_tab(id(1), 2, id(1), 1);
    EXPECT_EQ(layout_.group(id(1))->preview, doc("c"));
    expect_consistent();
}

TEST_F(PinnedTest, APinnedTabMovedToAnotherGroupStaysPinnedAtTheEndOfItsPinnedTabs) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y", "z"});
    layout_.pin(id(1), 0);
    layout_.pin(second, 0);
    recorder_.events.clear();
    layout_.move_tab(id(1), 0, second, 9);
    EXPECT_EQ(tabs(second), (Names{"x", "a", "y", "z"}));
    EXPECT_EQ(pinned(second), 2U);
    EXPECT_EQ(tabs(id(1)), (Names{"b"}));
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, APinnedTabMovedToAnotherGroupKeepsAPositionAmongItsPinnedTabs) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y", "z"});
    layout_.pin(id(1), 0);
    layout_.pin(second, 0);
    layout_.pin(second, 1);
    layout_.move_tab(id(1), 0, second, 1);
    EXPECT_EQ(tabs(second), (Names{"x", "a", "y", "z"}));
    EXPECT_EQ(pinned(second), 3U);
}

TEST_F(PinnedTest, APinnedTabMovedToAGroupWithoutPinnedTabsIsPinnedThere) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y"});
    layout_.pin(id(1), 0);
    layout_.move_tab(id(1), 0, second, 9);
    EXPECT_EQ(tabs(second), (Names{"a", "x", "y"}));
    EXPECT_EQ(pinned(second), 1U);
}

TEST_F(PinnedTest, ATabMovedAmongThePinnedTabsOfAnotherGroupIsPinnedThere) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y", "z"});
    layout_.pin(second, 0);
    layout_.pin(second, 1);
    layout_.move_tab(id(1), 1, second, 1);
    EXPECT_EQ(tabs(second), (Names{"x", "b", "y", "z"}));
    EXPECT_EQ(pinned(second), 3U);
    expect_consistent();
}

TEST_F(PinnedTest, ATabMovedPastThePinnedTabsOfAnotherGroupIsNotPinned) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y", "z"});
    layout_.pin(second, 0);
    layout_.pin(second, 1);
    layout_.move_tab(id(1), 1, second, 2);
    EXPECT_EQ(tabs(second), (Names{"x", "y", "b", "z"}));
    EXPECT_EQ(pinned(second), 2U);
    layout_.move_tab(id(1), 0, second, 9);
    EXPECT_EQ(tabs(second), (Names{"x", "y", "b", "z", "a"}));
    EXPECT_EQ(pinned(second), 2U);
}

TEST_F(PinnedTest, APinnedTabMovedToAGroupThatHasItPinsTheTabThere) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "b"});
    layout_.pin(id(1), 1);
    layout_.move_tab(id(1), 0, second, 0);
    EXPECT_EQ(tabs(second), (Names{"b", "x"}));
    EXPECT_EQ(pinned(second), 1U);
    EXPECT_EQ(tabs(id(1)), (Names{"a"}));
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, ATabThatIsNotPinnedMovedToAGroupThatHasItLeavesItPinned) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"b", "x"});
    layout_.pin(second, 0);
    layout_.move_tab(id(1), 1, second, 1);
    EXPECT_EQ(tabs(second), (Names{"b", "x"}));
    EXPECT_EQ(pinned(second), 1U);
}

TEST_F(PinnedTest, ASplitThatCopiesTheActiveTabDoesNotPinIt) {
    open(id(1), {"a"});
    layout_.pin(id(1), 0);
    const auto second = *layout_.split(id(1), Direction::right, SplitContent::copy_active);
    EXPECT_EQ(tabs(second), (Names{"a"}));
    EXPECT_EQ(pinned(second), 0U);
    EXPECT_EQ(pinned(id(1)), 1U);
}

TEST_F(PinnedTest, ReplacingADocumentKeepsItsTabPinned) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 1);
    layout_.replace_document(doc("b"), doc("c"));
    EXPECT_EQ(tabs(id(1)), (Names{"c", "a"}));
    EXPECT_EQ(pinned(id(1)), 1U);
}

TEST_F(PinnedTest, ReplacingADocumentWithOneThatIsOpenDropsThePinnedTab) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 1);
    layout_.replace_document(doc("b"), doc("a"));
    EXPECT_EQ(tabs(id(1)), (Names{"a"}));
    EXPECT_EQ(pinned(id(1)), 0U);
    expect_consistent();
}

TEST_F(PinnedTest, RetainingTabsCountsTheOnesThatStayPinned) {
    open(id(1), {"a", "b", "c", "d"});
    layout_.pin(id(1), 0);
    layout_.pin(id(1), 1);
    layout_.pin(id(1), 2);
    ASSERT_EQ(tabs(id(1)), (Names{"a", "b", "c", "d"}));
    const EditorLayout kept =
        layout_.retained([](const Uri& uri) { return uri.path != "/work/b"; });
    EXPECT_EQ(tabs_of(*kept.group(id(1))), (Names{"a", "c", "d"}));
    EXPECT_EQ(kept.group(id(1))->pinned, 2U);
    EXPECT_EQ(kept.find_inconsistency(), std::nullopt);
}

TEST_F(PinnedTest, TheTabsOfAGroupThatMergesIntoAnotherAreNotPinned) {
    const auto second = *layout_.split(id(1), Direction::right);
    open(id(1), {"a", "b"});
    open(second, {"x", "y"});
    layout_.pin(id(1), 1);
    layout_.pin(second, 0);
    layout_.apply_layout(Orientation::horizontal, {});
    ASSERT_EQ(layout_.group_ids().size(), 1U);
    const GroupId only = layout_.group_ids().front();
    EXPECT_EQ(tabs(only), (Names{"b", "a", "x", "y"}));
    EXPECT_EQ(pinned(only), 1U);
    expect_consistent();
}

TEST_F(PinnedTest, ObserversAreToldWhenThePinnedTabsChangeAndNotOtherwise) {
    open(id(1), {"a", "b"});
    layout_.pin(id(1), 1);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"tabs 1", "pinned 1"}));
    recorder_.events.clear();
    layout_.activate(id(1), 1);
    layout_.pin(id(1), 0);
    EXPECT_TRUE(recorder_.events.empty());
    layout_.unpin(id(1), 0);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"pinned 1"}));
}

TEST_F(PinnedTest, ThePinnedTabsAreSavedAndRestored) {
    open(id(1), {"a", "b", "c"});
    layout_.pin(id(1), 2);
    layout_.pin(id(1), 2);
    const json saved = layout_.to_json();
    EXPECT_EQ(saved["root"]["pinned"], 2);
    const auto restored = EditorLayout::from_json(saved);
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(tabs_of(*restored->group(id(1))), (Names{"c", "b", "a"}));
    EXPECT_EQ(restored->group(id(1))->pinned, 2U);
}

TEST_F(PinnedTest, AGroupWithoutPinnedTabsSavesNoPinnedCount) {
    open(id(1), {"a"});
    EXPECT_FALSE(layout_.to_json()["root"].contains("pinned"));
}

TEST_F(PinnedTest, ALayoutSavedWithoutPinnedTabsRestoresWithNone) {
    open(id(1), {"a", "b"});
    const auto restored = EditorLayout::from_json(layout_.to_json());
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(restored->group(id(1))->pinned, 0U);
}

TEST_F(PinnedTest, AGroupWithMorePinnedTabsThanTabsIsRefused) {
    open(id(1), {"a", "b"});
    for (const json& bad : {json(3), json(-1), json("a"), json(nullptr), json(1.5)}) {
        json saved = layout_.to_json();
        saved["root"]["pinned"] = bad;
        EXPECT_FALSE(EditorLayout::from_json(saved).has_value()) << bad.dump();
    }
    for (const int good : {0, 1, 2}) {
        json saved = layout_.to_json();
        saved["root"]["pinned"] = good;
        EXPECT_TRUE(EditorLayout::from_json(saved).has_value()) << good;
    }
}

TEST_F(PinnedTest, APreviewTabAmongThePinnedOnesIsRefused) {
    open(id(1), {"a", "b"});
    json saved = layout_.to_json();
    saved["root"]["preview"] = 0;
    saved["root"]["pinned"] = 1;
    const auto restored = EditorLayout::from_json(saved);
    ASSERT_FALSE(restored.has_value());
    saved["root"]["pinned"] = 0;
    EXPECT_TRUE(EditorLayout::from_json(saved).has_value());
}

// A model that is obviously right, for the tabs of one group: a list of names, how many of the
// first ones are pinned, and the active one.
struct Reference {
    std::vector<std::string> names;
    std::size_t pinned = 0;
    std::string active;

    std::size_t at(const std::string& name) const {
        return static_cast<std::size_t>(std::ranges::find(names, name) - names.begin());
    }
    void open(const std::string& name) {
        if (std::ranges::find(names, name) == names.end()) {
            const std::size_t after = active.empty() ? names.size() : at(active) + 1;
            names.insert(names.begin() + static_cast<std::ptrdiff_t>(std::max(after, pinned)),
                         name);
        }
        active = name;
    }
    void close(std::size_t index) {
        if (index < pinned) {
            --pinned;
        }
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(index));
    }
    void pin(std::size_t index) {
        if (index < pinned) {
            return;
        }
        const std::string name = names[index];
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(index));
        names.insert(names.begin() + static_cast<std::ptrdiff_t>(pinned), name);
        ++pinned;
    }
    void unpin(std::size_t index) {
        if (index >= pinned) {
            return;
        }
        const std::string name = names[index];
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(index));
        --pinned;
        names.insert(names.begin() + static_cast<std::ptrdiff_t>(pinned), name);
    }
    void move(std::size_t from, std::size_t to) {
        const bool was_pinned = from < pinned;
        const std::string name = names[from];
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(from));
        to = std::min(to, names.size());
        names.insert(names.begin() + static_cast<std::ptrdiff_t>(to), name);
        if (was_pinned && to >= pinned) {
            --pinned;
        } else if (!was_pinned && to < pinned) {
            ++pinned;
        }
    }
};

TEST(PinnedModelTest, ARandomSequenceInOneGroupMatchesTheReference) {
    std::mt19937 random(11);
    for (int run = 0; run < 60; ++run) {
        EditorLayout layout;
        Reference reference;
        const GroupId group = layout.group_ids().front();
        for (int step = 0; step < 100; ++step) {
            const std::size_t tabs = reference.names.size();
            const std::string name(1, static_cast<char>('a' + random() % 7));
            switch (random() % 6) {
            case 0:
            case 1:
                layout.open(group, doc(name));
                reference.open(name);
                break;
            case 2:
                if (tabs > 0) {
                    const std::size_t index = random() % tabs;
                    layout.close_tab(group, index);
                    reference.close(index);
                }
                break;
            case 3:
                if (tabs > 0) {
                    const std::size_t index = random() % tabs;
                    layout.pin(group, index);
                    reference.pin(index);
                }
                break;
            case 4:
                if (tabs > 0) {
                    const std::size_t index = random() % tabs;
                    layout.unpin(group, index);
                    reference.unpin(index);
                }
                break;
            default:
                if (tabs > 0) {
                    const std::size_t from = random() % tabs;
                    const std::size_t to = random() % (tabs + 1);
                    layout.move_tab(group, from, group, to);
                    reference.move(from, to);
                }
                break;
            }
            const EditorGroup& state = *layout.group(group);
            ASSERT_EQ(tabs_of(state), reference.names) << "run " << run << " step " << step;
            ASSERT_EQ(state.pinned, reference.pinned) << "run " << run << " step " << step;
            ASSERT_EQ(layout.find_inconsistency(), std::nullopt);
            // Closing a tab makes another one the active tab, which only the layout knows.
            reference.active = state.active ? state.tabs[*state.active].path.substr(6) : "";
        }
    }
}

TEST(PinnedModelTest, RandomOperationsOnSeveralGroupsKeepTheLayoutConsistentAndSavable) {
    std::mt19937 random(5);
    for (int run = 0; run < 40; ++run) {
        EditorLayout layout;
        for (int step = 0; step < 120; ++step) {
            const std::vector<GroupId> groups = layout.group_ids();
            const GroupId group = groups[random() % groups.size()];
            const std::size_t tabs = layout.group(group)->tabs.size();
            const Uri uri = doc(std::to_string(random() % 6));
            switch (random() % 11) {
            case 0:
                layout.open_preview(group, uri);
                break;
            case 1:
                layout.open(group, uri);
                break;
            case 2:
                layout.show(uri, random() % 2 == 0);
                break;
            case 3:
            case 4:
                layout.pin(group, random() % (tabs + 1));
                break;
            case 5:
                layout.unpin(group, random() % (tabs + 1));
                break;
            case 6:
                layout.close_tab(group, random() % (tabs + 1));
                break;
            case 7:
            case 8:
                layout.move_tab(group, random() % (tabs + 1), groups[random() % groups.size()],
                                random() % 4);
                break;
            case 9:
                layout.replace_document(uri, doc(std::to_string(random() % 6)));
                break;
            default:
                if (groups.size() < 4) {
                    layout.split(group, random() % 2 == 0 ? Direction::right : Direction::down,
                                 random() % 2 == 0 ? SplitContent::copy_active
                                                   : SplitContent::empty);
                } else if (random() % 2 == 0) {
                    layout.close_group(group);
                } else {
                    layout.apply_layout(Orientation::horizontal,
                                        std::vector<LayoutShape>(random() % 3));
                }
                break;
            }
            ASSERT_EQ(layout.find_inconsistency(), std::nullopt)
                << "run " << run << " step " << step;
            const auto restored = EditorLayout::from_json(layout.to_json());
            ASSERT_TRUE(restored.has_value());
            ASSERT_EQ(restored->to_json(), layout.to_json());
        }
    }
}

} // namespace
