#include "anvil/core/editing.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <numeric>

using namespace anvil::core;

namespace {

struct Editor {
    explicit Editor(std::string_view text,
                    std::vector<Selection> selections = {Selection::caret(0)},
                    std::size_t primary = 0)
        : document(*Text::from_utf8(text)), controller(document) {
        EXPECT_TRUE(document.set_selections(SelectionSet::from(std::move(selections), primary))
                        .has_value());
    }

    std::string text() const {
        return document.text().to_string();
    }
    std::vector<Selection> selections() const {
        return document.selections().all();
    }
    void insert(std::string snippet, std::size_t before = 0) {
        controller.complete(
            {.overwrite_before = before, .text = std::move(snippet), .snippet = true});
    }

    Document document;
    EditController controller;
};

using Carets = std::vector<Selection>;
using Places = std::vector<SnippetSession::Place>;

// [anchor line, anchor column, active line, active column], 1-based in UTF-16 units.
Selection selection_of(const Text& text, const nlohmann::json& values) {
    const auto offset = [&](std::size_t line, std::size_t column) {
        return text.offset_at({line - 1, column - 1});
    };
    return {offset(values[0], values[1]), offset(values[2], values[3])};
}

std::pair<Carets, Selection> selections_of(const Text& text, const nlohmann::json& list) {
    Carets selections;
    for (const nlohmann::json& values : list) {
        selections.push_back(selection_of(text, values));
    }
    const Selection primary = selections.front();
    std::ranges::sort(selections, {}, &Selection::start);
    return {selections, primary};
}

std::string describe(const Carets& selections) {
    std::string text;
    for (const Selection& selection : selections) {
        text +=
            "[" + std::to_string(selection.anchor) + "," + std::to_string(selection.active) + "]";
    }
    return text;
}

void take(Editor& editor, const nlohmann::json& step, bool insert_spaces) {
    EditController& controller = editor.controller;
    const std::string name = step[0];
    if (name == "insert") {
        controller.complete({.overwrite_before = step[2],
                             .overwrite_after = step[3],
                             .text = step[1],
                             .snippet = true,
                             .keep_indentation = step[4],
                             .insert_spaces = insert_spaces});
    } else if (name == "complete") {
        controller.complete(
            {.overwrite_before = step[2], .text = step[1], .insert_spaces = insert_spaces});
    } else if (name == "select") {
        controller.select(
            selection_of(editor.document.text(), {step[1], step[2], step[3], step[4]}));
    } else if (name == "selectMany") {
        Carets selections;
        for (const nlohmann::json& values : step[1]) {
            selections.push_back(selection_of(editor.document.text(), values));
        }
        std::vector<std::uint64_t> ranks(selections.size());
        std::iota(ranks.begin(), ranks.end(), std::uint64_t{0});
        EXPECT_TRUE(editor.document.set_selections(
            SelectionSet::from(std::move(selections), 0, std::move(ranks))));
    } else if (name == "next") {
        controller.next_tab_stop();
    } else if (name == "prev") {
        controller.previous_tab_stop();
    } else if (name == "leave") {
        controller.leave_snippet();
    } else if (name == "type") {
        for (const char character : step[1].get<std::string>()) {
            controller.type(std::string(1, character));
        }
    } else if (name == "back") {
        controller.delete_backward();
    } else if (name == "delete") {
        controller.delete_forward();
    } else if (name == "left") {
        controller.move(Motion::left);
    } else if (name == "right") {
        controller.move(Motion::right);
    } else if (name == "selectLeft") {
        controller.move(Motion::left, true);
    } else if (name == "end") {
        controller.move(Motion::line_end);
    } else if (name == "undo") {
        controller.undo();
    } else if (name == "redo") {
        controller.redo();
    } else {
        ADD_FAILURE() << "unknown step " << name;
    }
}

} // namespace

