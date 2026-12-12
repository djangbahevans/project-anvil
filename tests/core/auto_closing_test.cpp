// Tests of completing, stepping over, deleting and surrounding with pairs: the sequences recorded
// from VS Code's own editor (tests/core/data/auto_closing_cases.json,
// `node scripts/generate-auto-closing-cases.mjs`) and cases written out for what the recording has
// no tokens or settings for.
#include "anvil/core/editing.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <numeric>
#include <string>
#include <vector>

using namespace anvil::core;
using json = nlohmann::json;

namespace {

PairRules rules_of(const std::string& language) {
    const LanguagePairs* pairs = builtin_language_pairs(language);
    EXPECT_NE(pairs, nullptr) << language;
    const LanguageComments* comments = builtin_language_comments(language);
    return pairs ? pair_rules(*pairs, comments ? *comments : LanguageComments{}) : PairRules{};
}

class FixedSpans final : public Highlighter {
public:
    std::map<std::size_t, std::vector<HighlightSpan>> lines;
    mutable std::size_t asked = 0;

    std::vector<HighlightSpan> spans(std::size_t line) const override {
        ++asked;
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

// A document with a caret at every `|` of `marked`, typed into as the editor view does it.
struct Typing {
    PairRules pairs;
    TypingRules rules;
    Document document;
    EditController controller{document};

    explicit Typing(const std::string& language, const std::string& marked)
        : pairs(rules_of(language)) {
        rules.pairs = &pairs;
        std::string text;
        std::vector<Selection> carets;
        for (const char c : marked) {
            if (c == '|') {
                carets.push_back(Selection::caret(text.size()));
            } else {
                text += c;
            }
        }
        controller.replace_ranges({{0, 0, text}});
        document.mark_saved();
        EXPECT_TRUE(document.set_selections(SelectionSet::from(std::move(carets))).has_value());
    }

    void type(const std::string& characters) {
        for (const char c : characters) {
            controller.type_character(std::string_view(&c, 1), rules);
            controller.close_typed_pair();
        }
    }
    void backspace() {
        controller.delete_backward(rules);
    }
    void select(std::size_t anchor, std::size_t active) {
        controller.select({anchor, active});
    }

    std::string marked() const {
        std::string text = document.text().to_string();
        const auto& selections = document.selections().all();
        for (auto selection = selections.rbegin(); selection != selections.rend(); ++selection) {
            text.insert(selection->active, "|");
        }
        return text;
    }
};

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

AutoClosing strategy_of(const std::string& name) {
    return name == "always"             ? AutoClosing::always
           : name == "beforeWhitespace" ? AutoClosing::before_whitespace
           : name == "never"            ? AutoClosing::never
                                        : AutoClosing::language_defined;
}

AutoClosingEdit edit_strategy_of(const std::string& name) {
    return name == "always"  ? AutoClosingEdit::always
           : name == "never" ? AutoClosingEdit::never
                             : AutoClosingEdit::inserted;
}

AutoSurround surround_of(const std::string& name) {
    return name == "quotes"     ? AutoSurround::quotes
           : name == "brackets" ? AutoSurround::brackets
           : name == "never"    ? AutoSurround::never
                                : AutoSurround::language_defined;
}

} // namespace

TEST(AutoClosing, MatchesVisualStudioCode) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/auto_closing_cases.json");
    ASSERT_TRUE(file.is_open());
    const json recorded = json::parse(file);

