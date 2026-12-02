// Tests of indentation: the sequences recorded from VS Code's own editor
// (tests/core/data/indent_cases.json, `node scripts/generate-indent-cases.mjs`) and cases written
// out for what the recording has no tokens for.
#include "anvil/core/editing.hpp"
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

// What the window makes of the built-in configurations of a language.
struct Language {
    PairRules pairs;
    std::optional<IndentSupport> indent;

    explicit Language(const std::string& id) {
        const LanguagePairs* found = builtin_language_pairs(id);
        const LanguagePairs entry = found ? *found : LanguagePairs{};
        const LanguageComments* comments = builtin_language_comments(id);
        pairs = pair_rules(entry, comments ? *comments : LanguageComments{});
        const LanguageIndentation* indentation = builtin_language_indentation(id);
        if (found || indentation) {
            std::vector<std::string> problems;
            indent = IndentSupport::create(entry.brackets.value_or(std::vector<CharacterPair>{}),
                                           indentation ? *indentation : LanguageIndentation{},
                                           &problems);
            EXPECT_TRUE(problems.empty()) << id << ": " << problems.front();
        }
    }

    TypingRules rules() const {
        return {.pairs = &pairs, .indent = indent ? &*indent : nullptr};
    }
};

AutoIndent level_of(const std::string& name) {
    return name == "none"       ? AutoIndent::none
           : name == "keep"     ? AutoIndent::keep
           : name == "brackets" ? AutoIndent::brackets
           : name == "advanced" ? AutoIndent::advanced
                                : AutoIndent::full;
}

std::vector<std::array<std::size_t, 4>> cursors_of(const Document& document) {
    std::vector<std::array<std::size_t, 4>> cursors;
    for (const Selection& selection : document.selections().all()) {
        const Position anchor = document.text().position_at(selection.anchor);
        const Position active = document.text().position_at(selection.active);
        cursors.push_back({anchor.line + 1, anchor.column + 1, active.line + 1, active.column + 1});
    }
    std::ranges::sort(cursors);
    return cursors;
}

} // namespace

TEST(IndentRules, MatchesVisualStudioCode) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/indent_cases.json");
    ASSERT_TRUE(file.is_open());
    const json recorded = json::parse(file);

    std::map<std::string, Language> languages;
    std::map<std::string, int> failed;
    int failures = 0;
    std::size_t index = 0;
    for (const json& item : recorded["cases"]) {
        const std::string id = item["language"];
        const Language& language = languages.try_emplace(id, id).first->second;
        TypingRules rules = language.rules();
        rules.auto_indent = level_of(item["autoIndent"]);
        rules.indentation = {item["tabSize"].get<std::size_t>(), item["insertSpaces"].get<bool>()};
        rules.trim_auto_whitespace = item["trimAutoWhitespace"];

        std::string text;
        for (std::size_t i = 0; i < item["lines"].size(); ++i) {
            text += (i ? "\n" : "") + item["lines"][i].get<std::string>();
        }
        Document document(*Text::from_utf8(text));
        std::vector<Selection> selections;
        for (const json& c : item["selections"]) {
            const auto offset = [&](std::size_t at) {
                return document.text().offset_at(
                    {c[at].get<std::size_t>() - 1, c[at + 1].get<std::size_t>() - 1});
            };
            selections.push_back({offset(0), offset(2)});
        }
        ASSERT_TRUE(document.set_selections(SelectionSet::from(selections)).has_value());
        EditController controller(document);
        controller.set_tab_size(rules.indentation.tab_size);

        std::size_t number = 0;
        for (const json& step : item["steps"]) {
            const std::string kind = step[0];
            if (kind == "type") {
                controller.type_character(step[1].get<std::string>(), rules);
                controller.close_typed_pair();
            } else if (kind == "enter") {
                controller.insert_newline(rules);
            } else if (kind == "tab") {
                controller.tab(rules);
            } else if (kind == "indent") {
                controller.indent_lines(rules.indentation.insert_spaces, rules);
            } else if (kind == "outdent") {
                controller.outdent_lines(rules.indentation.insert_spaces, rules);
            } else if (kind == "left") {
                controller.move(Motion::left);
            } else if (kind == "right") {
                controller.move(Motion::right);
            } else {
                controller.undo();
            }
            auto expected = step[3].get<std::vector<std::array<std::size_t, 4>>>();
            std::ranges::sort(expected);
            if (document.text().to_string() != step[2].get<std::string>() ||
                cursors_of(document) != expected) {
                ++failures;
                if (++failed[id + " " + kind + " " + item["autoIndent"].get<std::string>()] == 1 &&
                    failed.size() <= 14) {
                    std::string history;
                    for (std::size_t i = 0; i <= number; ++i) {
                        history += item["steps"][i][0].get<std::string>() + ":" +
                                   item["steps"][i][1].dump() + " ";
                    }
                    ADD_FAILURE() << "case " << index << " " << id << " " << item["autoIndent"]
                                  << " tab " << item["tabSize"] << " spaces "
                                  << item["insertSpaces"] << " trim " << item["trimAutoWhitespace"]
                                  << "\nstart " << item["lines"].dump() << " "
                                  << item["selections"].dump() << "\n"
                                  << history << "\nexpected " << step[2].dump() << " "
                                  << step[3].dump() << "\ngot      "
                                  << json(document.text().to_string()).dump() << " "
                                  << json(cursors_of(document)).dump();
                }
                break;
            }
            ++number;
        }
        ++index;
    }
    EXPECT_EQ(failures, 0) << json(failed).dump(1);
    EXPECT_EQ(index, 3000u);
}