TEST(SnippetSessionTest, MatchesVisualStudioCode) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/snippet_session_cases.json");
    const nlohmann::json recorded = nlohmann::json::parse(file);
    int failures = 0;
    for (const nlohmann::json& expected : recorded["cases"]) {
        std::string text;
        for (const nlohmann::json& line : expected["lines"]) {
            text += line.get<std::string>() + "\n";
        }
        text.pop_back();
        Editor editor(text);
        editor.controller.set_tab_size(expected["tabSize"]);
        Carets initial;
        for (const nlohmann::json& values : expected["selections"]) {
            initial.push_back(selection_of(editor.document.text(), values));
        }
        std::vector<std::uint64_t> ranks(initial.size());
        std::iota(ranks.begin(), ranks.end(), std::uint64_t{0});
        ASSERT_TRUE(editor.document
                        .set_selections(SelectionSet::from(std::move(initial), 0, std::move(ranks)))
                        .has_value());

        std::string taken;
        for (const nlohmann::json& step : expected["steps"]) {
            take(editor, step["step"], expected["insertSpaces"]);
            taken += step["step"].dump() + " ";
            const bool in_snippet = editor.controller.in_snippet();
            const bool has_previous = editor.controller.has_previous_tab_stop();
            const std::string got = editor.text();
            bool same = nlohmann::json(got) == step["text"] && in_snippet == step["inSnippet"] &&
                        has_previous == step["hasPrevious"];
            std::pair<Carets, Selection> wanted;
            if (same) {
                wanted = selections_of(editor.document.text(), step["selections"]);
                same = editor.selections() == wanted.first &&
                       editor.document.selections().primary() == wanted.second;
            }
            if (!same) {
                ADD_FAILURE() << "case " << expected["lines"].dump() << " "
                              << expected["selections"].dump() << " tab " << expected["tabSize"]
                              << (expected["insertSpaces"] ? " spaces" : " tabs") << "\n"
                              << taken << "\nexpected " << step["text"].dump() << " "
                              << step["selections"].dump() << " " << step["inSnippet"] << " "
                              << step["hasPrevious"] << "\ngot " << nlohmann::json(got).dump()
                              << " " << describe(editor.selections()) << " wanted "
                              << describe(wanted.first) << " " << in_snippet << " " << has_previous;
                ++failures;
                break;
            }
        }
        if (failures == 8) {
            break;
        }
    }
    EXPECT_EQ(recorded["cases"].size(), 2000u);
}

TEST(SnippetSessionTest, VisitsTheTabStopsByNumberWithZeroLast) {
    Editor editor("");
    editor.insert("${2:b} $0 ${1:a}");
    EXPECT_EQ(editor.text(), "b  a");
    EXPECT_EQ(editor.selections(), (Carets{{3, 4}}));
    EXPECT_TRUE(editor.controller.in_snippet());
    EXPECT_FALSE(editor.controller.has_previous_tab_stop());

    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{0, 1}}));
    EXPECT_TRUE(editor.controller.has_previous_tab_stop());
    editor.controller.previous_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{3, 4}}));

    editor.controller.next_tab_stop();
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2)}));
    EXPECT_FALSE(editor.controller.in_snippet());
    EXPECT_FALSE(editor.controller.next_tab_stop().changed_anything());
}

TEST(SnippetSessionTest, TypingChangesEveryPlaceOfAStopAndWhatIsAroundIt) {
    Editor editor("");
    editor.insert("(${2:x ${1:in} y}, $1)");
    EXPECT_EQ(editor.selections(), (Carets{{3, 5}, {9, 11}}));
    editor.controller.type("a");
    editor.controller.type("bc");
    EXPECT_EQ(editor.text(), "(x abc y, abc)");
    EXPECT_EQ(editor.controller.snippet_places(),
              (Places{{1, 8}, {3, 6}, {10, 13}, {14, 14, true}}));

    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{1, 8}}));
}

TEST(SnippetSessionTest, PassesOverAStopWhoseTextIsGone) {
    Editor editor("");
    editor.insert("${1:one ${2:two}} ${3:three}");
    editor.controller.type("x");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{2, 7}}));
}

TEST(SnippetSessionTest, EndsWhenTheSelectionsLeaveTheTabStops) {
    Editor editor("ab ");
    EXPECT_TRUE(editor.document.set_selections(SelectionSet::from({Selection::caret(3)})));
    editor.insert("(${1:x})");
    editor.controller.move(Motion::line_start);
    EXPECT_FALSE(editor.controller.in_snippet());
    EXPECT_TRUE(editor.controller.snippet_places().empty());
}

TEST(SnippetSessionTest, EndsWhenTheInsertionIsUndoneAndDoesNotComeBack) {
    Editor editor("");
    editor.insert("(${1:x})");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "");
    EXPECT_FALSE(editor.controller.in_snippet());
    editor.controller.redo();
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, LeavingKeepsThePrimarySelection) {
    Editor editor("\n", {Selection::caret(0), Selection::caret(1)}, 1);
    editor.insert("${1:x}$2");
    EXPECT_EQ(editor.selections(), (Carets{{0, 1}, {2, 3}}));
    editor.controller.leave_snippet();
    EXPECT_EQ(editor.selections(), (Carets{{2, 3}}));
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, TypingInOneStopAndTheNextIsOneUndoStep) {
    Editor editor("");
    editor.insert("${1:a} ${2:b} ");
    editor.controller.type("one");
    editor.controller.next_tab_stop();
    editor.controller.type("two");
    editor.controller.undo();
    EXPECT_EQ(editor.text(), "a b ");
    EXPECT_TRUE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, ACompletionWithNothingToVisitGoesIntoTheSessionThatIsOn) {
    Editor editor("");
    editor.insert("(${1:x})$2");
    editor.controller.complete({.text = "word"});
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(6)}));
}

