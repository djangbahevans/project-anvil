// The preview tab of a group: the tab that the next preview replaces, as VS Code's preview editors.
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

std::optional<std::string> preview_of(const EditorGroup& group) {
    if (!group.preview) {
        return std::nullopt;
    }
    return group.preview->path.substr(6);
}

class Recorder : public EditorLayout::Observer {
public:
    void tabs_changed(GroupId group) override {
        events.push_back("tabs " + std::to_string(static_cast<unsigned>(group)));
    }
    void preview_changed(GroupId group) override {
        events.push_back("preview " + std::to_string(static_cast<unsigned>(group)));
    }
    std::vector<std::string> events;
};

class PreviewTest : public ::testing::Test {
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

    std::optional<std::string> preview(GroupId group) const {
        return preview_of(*layout_.group(group));
    }

    void expect_consistent() {
        EXPECT_EQ(layout_.find_inconsistency(), std::nullopt);
    }

    EditorLayout layout_;
    Recorder recorder_;
};

} // namespace

TEST_F(PreviewTest, APreviewOpensAsATabThatIsTheGroupsPreview) {
    open(id(1), {"a"});
    EXPECT_EQ(layout_.open_preview(id(1), doc("p")), 1U);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "p"}));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_EQ(layout_.group(id(1))->active, 1U);
    expect_consistent();
}

TEST_F(PreviewTest, OpeningATabThatIsNotAPreviewLeavesNoPreview) {
    open(id(1), {"a", "b"});
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, ANewPreviewTakesThePlaceOfTheOldOne) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    EXPECT_EQ(layout_.open_preview(id(1), doc("q")), 1U);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "q"}));
    EXPECT_EQ(preview(id(1)), "q");
    EXPECT_EQ(layout_.group(id(1))->recent, (std::vector<Uri>{doc("q"), doc("a")}));
    expect_consistent();
}

TEST_F(PreviewTest, ANewPreviewGoesRightOfTheActiveTabAndTheOldOneCloses) {
    open(id(1), {"a", "b", "c"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.activate(id(1), 0));
    EXPECT_EQ(layout_.open_preview(id(1), doc("q")), 1U);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "q", "b", "c"}));
    EXPECT_EQ(layout_.group(id(1))->active, 1U);
    expect_consistent();
}

TEST_F(PreviewTest, ANewPreviewKeepsThePlaceTheActiveTabGivesItWhenTheOldOneWasAfterIt) {
    open(id(1), {"a", "b"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.activate(id(1), 1));
    EXPECT_EQ(layout_.open_preview(id(1), doc("q")), 2U);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b", "q"}));
    expect_consistent();
}

TEST_F(PreviewTest, AGroupHasAtMostOnePreviewWhateverIsOpened) {
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(id(1), doc("q"));
    layout_.open_preview(id(1), doc("r"));
    EXPECT_EQ(tabs(id(1)), (Names{"r"}));
}

TEST_F(PreviewTest, PreviewsOfDifferentGroupsAreIndependent) {
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(*second, doc("q"));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_EQ(preview(*second), "q");
    layout_.open_preview(*second, doc("r"));
    EXPECT_EQ(tabs(id(1)), (Names{"p"}));
    EXPECT_EQ(tabs(*second), (Names{"r"}));
}

TEST_F(PreviewTest, APreviewOfADocumentThatIsOpenOnlyActivatesIt) {
    open(id(1), {"a", "b"});
    EXPECT_EQ(layout_.open_preview(id(1), doc("a")), 0U);
    EXPECT_EQ(tabs(id(1)), (Names{"a", "b"}));
    EXPECT_EQ(layout_.group(id(1))->active, 0U);
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, AKeptTabIsNotReplacedByAPreview) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(id(1), doc("a"));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_EQ(tabs(id(1)), (Names{"a", "p"}));
}

TEST_F(PreviewTest, OpeningThePreviewAgainAsAPreviewKeepsItAPreview) {
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(id(1), doc("p"));
    EXPECT_EQ(preview(id(1)), "p");
}

