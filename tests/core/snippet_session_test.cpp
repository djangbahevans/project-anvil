// The tab stops of inserted snippets. The first test replays what VS Code's own snippet controller
// does (tests/core/data/snippet_session_cases.json, scripts/generate-snippet-session-cases.mjs).
#include "anvil/core/editing.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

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

// The selections in the order of the text, and the primary one.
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
    } else if (name == "next") {
        controller.next_tab_stop();
    } else if (name == "prev") {
        controller.previous_tab_stop();
    } else if (name == "leave") {
        controller.leave_snippet();
    } else if (name == "type") {
        // One keystroke at a time, as the characters are typed.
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
        const auto [start, primary] = selections_of(editor.document.text(), expected["selections"]);
        const auto at = std::ranges::find(start, primary);
        ASSERT_TRUE(editor.document
                        .set_selections(
                            SelectionSet::from(start, static_cast<std::size_t>(at - start.begin())))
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
    EXPECT_EQ(recorded["cases"].size(), 1500u);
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

TEST(SnippetSessionTest, ASnippetWithTabStopsTakesOverFromTheSessionThatIsOn) {
    Editor editor("");
    editor.insert("(${1:x})$2");
    editor.insert("[$1]$0");
    editor.controller.next_tab_stop();
    EXPECT_EQ(editor.text(), "([])");
    EXPECT_EQ(editor.selections(), (Carets{Selection::caret(3)}));
    EXPECT_FALSE(editor.controller.in_snippet());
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