namespace {

class FixedSpans final : public Highlighter {
public:
    std::map<std::size_t, std::vector<HighlightSpan>> lines;

    std::vector<HighlightSpan> spans(std::size_t line) const override {
        const auto found = lines.find(line);
        return found == lines.end() ? std::vector<HighlightSpan>{} : found->second;
    }
    std::string_view root_scope() const override {
        return "source.test";
    }
    std::uint64_t version() const override {
        return 1;
    }
};

// A document with the caret where `|` is, in C++.
struct Editing {
    Language language{"cpp"};
    FixedSpans spans;
    TypingRules rules = language.rules();
    Document document;
    EditController controller{document};

    explicit Editing(std::string marked) {
        const std::size_t caret = marked.find('|');
        marked.erase(caret, 1);
        controller.replace_ranges({{0, 0, marked}});
        document.mark_saved();
        EXPECT_TRUE(
            document.set_selections(SelectionSet::from({Selection::caret(caret)})).has_value());
    }

    void type(const std::string& characters) {
        for (const char c : characters) {
            controller.type_character(std::string_view(&c, 1), rules);
            controller.close_typed_pair();
        }
    }
    void enter() {
        controller.insert_newline(rules);
    }
    std::string marked() const {
        std::string text = document.text().to_string();
        text.insert(document.selections().primary().active, "|");
        return text;
    }
};

} // namespace

TEST(Indentation, EnterBetweenBracesPutsTheClosingOneOnALineOfItsOwn) {
    Editing editing("int main() |");
    editing.type("{\n");
    EXPECT_EQ(editing.marked(), "int main() {\n    |\n}");
    editing.type("x;");
    editing.enter();
    EXPECT_EQ(editing.marked(), "int main() {\n    x;\n    |\n}");
}

TEST(Indentation, ABracketInACommentOrStringDoesNotIndent) {
    Editing plain("// {|");
    plain.enter();
    EXPECT_EQ(plain.marked(), "// {\n    |");
    Editing highlighted("// {|");
    highlighted.spans.lines[0] = {{0, 4, "comment.line"}};
    highlighted.rules.highlighter = &highlighted.spans;
    highlighted.enter();
    EXPECT_EQ(highlighted.marked(), "// {\n|");
}