TEST_F(PreviewTest, OpeningThePreviewKeepsIt) {
    layout_.open_preview(id(1), doc("p"));
    layout_.open(id(1), doc("p"));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    layout_.open_preview(id(1), doc("q"));
    EXPECT_EQ(tabs(id(1)), (Names{"p", "q"}));
}

TEST_F(PreviewTest, OpeningAnotherDocumentLeavesThePreviewAlone) {
    layout_.open_preview(id(1), doc("p"));
    layout_.open(id(1), doc("a"));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_EQ(tabs(id(1)), (Names{"p", "a"}));
}

TEST_F(PreviewTest, OpeningAPreviewInAnUnknownGroupDoesNothing) {
    EXPECT_EQ(layout_.open_preview(id(9), doc("p")), std::nullopt);
}

TEST_F(PreviewTest, KeepOpenMakesTheTabAKeptOne) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    recorder_.events.clear();
    EXPECT_TRUE(layout_.keep_open(id(1), 1));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"preview 1"}));
    layout_.open_preview(id(1), doc("q"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "p", "q"}));
}

TEST_F(PreviewTest, KeepOpenOfAKeptTabChangesNothing) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    recorder_.events.clear();
    EXPECT_TRUE(layout_.keep_open(id(1), 0));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_TRUE(recorder_.events.empty());
}

TEST_F(PreviewTest, KeepOpenChecksItsArguments) {
    open(id(1), {"a"});
    EXPECT_FALSE(layout_.keep_open(id(1), 1));
    EXPECT_FALSE(layout_.keep_open(id(9), 0));
}

TEST_F(PreviewTest, KeepingADocumentOpenKeepsItInEveryGroup) {
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(*second, doc("p"));
    const auto third = layout_.split(*second, Direction::right);
    ASSERT_TRUE(third);
    layout_.open_preview(*third, doc("q"));
    layout_.keep_open(doc("p"));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    EXPECT_EQ(preview(*second), std::nullopt);
    EXPECT_EQ(preview(*third), "q");
}

TEST_F(PreviewTest, KeepingADocumentOpenThatIsNoPreviewTellsNobody) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    recorder_.events.clear();
    layout_.keep_open(doc("a"));
    layout_.keep_open(doc("unknown"));
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_TRUE(recorder_.events.empty());
}

TEST_F(PreviewTest, KeepingEverythingOpenKeepsThePreviewsOfAllGroups) {
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(*second, doc("q"));
    recorder_.events.clear();
    layout_.keep_all_open();
    EXPECT_EQ(preview(id(1)), std::nullopt);
    EXPECT_EQ(preview(*second), std::nullopt);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"preview 1", "preview 2"}));
    recorder_.events.clear();
    layout_.keep_all_open();
    EXPECT_TRUE(recorder_.events.empty());
}

TEST_F(PreviewTest, ClosingThePreviewLeavesNoPreview) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.close_tab(id(1), 1));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    layout_.open_preview(id(1), doc("q"));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "q"}));
    expect_consistent();
}

TEST_F(PreviewTest, ClosingAnotherTabKeepsThePreview) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.close_tab(id(1), 0));
    EXPECT_EQ(preview(id(1)), "p");
}

TEST_F(PreviewTest, MovingThePreviewWithinItsGroupKeepsItAPreview) {
    open(id(1), {"a", "b"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.move_tab(id(1), 2, id(1), 0));
    EXPECT_EQ(tabs(id(1)), (Names{"p", "a", "b"}));
    EXPECT_EQ(preview(id(1)), "p");
}

TEST_F(PreviewTest, APreviewMovedToAnotherGroupIsAKeptTabThere) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    layout_.open_preview(*second, doc("q"));
    ASSERT_TRUE(layout_.move_tab(id(1), 1, *second, 0));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    EXPECT_EQ(preview(*second), "q");
    EXPECT_EQ(tabs(*second), (Names{"p", "q"}));
    layout_.open_preview(*second, doc("r"));
    EXPECT_EQ(tabs(*second), (Names{"p", "r"}));
    expect_consistent();
}

TEST_F(PreviewTest, AKeptTabMovedToAnotherGroupDoesNotBecomeItsPreview) {
    open(id(1), {"a", "b"});
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    ASSERT_TRUE(layout_.move_tab(id(1), 0, *second, 0));
    EXPECT_EQ(preview(*second), std::nullopt);
}