    int failures = 0;
    std::size_t index = 0;
    for (const json& item : recorded["cases"]) {
        SCOPED_TRACE("case " + std::to_string(index++) + " " + item.dump());
        const PairRules pairs = rules_of(item["language"]);
        const TypingRules rules{.pairs = &pairs,
                                .brackets = strategy_of(item["autoClosingBrackets"]),
                                .quotes = strategy_of(item["autoClosingQuotes"]),
                                .comments = strategy_of(item["autoClosingComments"]),
                                .surround = surround_of(item["autoSurround"]),
                                .delete_pairs = edit_strategy_of(item["autoClosingDelete"]),
                                .overtype = edit_strategy_of(item["autoClosingOvertype"])};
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
        std::vector<std::uint64_t> ranks(selections.size());
        std::iota(ranks.begin(), ranks.end(), std::uint64_t{0});
        ASSERT_TRUE(document.set_selections(SelectionSet::from(selections, 0, ranks)).has_value());
        EditController controller(document);

        std::size_t number = 0;
        for (const json& step : item["steps"]) {
            const std::string kind = step[0];
            if (kind == "type") {
                controller.type_character(step[1].get<std::string>(), rules);
                controller.close_typed_pair();
            } else if (kind == "back") {
                controller.delete_backward(rules);
            } else if (kind == "delete") {
                controller.delete_forward();
            } else if (kind == "left") {
                controller.move(Motion::left);
            } else if (kind == "right") {
                controller.move(Motion::right);
            } else if (kind == "outside") {
                if (const json& edit = step[1]; edit.is_array()) {
                    const auto offset = [&](std::size_t line, std::size_t column) {
                        return document.text().offset_at({line - 1, column - 1});
                    };
                    const Edit change{offset(edit[0], edit[1]), offset(edit[2], edit[3]),
                                      edit[4].get<std::string>()};
                    const auto applied = document.apply_edits(std::span(&change, 1));
                    ASSERT_TRUE(applied.has_value());
                    controller.follow_outside_change(*applied);
                }
            } else {
                controller.undo();
            }
            std::vector<std::array<std::size_t, 4>> expected =
                step[3].get<std::vector<std::array<std::size_t, 4>>>();
            std::ranges::sort(expected);
            const bool same = document.text().to_string() == step[2].get<std::string>() &&
                              cursors_of(document) == expected;
            if (!same) {
                ADD_FAILURE() << "step " << number << ": " << step.dump() << "\ngot "
                              << json(document.text().to_string()).dump() << " "
                              << json(cursors_of(document)).dump();
                ++failures;
                break;
            }
            ++number;
        }
        ASSERT_LT(failures, 8);
    }
    EXPECT_EQ(index, 1953u);
}

TEST(AutoClosing, BackspaceResolvesIndentationInCaretCreationOrder) {
    for (const bool descending : {false, true}) {
        SCOPED_TRACE(descending);
        Document document(*Text::from_utf8("    x\nfoo"));
        EditController controller(document);
        controller.add_caret(descending ? 3 : 2);
        controller.add_caret(descending ? 2 : 3);
        const SelectionSet before = document.selections();
        const auto ranks = before.ranks();
        const std::string expected = descending ? " x\nfoo" : "  x\nfoo";

        controller.delete_backward();
        EXPECT_EQ(document.text().to_string(), expected);
        EXPECT_EQ(document.selections().all(), (std::vector{Selection::caret(0)}));

        controller.undo();
        EXPECT_EQ(document.text().to_string(), "    x\nfoo");
        EXPECT_EQ(document.selections(), before);
        EXPECT_EQ(document.selections().ranks(), ranks);

        controller.delete_backward();
        EXPECT_EQ(document.text().to_string(), expected);
        EXPECT_EQ(document.selections().all(), (std::vector{Selection::caret(0)}));
    }
}

TEST(AutoClosing, BackspaceKeepsSurvivingCaretOrderAndTheActiveCaret) {
    for (const bool active_survives : {false, true}) {
        SCOPED_TRACE(active_survives);
        Document document(*Text::from_utf8("        x"));
        EditController controller(document);
        controller.select(Selection::caret(active_survives ? 0 : 6));
        controller.add_caret(active_survives ? 3 : 0);
        controller.add_caret(active_survives ? 6 : 3);
        const SelectionSet before = document.selections();
        const std::vector<std::uint64_t> expected_ranks =
            active_survives ? std::vector<std::uint64_t>{0, 1} : std::vector<std::uint64_t>{1, 0};

        for (int attempt = 0; attempt < 2; ++attempt) {
            controller.delete_backward();
            EXPECT_EQ(document.text().to_string(), "   x");
            EXPECT_EQ(document.selections().all(),
                      (std::vector{Selection::caret(0), Selection::caret(1)}));
            EXPECT_EQ(document.selections().ranks(), expected_ranks);
            EXPECT_EQ(document.selections().primary(), Selection::caret(active_survives ? 1 : 0));

            controller.undo();
            EXPECT_EQ(document.text().to_string(), "        x");
            EXPECT_EQ(document.selections(), before);
            EXPECT_EQ(document.selections().ranks(), before.ranks());
        }
    }
}

TEST(AutoClosing, ThePairsOfALanguageAreCompletedSteppedOverAndDeleted) {
    Typing typing("cpp", "|");
    typing.type("(");
    EXPECT_EQ(typing.marked(), "(|)");
    typing.type("a)");
    EXPECT_EQ(typing.marked(), "(a)|");
    typing.type(";[");
    EXPECT_EQ(typing.marked(), "(a);[|]");
    typing.backspace();
    EXPECT_EQ(typing.marked(), "(a);|");
}

TEST(AutoClosing, AClosingCharacterThatWasNotInsertedByTypingIsTypedAndKeptByBackspace) {
    Typing typing("cpp", "(|)");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|)");
    Typing empty("cpp", "(|)");
    empty.backspace();
    EXPECT_EQ(empty.marked(), "|)");
}

