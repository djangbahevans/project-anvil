// Tests of Delete Line, Insert Line Below and Above, Join Lines and Sort Lines: the cases recorded
// from VS Code's own commands (tests/core/data/line_command_cases.json,
// `node scripts/generate-line-command-cases.mjs`) and cases written out for what they do not show.
#include "anvil/core/editing.hpp"
#include "anvil/core/file_name_order.hpp"
#include "anvil/core/language_indentation.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace anvil::core;
using json = nlohmann::json;

namespace {

using Cursor = std::array<std::size_t, 4>;

std::string join(const json& lines) {
    std::string text;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        text += (i ? "\n" : "") + lines[i].get<std::string>();
    }
    return text;
}

std::size_t offset_of(const Text& text, std::size_t line, std::size_t column) {
    return text.offset_at(Position{line - 1, column - 1});
}

Cursor cursor_of(const Text& text, const Selection& selection) {
    const Position anchor = text.position_at(selection.anchor);
    const Position active = text.position_at(selection.active);
    return {anchor.line + 1, anchor.column + 1, active.line + 1, active.column + 1};
}

EditOutcome run(EditController& controller, const std::string& command, const TypingRules& rules) {
    if (command == "deleteLines") {
        return controller.delete_lines();
    }
    if (command == "insertLineAfter") {
        return controller.insert_line_after(rules);
    }
    if (command == "insertLineBefore") {
        return controller.insert_line_before(rules);
    }
    if (command == "joinLines") {
        return controller.join_lines();
    }
    return controller.sort_lines(command == "sortLinesDescending");
}

// What the window makes of the built-in configurations of a language.
IndentSupport support_of(const std::string& language) {
    const LanguageIndentation* indentation = builtin_language_indentation(language);
    return IndentSupport::create(builtin_language_pairs(language)->brackets.value(),
                                 indentation ? *indentation : LanguageIndentation{});
}

} // namespace

TEST(LineCommands, TheRecordedCasesGiveVsCodesTextAndSelections) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/line_command_cases.json");
    ASSERT_TRUE(file.is_open());
    const json recorded = json::parse(file);
    const IndentSupport cpp = support_of("cpp");
    const IndentSupport plaintext = support_of("plaintext");

    std::map<std::string, int> failed;
    int failures = 0;
    int number = 0;
    for (const json& entry : recorded["cases"]) {
        ++number;
        const std::string command = entry["command"];
        Document document(*Text::from_utf8(join(entry["lines"])));
        auto cursors = entry["selections"].get<std::vector<Cursor>>();
        const auto expected = entry["expectedSelections"].get<std::vector<Cursor>>();
        std::vector<Selection> selections;
        for (const Cursor& c : cursors) {
            selections.push_back(
                {offset_of(document.text(), c[0], c[1]), offset_of(document.text(), c[2], c[3])});
        }
        // VS Code lists the primary cursor first.
        ASSERT_TRUE(document.set_selections(SelectionSet::from(selections, 0)).has_value());

        EditController controller(document);
        TypingRules rules;
        rules.indent = entry["language"] == "cpp" ? &cpp : &plaintext;
        rules.indentation = {entry["tabSize"].get<std::size_t>(),
                             entry["insertSpaces"].get<bool>()};
        controller.set_tab_size(rules.indentation.tab_size);
        run(controller, command, rules);

        std::vector<Cursor> got;
        for (const Selection& selection : document.selections().all()) {
            got.push_back(cursor_of(document.text(), selection));
        }
        std::vector<Cursor> wanted = expected;
        std::ranges::sort(got);
        std::ranges::sort(wanted);
        const Cursor primary = cursor_of(document.text(), document.selections().primary());
        if (document.text().to_string() != join(entry["expectedLines"]) || got != wanted ||
            primary != expected.front()) {
            ++failures;
            if (++failed[command] <= 2) {
                ADD_FAILURE() << "case " << number << ": " << command << " " << entry["language"]
                              << "\nfrom " << entry["lines"].dump() << " "
                              << entry["selections"].dump() << "\nVS Code "
                              << entry["expectedLines"].dump() << " "
                              << entry["expectedSelections"].dump() << "\nAnvil "
                              << json(document.text().to_string()).dump() << " " << json(got).dump()
                              << " primary " << json(primary).dump();
            }
        }
    }
    EXPECT_EQ(failures, 0) << json(failed).dump();
    EXPECT_EQ(number, 4000);
}