TEST_F(PreviewTest, ReplacingTheDocumentOfAPreviewKeepsItAPreview) {
    layout_.open_preview(id(1), doc("p"));
    EXPECT_EQ(layout_.replace_document(doc("p"), doc("q")), 1U);
    EXPECT_EQ(preview(id(1)), "q");
    expect_consistent();
}

TEST_F(PreviewTest, ReplacingTheDocumentOfAPreviewWithOneTheGroupHasLeavesNoPreview) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    layout_.replace_document(doc("p"), doc("a"));
    EXPECT_EQ(tabs(id(1)), (Names{"a"}));
    EXPECT_EQ(preview(id(1)), std::nullopt);
    expect_consistent();
}

TEST_F(PreviewTest, ReplacingTheDocumentOfAKeptTabLeavesThePreview) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    layout_.replace_document(doc("a"), doc("b"));
    EXPECT_EQ(preview(id(1)), "p");
}

TEST_F(PreviewTest, ShowOpensAnUnopenedDocumentAsAPreviewWhenAsked) {
    open(id(1), {"a"});
    const TabLocation first = layout_.show(doc("p"), true);
    EXPECT_EQ(first, (TabLocation{id(1), 1}));
    EXPECT_EQ(preview(id(1)), "p");
    const TabLocation second = layout_.show(doc("q"), true);
    EXPECT_EQ(second, (TabLocation{id(1), 1}));
    EXPECT_EQ(tabs(id(1)), (Names{"a", "q"}));
}

TEST_F(PreviewTest, ShowOpensAnUnopenedDocumentAsAKeptTabByDefault) {
    layout_.show(doc("p"));
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, ShowingThePreviewWithoutAskingForOneKeepsIt) {
    layout_.show(doc("p"), true);
    layout_.show(doc("p"));
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, ShowingThePreviewAsAPreviewLeavesItOne) {
    layout_.show(doc("p"), true);
    layout_.show(doc("p"), true);
    EXPECT_EQ(preview(id(1)), "p");
}

TEST_F(PreviewTest, ShowingAKeptTabAsAPreviewLeavesItKept) {
    open(id(1), {"a"});
    layout_.show(doc("a"), true);
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, ShowingTheDocumentOfAPreviewInAnotherGroupKeepsItThere) {
    layout_.open_preview(id(1), doc("p"));
    const auto second = layout_.split(id(1), Direction::right, SplitContent::empty);
    ASSERT_TRUE(second);
    layout_.focus(*second);
    layout_.show(doc("p"));
    EXPECT_EQ(layout_.focused(), id(1));
    EXPECT_EQ(preview(id(1)), std::nullopt);
}

TEST_F(PreviewTest, ASplitThatCopiesTheActiveTabHoldsItKept) {
    layout_.open_preview(id(1), doc("p"));
    const auto second = layout_.split(id(1), Direction::right, SplitContent::copy_active);
    ASSERT_TRUE(second);
    EXPECT_EQ(preview(id(1)), "p");
    EXPECT_EQ(preview(*second), std::nullopt);
}

TEST_F(PreviewTest, GroupsThatAreMergedKeepThePreviewOfTheOneThatStays) {
    const auto second = layout_.split(id(1), Direction::right);
    ASSERT_TRUE(second);
    layout_.open_preview(id(1), doc("p"));
    layout_.open_preview(*second, doc("q"));
    layout_.apply_layout(Orientation::horizontal, {});
    ASSERT_EQ(layout_.group_ids().size(), 1U);
    EXPECT_EQ(tabs(id(1)), (Names{"p", "q"}));
    EXPECT_EQ(preview(id(1)), "p");
    expect_consistent();
}

TEST_F(PreviewTest, ObserversAreToldWhenThePreviewChangesWithoutTheTabs) {
    layout_.open_preview(id(1), doc("p"));
    layout_.open(id(1), doc("a"));
    recorder_.events.clear();
    layout_.keep_open(id(1), 0);
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"preview 1"}));
}