// Without indentation rules, so that the bracket alone says where the line goes.
TEST(Indentation, ATypedClosingBracketGoesByTheOpeningOneOutsideStrings) {
    const Language language("plaintext");
    const std::string text = "  {\n      \"{\"\n      |";
    Editing plain(text);
    plain.rules = language.rules();
    plain.type("}");
    EXPECT_EQ(plain.marked(), "  {\n      \"{\"\n      }|");
    Editing highlighted(text);
    highlighted.rules = language.rules();
    highlighted.spans.lines[1] = {{6, 9, "string.quoted.double"}};
    highlighted.rules.highlighter = &highlighted.spans;
    highlighted.type("}");
    EXPECT_EQ(highlighted.marked(), "  {\n      \"{\"\n  }|");
}

TEST(Indentation, ALineThatTheRulesOutdentStartsAnUndoStep) {
    Editing editing("{\n    a;|");
    editing.enter();
    editing.type("}x");
    EXPECT_EQ(editing.marked(), "{\n    a;\n}x|");
    editing.controller.undo();
    EXPECT_EQ(editing.marked(), "{\n    a;\n    |");
}

// Without indentation rules the bracket alone says where the line goes.
TEST(Indentation, TheOutdentOfATypedBracketIsPartOfTheTypingBeforeIt) {
    const Language plaintext("plaintext");
    Editing editing("{\n    a;|");
    editing.rules = plaintext.rules();
    editing.enter();
    editing.type("}");
    EXPECT_EQ(editing.marked(), "{\n    a;\n}|");
    editing.type("x");
    editing.controller.undo();
    EXPECT_EQ(editing.marked(), "{\n    a;\n}|");
    editing.controller.undo();
    EXPECT_EQ(editing.marked(), "{\n    a;|");
}

TEST(Indentation, WhiteSpaceThatEnterLeftAloneGoesWithTheNextEdit) {
    Editing editing("    a|");
    editing.enter();
    EXPECT_EQ(editing.marked(), "    a\n    |");
    editing.enter();
    EXPECT_EQ(editing.marked(), "    a\n\n    |");
    // A character on the line keeps its indentation.
    editing.type("b");
    editing.enter();
    EXPECT_EQ(editing.marked(), "    a\n\n    b\n    |");
}

TEST(Indentation, WhiteSpaceStaysWhenTrimmingIsOffOrTheTextChangedElsewhere) {
    Editing off("    a|");
    off.rules.trim_auto_whitespace = false;
    off.enter();
    off.enter();
    EXPECT_EQ(off.marked(), "    a\n    \n    |");

    Editing outside("    a|");
    outside.enter();
    const Edit edit{5, 5, "x"};
    ASSERT_TRUE(outside.document.apply_edits(std::span(&edit, 1)).has_value());
    outside.enter();
    EXPECT_EQ(outside.marked(), "    ax\n    \n    |");
}

TEST(Indentation, WhiteSpaceStaysWhenTheNextEditIsAwayFromACaret) {
    Editing editing("a\n    b|");
    editing.enter();
    editing.controller.replace_ranges({{0, 0, "x"}});
    EXPECT_EQ(editing.document.text().to_string(), "xa\n    b\n    ");
}

TEST(Indentation, ABlockCommentGoesOnInJavaScript) {
    Editing editing("|");
    const Language javascript("javascript");
    editing.rules = javascript.rules();
    editing.type("/**");
    editing.enter();
    EXPECT_EQ(editing.marked(), "/**\n * |\n */");
    editing.type("text");
    editing.enter();
    EXPECT_EQ(editing.marked(), "/**\n * text\n * |\n */");
}

TEST(Indentation, TabOnABlankLineFollowsTheLinesAboveIt) {
    Editing block("int f() {\n|");
    block.controller.tab(block.rules);
    EXPECT_EQ(block.marked(), "int f() {\n    |");

    // A line that already reaches the `*` of a block comment is not pulled back: Tab goes on to
    // the next tab stop.
    Editing comment("  /**\n   * text\n   |");
    comment.controller.tab(comment.rules);
    EXPECT_EQ(comment.marked(), "  /**\n   * text\n    |");
}