TEST(SnippetSessionTest, NestedStopsContinueIntoTheOuterSession) {
    Editor editor("");
    editor.insert("(${1:x}, ${2:y})$0");
    editor.insert("[${1:a}, ${2:b}]$0");
    EXPECT_EQ(editor.text(), "([a, b], y)");
    EXPECT_EQ(editor.selections(), (Carets{{2, 3}}));
    EXPECT_FALSE(editor.controller.has_previous_tab_stop());

    editor.controller.type("q");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{5, 6}}));
    editor.controller.previous_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{2, 3}}));
    editor.controller.next_tab_stop();
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(7)}));
    EXPECT_TRUE(editor.controller.in_snippet());
    editor.controller.type("!");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{10, 11}}));
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(12)}));
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, NestedMirrorsKeepThePrimaryCursorAndOuterStops) {
    Editor editor("\n", {Selection::caret(0), Selection::caret(1)}, 1);
    editor.insert("${1:x} $1 ${2:end}$0");
    editor.insert("[${1:a}]$0");
    EXPECT_EQ(editor.text(), "[a] [a] end\n[a] [a] end");
    EXPECT_EQ(editor.document.selections().primary(), (Selection{13, 14}));

    editor.controller.type("z");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections().size(), 4u);
    EXPECT_EQ(editor.document.selections().primary(), Selection::caret(15));
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{8, 11}, {20, 23}}));
    EXPECT_EQ(editor.document.selections().primary(), (Selection{20, 23}));
}

TEST(SnippetSessionTest, TrivialNestedSnippetsKeepTheOuterStops) {
    for (const char* snippet : {"word", "word$0"}) {
        SCOPED_TRACE(snippet);
        Editor editor("");
        editor.insert("${1:x} ${2:end}$0");
        editor.insert(snippet);
        EXPECT_EQ(editor.selections(), (Carets{Selection::caret(4)}));
        editor.controller.previous_tab_stop();
        EXPECT_EQ(editor.selections(), (Carets{{0, 4}}));
        editor.controller.next_tab_stop();
        EXPECT_EQ(editor.selections(), (Carets{{5, 8}}));
    }
}

TEST(SnippetSessionTest, AFinalStopBeforeTheEndIsMergedAsAnOrdinaryStop) {
    Editor editor("");
    editor.insert("${1:x} ${2:end}$0");
    editor.insert("a$0b");
    EXPECT_EQ(editor.text(), "ab end");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(1)}));
    editor.controller.type("z");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{4, 7}}));
    EXPECT_TRUE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, ASelectionCountDifferentFromTheActiveStopSkipsTheMerge) {
    Editor editor("");
    editor.insert("${1:x} $1 ${2:end}$0");
    editor.controller.select({4, 7});
    ASSERT_TRUE(editor.controller.in_snippet());
    editor.insert("[${1:a}]$0");
    EXPECT_EQ(editor.text(), "x x [a]");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(7)}));
    EXPECT_TRUE(editor.controller.in_snippet());
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{4, 7}}));
}

TEST(SnippetSessionTest, MergingUpdatesTheDefaultLengthOfEnclosingStops) {
    Editor editor("");
    editor.insert("${2:${1:}} ${3:last}$0");
    editor.insert("${1:x}$0");
    editor.controller.delete_backward();
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.text(), " last");
    EXPECT_EQ(editor.selections(), (Carets{{1, 5}}));

    Editor emptied("");
    emptied.insert("${2:${1:x}} ${3:last}$0");
    emptied.insert("$1");
    emptied.controller.next_tab_stop();
    EXPECT_EQ(emptied.selections(), (Carets{Selection::caret(0)}));
    EXPECT_TRUE(emptied.controller.in_snippet());
}

TEST(SnippetSessionTest, VariableResolutionCanChangeTheGroupsAtMirroredOccurrences) {
    Editor editor("");
    editor.insert("${1:x} $1 ${2:end}$0");
    ASSERT_TRUE(editor.document.set_selections(
        SelectionSet::from({Selection{0, 1}, Selection::caret(2)}, 0, {0, 1})));
    ASSERT_TRUE(editor.controller.in_snippet());
    ASSERT_NO_THROW(editor.insert("$0${TM_SELECTED_TEXT:${1:new}}"));
    EXPECT_EQ(editor.text(), "x newx end");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(0), {2, 5}}));
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(2)}));
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{7, 10}}));
}