TEST(AutoClosing, APairIsForgottenOnceTheCaretHasLeftIt) {
    Typing typing("cpp", "|");
    typing.type("(");
    typing.controller.move(Motion::right);
    typing.controller.move(Motion::left);
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|)");
}

TEST(AutoClosing, APairIsFollowedThroughOtherEditsOfTheController) {
    Typing typing("cpp", "|");
    typing.type("(");
    typing.controller.paste("one two");
    typing.controller.delete_word_left();
    typing.controller.replace_ranges({{0, 0, "f"}});
    EXPECT_EQ(typing.marked(), "f(one |)");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "f(one )|");
}

namespace {

// Changes the text as an extension or another view of the document does, and optionally tells the
// controller.
void change_elsewhere(Typing& typing, const Edit& edit, bool tell = true) {
    const auto change = typing.document.apply_edits(std::span(&edit, 1));
    ASSERT_TRUE(change.has_value());
    if (tell) {
        typing.controller.follow_outside_change(*change);
    }
}

} // namespace

TEST(AutoClosing, APairIsForgottenAfterAChangeThatTheControllerWasNotToldAbout) {
    Typing typing("cpp", "|");
    typing.type("(");
    change_elsewhere(typing, {2, 2, "x"}, false);
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|)x");
}

TEST(AutoClosing, AnEditAfterAChangeThatTheControllerWasNotToldAboutDoesNotBringThePairBack) {
    Typing typing("cpp", "|");
    typing.type("(");
    change_elsewhere(typing, {2, 2, "x"}, false);
    typing.controller.paste("y");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "(y)|)x");
}

TEST(AutoClosing, APairIsFollowedThroughAChangeThatTheControllerWasToldAbout) {
    Typing typing("cpp", "|");
    typing.type("(");
    change_elsewhere(typing, {0, 0, "f"});
    change_elsewhere(typing, {3, 3, ";"});
    EXPECT_EQ(typing.marked(), "f(|);");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "f()|;");
}

TEST(AutoClosing, APairIsFollowedThroughALineBreakThatAnEditPutsBeforeIt) {
    Typing typing("cpp", "|");
    typing.type("(a");
    change_elsewhere(typing, {0, 0, "x\n"});
    EXPECT_EQ(typing.marked(), "x\n(a|)");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "x\n(a)|");
}

TEST(AutoClosing, APairIsFollowedThroughAnEditInsideIt) {
    Typing typing("cpp", "|");
    typing.type("(ab");
    change_elsewhere(typing, {1, 1, "x"});
    EXPECT_EQ(typing.marked(), "(xab|)");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "(xab)|");
}

TEST(AutoClosing, APairStaysWhenAnEditTakesItsOpeningCharacter) {
    Typing typing("cpp", "|");
    typing.type("(a");
    change_elsewhere(typing, {0, 1, ""});
    EXPECT_EQ(typing.marked(), "a|)");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "a)|");
}

TEST(AutoClosing, APairIsForgottenWhenAnEditOutsideTheControllerBreaksItOverLines) {
    Typing typing("cpp", "|");
    typing.type("(a");
    change_elsewhere(typing, {1, 1, "\n"});
    typing.type(")");
    EXPECT_EQ(typing.marked(), "(\na)|)");
}