TEST_F(PreviewTest, ObserversAreToldOfTheNewPreviewAndTheTabs) {
    layout_.open_preview(id(1), doc("p"));
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"tabs 1", "preview 1"}));
    recorder_.events.clear();
    layout_.open_preview(id(1), doc("q"));
    EXPECT_EQ(recorder_.events, (std::vector<std::string>{"tabs 1", "preview 1"}));
}

TEST_F(PreviewTest, TheTabsThatAreRetainedKeepThePreviewIfItIsOneOfThem) {
    open(id(1), {"a"});
    layout_.open_preview(id(1), doc("p"));
    const EditorLayout kept = layout_.retained([](const Uri& uri) { return uri != doc("a"); });
    EXPECT_EQ(preview_of(*kept.group(id(1))), "p");
    const EditorLayout dropped = layout_.retained([](const Uri& uri) { return uri != doc("p"); });
    EXPECT_EQ(preview_of(*dropped.group(id(1))), std::nullopt);
    EXPECT_EQ(dropped.find_inconsistency(), std::nullopt);
}

TEST_F(PreviewTest, RestoringALayoutRestoresItsPreviews) {
    EditorLayout other;
    other.open(id(1), doc("a"));
    other.open_preview(id(1), doc("p"));
    layout_.restore(other);
    const GroupId restored = layout_.focused();
    EXPECT_EQ(preview(restored), "p");
    expect_consistent();
}

TEST_F(PreviewTest, ThePreviewIsSavedAndRestored) {
    open(id(1), {"a", "b"});
    layout_.open_preview(id(1), doc("p"));
    ASSERT_TRUE(layout_.activate(id(1), 0));
    const json saved = layout_.to_json();
    const auto restored = EditorLayout::from_json(json::parse(saved.dump()));
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(preview_of(*restored->group(id(1))), "p");
    EXPECT_EQ(restored->to_json(), saved);
}

TEST_F(PreviewTest, AGroupWithoutAPreviewSavesNone) {
    open(id(1), {"a"});
    EXPECT_FALSE(layout_.to_json()["root"].contains("preview"));
}

TEST_F(PreviewTest, ALayoutSavedWithoutPreviewsHasNone) {
    open(id(1), {"a", "b"});
    const auto restored = EditorLayout::from_json(layout_.to_json());
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(preview_of(*restored->group(id(1))), std::nullopt);
}

TEST_F(PreviewTest, APreviewThatIsNotATabIsRefused) {
    open(id(1), {"a"});
    for (const json& bad : {json(1), json(-1), json("a"), json(nullptr), json(1.5)}) {
        json saved = layout_.to_json();
        saved["root"]["preview"] = bad;
        EXPECT_FALSE(EditorLayout::from_json(saved).has_value()) << bad.dump();
    }
    json saved = layout_.to_json();
    saved["root"]["preview"] = 0;
    EXPECT_TRUE(EditorLayout::from_json(saved).has_value());
}

TEST(PreviewModelTest, RandomOperationsKeepTheLayoutConsistentAndSavable) {
    std::mt19937 random(7);
    for (int run = 0; run < 40; ++run) {
        EditorLayout layout;
        for (int step = 0; step < 120; ++step) {
            const std::vector<GroupId> groups = layout.group_ids();
            const GroupId group = groups[random() % groups.size()];
            const std::size_t tabs = layout.group(group)->tabs.size();
            const Uri uri = doc(std::to_string(random() % 6));
            switch (random() % 10) {
            case 0:
            case 1:
                layout.open_preview(group, uri);
                break;
            case 2:
                layout.open(group, uri);
                break;
            case 3:
                layout.show(uri, random() % 2 == 0);
                break;
            case 4:
                layout.keep_open(group, random() % (tabs + 1));
                break;
            case 5:
                layout.keep_open(uri);
                break;
            case 6:
                layout.close_tab(group, random() % (tabs + 1));
                break;
            case 7:
                layout.move_tab(group, random() % (tabs + 1), groups[random() % groups.size()],
                                random() % 4);
                break;
            case 8:
                layout.replace_document(uri, doc(std::to_string(random() % 6)));
                break;
            default:
                if (groups.size() < 4) {
                    layout.split(group, random() % 2 == 0 ? Direction::right : Direction::down);
                } else {
                    layout.close_group(group);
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