TEST(SnippetSessionTest, ACopyWithoutAMatchingNonfinalGroupEndsTheSession) {
    Editor editor("\nfoo", {Selection::caret(0), Selection::caret(4)});
    editor.insert("${1:$TM_CURRENT_LINE} ${2:end}$0");
    editor.insert("${TM_SELECTED_TEXT:${1:new}}$0");
    EXPECT_TRUE(editor.controller.in_snippet());
    editor.controller.next_tab_stop();
    EXPECT_TRUE(editor.controller.in_snippet());
    editor.controller.next_tab_stop();
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, TheLargestNestedIndexKeepsItsFinalStopDistinct) {
    const std::vector<SnippetPlaceholder> outer{
        {.index = 1, .begin = 0, .end = 5},
        {.index = 2, .begin = 6, .end = 10},
        {.index = 0, .begin = 10, .end = 10},
    };
    SnippetSession session({outer});
    session.move(true);
    const std::vector<SnippetPlaceholder> nested{
        {.index = std::numeric_limits<std::uint64_t>::max(), .begin = 0, .end = 5},
        {.index = 0, .begin = 5, .end = 5},
    };
    const std::vector<std::size_t> lengths{5};
    ASSERT_TRUE(session.merge({nested}, lengths));
    EXPECT_EQ(session.move(std::nullopt), (Carets{{0, 5}}));
    EXPECT_EQ(session.move(true), (Carets{Selection::caret(5)}));
    EXPECT_FALSE(session.at_last());
    EXPECT_EQ(session.move(true), (Carets{{6, 10}}));
}

TEST(SnippetSessionTest, AnInsertionThatChangesNothingStartsNoSession) {
    Editor editor("");
    editor.insert("$1");
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, FollowsAChangeThatItIsToldAbout) {
    Editor editor("");
    editor.insert("${1:x} ${2:y}");
    const auto change = editor.document.apply_edits(std::vector<Edit>{{2, 2, "__"}});
    ASSERT_TRUE(change.has_value());
    editor.controller.follow_outside_change(*change);
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.selections(), (Carets{{4, 5}}));
}

TEST(SnippetSessionTest, EndsAfterAChangeThatItIsNotToldAbout) {
    Editor editor("");
    editor.insert("${1:x} ${2:y}");
    ASSERT_TRUE(editor.document.apply_edits(std::vector<Edit>{{3, 3, "__"}}).has_value());
    EXPECT_TRUE(editor.controller.snippet_places().empty());
    EXPECT_FALSE(editor.controller.in_snippet());
}

TEST(SnippetSessionTest, IndentsTheLinesWithWhatTheDocumentIndentsWith) {
    const std::string text = "\t  ";
    Editor editor(text, {Selection::caret(text.size())});
    editor.controller.complete({.text = "{\n\t$0\n}", .snippet = true, .insert_spaces = false});
    // Six columns of indentation and a tab make two tabs.
    EXPECT_EQ(editor.text(), "\t  {\n\t\t\n\t  }");
}

TEST(SnippetSessionTest, ThePrimaryCursorStaysPrimaryWhenTheCursorsOfItsPlacesMerge) {
    Editor editor("\n  if (x) {\n  if (x) {", {Selection::caret(7), Selection::caret(14)});
    editor.insert("${3:v}${2:name}$3a", 2);
    for (const char* character : {"w", "x", "y"}) {
        editor.controller.type(character);
    }
    editor.controller.next_tab_stop();
    ASSERT_EQ(editor.selections().size(), 4u);

    editor.controller.move(Motion::line_end);

    ASSERT_EQ(editor.selections().size(), 2u);
    EXPECT_EQ(editor.document.selections().primary(), editor.selections().front());
}

TEST(SnippetSessionTest, ChoicesExposeTheActiveRangesAndFollowEdits) {
    Editor editor("");
    editor.insert("${1:start} ${2|one,two|} $2 ${3:end}");
    EXPECT_FALSE(editor.controller.snippet_choice());

    editor.controller.next_tab_stop();
    const auto choice = editor.controller.snippet_choice();
    ASSERT_TRUE(choice);
    EXPECT_EQ(choice->options, (std::vector<std::string>{"one", "two"}));
    EXPECT_EQ(choice->ranges, (Carets{{6, 9}, {10, 13}}));

    editor.controller.type("o");
    ASSERT_TRUE(editor.controller.snippet_choice());
    EXPECT_EQ(editor.controller.snippet_choice()->ranges, (Carets{{6, 7}, {8, 9}}));

    editor.controller.accept_snippet_choice(1);
    EXPECT_EQ(editor.text(), "start two two end");
    EXPECT_FALSE(editor.controller.snippet_choice());
    EXPECT_EQ(editor.selections(), (Carets{{14, 17}}));
}