TEST(AutoClosing, OvertypeAlwaysStepsOverAnyClosingCharacter) {
    Typing typing("cpp", "(|)");
    typing.rules.overtype = AutoClosingEdit::always;
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|");
    // A quote after a backslash is part of the string.
    Typing escaped("cpp", "\"\\|\"");
    escaped.rules.overtype = AutoClosingEdit::always;
    escaped.type("\"");
    EXPECT_EQ(escaped.marked(), "\"\\\"|\"");
}

TEST(AutoClosing, OvertypeNeverTypesTheClosingCharacterOverOneThatTypingInserted) {
    Typing typing("cpp", "|");
    typing.rules.overtype = AutoClosingEdit::never;
    typing.type("(");
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|)");
}

TEST(AutoClosing, SteppingOverACharacterThatTypingDidNotInsertIsAnUndoStep) {
    Typing typing("cpp", "(|)");
    typing.rules.overtype = AutoClosingEdit::always;
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "(|)");
}

TEST(AutoClosing, SteppingOverACharacterAfterAnotherKindOfEditIsAnUndoStep) {
    Typing typing("cpp", "|");
    typing.type("(a");
    typing.controller.delete_backward();
    typing.type(")");
    EXPECT_EQ(typing.marked(), "()|");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "(|)");
}

TEST(AutoClosing, DeleteAlwaysRemovesAnyPairAndNeverKeepsTheClosingCharacter) {
    Typing always("cpp", "(|)");
    always.rules.delete_pairs = AutoClosingEdit::always;
    always.backspace();
    EXPECT_EQ(always.marked(), "|");

    Typing never("cpp", "|");
    never.rules.delete_pairs = AutoClosingEdit::never;
    never.type("(");
    never.backspace();
    EXPECT_EQ(never.marked(), "|)");
}

TEST(AutoClosing, APairThatIsBrokenOverLinesIsForgotten) {
    Typing typing("cpp", "|");
    typing.type("(");
    typing.controller.insert_newline({});
    typing.type(")");
    EXPECT_EQ(typing.marked(), "(\n)|)");
}

TEST(AutoClosing, AutoClosingStartsAnUndoStepThatTypingGoesOn) {
    Typing typing("cpp", "|");
    typing.type("f(ab)c");
    EXPECT_EQ(typing.marked(), "f(ab)c|");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "f|");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "|");
}

TEST(AutoClosing, TheClosingPartOfALongerOpeningIsAnUndoStepOfItsOwn) {
    Typing typing("cpp", "|");
    typing.type("/*");
    EXPECT_EQ(typing.marked(), "/*|*/");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "/*|");
}

TEST(AutoClosing, OneKeystrokeAtSeveralCursorsIsOneUndoStep) {
    Typing typing("cpp", "|\n|");
    typing.type("{");
    EXPECT_EQ(typing.marked(), "{|}\n{|}");
    typing.controller.undo();
    EXPECT_EQ(typing.marked(), "|\n|");
}

TEST(AutoClosing, SelectionsAreSurroundedInOneUndoStep) {
    Typing typing("cpp", "one two|");
    typing.select(4, 7);
    typing.type("[");
    EXPECT_EQ(typing.document.text().to_string(), "one [two]");
    EXPECT_EQ(typing.document.selections().primary(), (Selection{5, 8}));
    typing.type("\"");
    EXPECT_EQ(typing.document.text().to_string(), "one [\"two\"]");
    typing.controller.undo();
    EXPECT_EQ(typing.document.text().to_string(), "one [two]");
}

TEST(AutoClosing, NoPairsMeanPlainTyping) {
    Typing typing("cpp", "|");
    typing.rules.pairs = nullptr;
    typing.type("(\"");
    EXPECT_EQ(typing.marked(), "(\"|");
    typing.backspace();
    EXPECT_EQ(typing.marked(), "(|");
}

TEST(AutoClosing, NeitherBracketsNorQuotesCompletedMeansNoPairDelete) {
    Typing typing("cpp", "|");
    typing.type("(");
    typing.rules.brackets = AutoClosing::never;
    typing.rules.quotes = AutoClosing::never;
    typing.backspace();
    EXPECT_EQ(typing.marked(), "|)");
}