namespace {

Document document_of(const std::string& text, std::vector<Selection> selections) {
    Document document(*Text::from_utf8(text));
    EXPECT_TRUE(document.set_selections(SelectionSet::from(std::move(selections))).has_value());
    return document;
}

} // namespace

// What `Intl.Collator` of Node.js orders these as.
TEST(TextSortKey, TextsOrderAsJavaScriptsCollatorOrdersThem) {
    const std::vector<std::string> ordered = {"\ta",  "\va", " a", "_a",       "1",   "a",  "A",
                                              "a\tb", "a b", "a1", "a10",      "a19", "a2", "ab",
                                              "b",    "e",   "E",  "\xC3\xA9", "f"};
    for (std::size_t i = 1; i < ordered.size(); ++i) {
        EXPECT_LT(text_sort_key(ordered[i - 1]), text_sort_key(ordered[i]))
            << ordered[i - 1] << " / " << ordered[i];
    }
    // Symbols outside ASCII are among its punctuation, and a digit with a mark is a digit.
    const std::vector<std::string> symbols = {"_a", "\u2014a", "\u00B0a", "\u00A9a", "\u2192a",
                                              "+a", "~a",      "1",       "\u00B9",  "2",
                                              "a",  "\u24D0",  "A"};
    for (std::size_t i = 1; i < symbols.size(); ++i) {
        EXPECT_LT(text_sort_key(symbols[i - 1]), text_sort_key(symbols[i]))
            << symbols[i - 1] << " / " << symbols[i];
    }
    // What the collator ignores leaves two texts equal.
    EXPECT_EQ(text_sort_key("a\x01"), text_sort_key("a"));
    // File names still compare their numbers as numbers.
    EXPECT_TRUE(compare_file_names("a2", "a10") < 0);
}

TEST(LineCommands, EachCommandIsAnUndoStepOfItsOwn) {
    const IndentSupport plaintext = support_of("plaintext");
    const TypingRules rules{.indent = &plaintext};
    for (const char* command : {"deleteLines", "insertLineAfter", "insertLineBefore", "joinLines",
                                "sortLinesAscending", "sortLinesDescending"}) {
        SCOPED_TRACE(command);
        const std::string start = "b\nc\na";
        Document document = document_of(start, {Selection::caret(3)});
        EditController controller(document);
        controller.type("x");
        const std::string typed = document.text().to_string();
        ASSERT_TRUE(run(controller, command, rules).change.has_value());
        const std::string after = document.text().to_string();
        ASSERT_NE(after, typed);
        controller.type("y");
        controller.undo();
        EXPECT_EQ(document.text().to_string(), after);
        controller.undo();
        EXPECT_EQ(document.text().to_string(), typed);
    }
}

TEST(LineCommands, ADocumentWithNothingInItHasNoLineToDeleteOrJoinOrSort) {
    Document document = document_of("", {Selection::caret(0)});
    EditController controller(document);
    EXPECT_FALSE(controller.delete_lines().changed_anything());
    EXPECT_FALSE(controller.join_lines().changed_anything());
    EXPECT_FALSE(controller.sort_lines(false).changed_anything());
}

TEST(LineCommands, ASelectionThatCannotBeSortedStopsTheOthers) {
    Document document = document_of("b\na\nc", {Selection{0, 3}, Selection{4, 5}});
    EditController controller(document);
    EXPECT_FALSE(controller.sort_lines(false).changed_anything());
    EXPECT_EQ(document.text().to_string(), "b\na\nc");
}