TEST(Indentation, IndentAndOutdentKeepTheAlignmentOfABlockComment) {
    const Language javascript("javascript");
    Editing indent("  /**\n   * text|");
    indent.rules = javascript.rules();
    indent.controller.indent_lines(true, indent.rules);
    EXPECT_EQ(indent.marked(), "  /**\n     * text|");

    Editing outdent("  /**\n       * text|");
    outdent.rules = javascript.rules();
    outdent.controller.outdent_lines(true, outdent.rules);
    EXPECT_EQ(outdent.marked(), "  /**\n     * text|");

    // A line that only has its alignment has nothing to outdent.
    Editing aligned("  /**\n * text|");
    aligned.rules = javascript.rules();
    EXPECT_FALSE(aligned.controller.outdent_lines(true, aligned.rules).changed_anything());
    EXPECT_EQ(aligned.marked(), "  /**\n * text|");
    Editing blank("  /**\n |");
    blank.rules = javascript.rules();
    EXPECT_FALSE(blank.controller.outdent_lines(true, blank.rules).changed_anything());
    EXPECT_EQ(blank.marked(), "  /**\n |");

    // The alignment of one comment line is that of the line above it.
    Editing lines("  /**\n   * a\n   * b\n   * c|");
    lines.rules = javascript.rules();
    ASSERT_TRUE(lines.document.set_selections(SelectionSet::from({{6, 26}})).has_value());
    lines.controller.indent_lines(true, lines.rules);
    EXPECT_EQ(lines.document.text().to_string(), "  /**\n     * a\n     * b\n     * c");

    // Without rules for Enter the indentation is all there is.
    Editing plain("  /**\n   * text|");
    plain.rules = TypingRules{};
    plain.controller.indent_lines(true, plain.rules);
    EXPECT_EQ(plain.marked(), "  /**\n    * text|");
}

TEST(Indentation, ALineAfterTheEndOfABlockCommentIsNotAlignedWithIt) {
    // The rule of the end of a comment takes a space off what Enter adds, so the line after it has
    // none of the alignment that the lines of the comment have.
    const Language javascript("javascript");
    Editing editing("  /**\n   * a\n   */\n   x|");
    editing.rules = javascript.rules();
    ASSERT_TRUE(editing.document.set_selections(SelectionSet::from({{6, 23}})).has_value());
    editing.controller.indent_lines(true, editing.rules);
    EXPECT_EQ(editing.document.text().to_string(), "  /**\n     * a\n     */\n    x");
}

TEST(Indentation, AtMostALevelOfSpacesIsAlignment) {
    LanguageIndentation indentation;
    OnEnterRule rule;
    rule.before_text = {"^x", ""};
    rule.append_text = "      ";
    indentation.on_enter = {rule};
    const IndentSupport support = IndentSupport::create({}, indentation);
    Editing editing("x\n       y|");
    editing.rules = TypingRules{.indent = &support};
    editing.controller.indent_lines(true, editing.rules);
    EXPECT_EQ(editing.marked(), "x\n        y|");
}

TEST(Indentation, ALineTooLongToParseGivesNoAlignment) {
    const Language javascript("javascript");
    Editing editing("  /** " + std::string(max_highlighted_line_units, 'x') + "\n   * text|");
    editing.rules = javascript.rules();
    editing.controller.indent_lines(true, editing.rules);
    EXPECT_TRUE(editing.document.text().to_string().ends_with("\n    * text"));
}

TEST(Indentation, TheIndentationIsWrittenAsTheDocumentIsIndented) {
    EXPECT_EQ(normalize_indentation("\t  x ", {4, true}), "      x ");
    EXPECT_EQ(normalize_indentation("      x", {4, false}), "\t  x");
    EXPECT_EQ(normalize_indentation("  \tx", {4, false}), "\tx");
    EXPECT_EQ(normalize_indentation("", {4, true}), "");
    Editing tabs("\t{|");
    tabs.rules.indentation = {4, false};
    tabs.enter();
    EXPECT_EQ(tabs.marked(), "\t{\n\t\t|");
}

TEST(Indentation, WithoutBracketsOrRulesALineKeepsItsIndentation) {
    Editing editing("  x {|");
    editing.rules.indent = nullptr;
    editing.enter();
    EXPECT_EQ(editing.marked(), "  x {\n  |");
}