TEST(AutoClosing, NotInKeepsAPairFromBeingCompletedInAStringOrComment) {
    // `'` is not completed in strings and comments, `"` only not in strings.
    struct Case {
        const char* scope;
        const char* typed;
        const char* expected;
    };
    for (const Case& c :
         {Case{"comment.line", "'", "x '|"}, Case{"comment.line", "\"", "x \"|\""},
          Case{"string.quoted.double", "'", "x '|"}, Case{"string.quoted.double", "\"", "x \"|"},
          Case{"constant.character.escape", "\"", "x \"|"},
          Case{"keyword.control", "'", "x '|'"}}) {
        SCOPED_TRACE(std::string(c.scope) + " " + c.typed);
        Typing typing("cpp", "x |");
        FixedSpans spans;
        spans.lines[0] = {{0, 2, c.scope}};
        typing.rules.highlighter = &spans;
        typing.type(c.typed);
        EXPECT_EQ(typing.marked(), c.expected);
    }
}

TEST(AutoClosing, TheTokenBeforeTheCaretDecidesNotTheOneAfterIt) {
    Typing typing("cpp", "x |y");
    FixedSpans spans;
    spans.lines[0] = {{2, 3, "comment.line"}};
    typing.rules.highlighter = &spans;
    typing.rules.quotes = AutoClosing::always;
    typing.type("'");
    EXPECT_EQ(typing.marked(), "x '|'y");
}

TEST(AutoClosing, TheKindOfATokenIsReadFromItsScope) {
    EXPECT_EQ(token_type_of("comment.block.documentation"), TokenType::comment);
    EXPECT_EQ(token_type_of("string.quoted.single"), TokenType::string);
    EXPECT_EQ(token_type_of("string.regexp"), TokenType::regex);
    EXPECT_EQ(token_type_of("constant.character.escape"), TokenType::string);
    EXPECT_EQ(token_type_of("punctuation.definition.tag"), TokenType::other);
    EXPECT_EQ(token_type_of("support.stringify"), TokenType::other);
    EXPECT_EQ(token_type_of(""), TokenType::other);
}

TEST(AutoClosing, ABracketIsNotCompletedBeforeAClosingBracketThatWaitsForIt) {
    Typing unmatched("cpp", "f|a)");
    unmatched.type("(");
    EXPECT_EQ(unmatched.marked(), "f(|a)");

    const PairRules pairs = rules_of("cpp");
    const Text matched = *Text::from_utf8("() (a) [)]");
    EXPECT_FALSE(has_unmatched_closing_bracket_after(matched, 0, "{", pairs, nullptr));
    EXPECT_TRUE(has_unmatched_closing_bracket_after(matched, 0, "(", pairs, nullptr));
    EXPECT_FALSE(has_unmatched_closing_bracket_after(matched, 10, "(", pairs, nullptr));
    EXPECT_FALSE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("(\n\n)"), 1, "(", pairs, nullptr));
    // The bracket that closes an outer pair leaves the ones inside it open.
    EXPECT_TRUE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("[(])"), 0, "(", pairs, nullptr));
}

TEST(AutoClosing, MultiCharacterBracketsLeaveInnerOpenersUnmatched) {
    const PairRules pairs = rules_of("html");
    const Text text = *Text::from_utf8("<!--(-->)");
    EXPECT_TRUE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, nullptr));
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, text.size(), "(", pairs, nullptr));
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "<!--", pairs, nullptr));

    const Text orphan = *Text::from_utf8("-->");
    EXPECT_TRUE(has_unmatched_closing_bracket_after(orphan, 0, "<!--", pairs, nullptr));
    EXPECT_FALSE(has_unmatched_closing_bracket_after(orphan, 1, "<!--", pairs, nullptr));
}

TEST(AutoClosing, TheLongestBracketTokenWins) {
    PairRules pairs;
    pairs.brackets = {{"(", ")"}, {"((", "))"}};
    const Text text = *Text::from_utf8("(( )");
    EXPECT_TRUE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, nullptr));
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "((", pairs, nullptr));
}

TEST(AutoClosing, ABracketCanHaveSeveralClosingTokensAndShareACloser) {
    PairRules pairs;
    pairs.brackets = {{"<", ">"}, {"<", "/>"}, {"<<", "/>"}};
    EXPECT_TRUE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("/>"), 0, "<", pairs, nullptr));
    EXPECT_FALSE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("< />"), 0, "<", pairs, nullptr));
    EXPECT_FALSE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("<< />"), 0, "<", pairs, nullptr));
    EXPECT_TRUE(
        has_unmatched_closing_bracket_after(*Text::from_utf8("<< /> >"), 0, "<", pairs, nullptr));
}

TEST(AutoClosing, MultiCharacterBracketsCanCrossRopeLeaves) {
    const PairRules pairs = rules_of("html");
    for (const std::size_t token_start : {0u, 5u}) {
        for (std::size_t split = 1; split < (token_start == 0 ? 4u : 3u); ++split) {
            const std::size_t prefix = 2000 - token_start - split;
            std::string source = std::string(prefix, ' ') + "<!--(-->)";
            source.resize(6000, ' ');
            const Text text = *Text::from_utf8(source);
            ASSERT_EQ(text.chunk_at(prefix + token_start).size(), split);
            EXPECT_TRUE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, nullptr));
        }
    }
}

TEST(AutoClosing, MultiCharacterBracketsInLiteralsDoNotCount) {
    const PairRules pairs = rules_of("html");
    const Text text = *Text::from_utf8("<!--(-->)");
    FixedSpans spans;
    spans.lines[0] = {{0, 4, "comment.block"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
    spans.lines[0] = {{5, 8, "string.quoted.double"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
    spans.lines[0] = {{6, 7, "string.quoted.double"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
    spans.lines[0] = {{0, 9, "comment.block"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
}

TEST(AutoClosing, MultiCharacterBracketsUseUtf16ColumnsForSyntaxSpans) {
    PairRules pairs;
    pairs.brackets = {{"(", ")"}, {"««", "»»"}};
    const Text text = *Text::from_utf8("««(»»x)");
    FixedSpans spans;
    spans.lines[0] = {{5, 6, "string.quoted.double"}};
    EXPECT_TRUE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));

    spans.lines[0] = {{3, 5, "comment.block"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
}

TEST(AutoClosing, BracketsInStringsAndCommentsDoNotCountForTheBalance) {
    const PairRules pairs = rules_of("cpp");
    const Text text = *Text::from_utf8("x\n\")\" )");
    FixedSpans spans;
    spans.lines[1] = {{0, 3, "string.quoted.double"}};
    EXPECT_TRUE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
    spans.lines[1] = {{0, 5, "comment.block"}};
    EXPECT_FALSE(has_unmatched_closing_bracket_after(text, 0, "(", pairs, &spans));
}

TEST(AutoClosing, TheHighlighterIsAskedOnlyAboutATextThatLooksUnbalanced) {
    const PairRules pairs = rules_of("cpp");
    FixedSpans spans;
    const Text balanced = *Text::from_utf8("{\n(a)\n}\n");
    EXPECT_FALSE(has_unmatched_closing_bracket_after(balanced, 0, "(", pairs, &spans));
    EXPECT_EQ(spans.asked, 0u);
}

TEST(AutoClosing, TheBalanceIsGivenUpAfterALimitedNumberOfLines) {
    const PairRules pairs = rules_of("cpp");
    const auto unbalanced_after = [](std::size_t lines) {
        std::string source;
        for (std::size_t i = 1; i < lines; ++i) {
            source += "(a)\n";
        }
        return *Text::from_utf8(source + ")");
    };
    FixedSpans spans;
    EXPECT_TRUE(has_unmatched_closing_bracket_after(unbalanced_after(max_balance_lines), 0, "(",
                                                    pairs, &spans));
    EXPECT_EQ(spans.asked, max_balance_lines);
    spans.asked = 0;
    EXPECT_FALSE(has_unmatched_closing_bracket_after(unbalanced_after(max_balance_lines + 1), 0,
                                                     "(", pairs, &spans));
    EXPECT_EQ(spans.asked, max_balance_lines);
}
