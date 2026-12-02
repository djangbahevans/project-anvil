#include "anvil/core/diagnostic_marks.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using anvil::core::Diagnostic;
using anvil::core::DiagnosticMark;
using anvil::core::DiagnosticMarks;
using anvil::core::DiagnosticSeverity;
using anvil::core::DiagnosticStore;
using anvil::core::Document;
using anvil::core::end_of_line_column;
using anvil::core::follow_range;
using anvil::core::mark_of;
using anvil::core::Range;
using anvil::core::Text;
using anvil::core::TextChange;
using anvil::core::Uri;

namespace {

const Uri file{"file", "", "/a", "", ""};

Diagnostic diagnostic(Range range, DiagnosticSeverity severity = DiagnosticSeverity::error) {
    return {.range = range, .severity = severity, .message = "m"};
}

std::pair<std::size_t, std::size_t> marked(std::string_view text, const Diagnostic& given) {
    const DiagnosticMark mark = mark_of(given, *Text::from_utf8(text));
    return {mark.begin, mark.end};
}

using Span = std::pair<std::size_t, std::size_t>;

std::vector<Span> spans(const DiagnosticMarks& marks) {
    std::vector<Span> result;
    for (const DiagnosticMark& mark : marks.in(0, 1000)) {
        result.emplace_back(mark.begin, mark.end);
    }
    return result;
}

} // namespace

// What VS Code's decorations do (scripts/generate-marker-range-cases.mjs).
TEST(DiagnosticMarks, RangesFollowEditsAsVsCodeDecorationsDo) {
    std::ifstream stream(ANVIL_CORE_TEST_DATA_DIR "/marker_range_cases.json");
    const auto recorded = nlohmann::json::parse(stream);
    std::size_t number = 0;
    for (const auto& item : recorded.at("cases")) {
        std::vector<Span> ranges;
        for (const auto& range : item.at("ranges")) {
            ranges.emplace_back(range.at(0), range.at(1));
        }
        for (const auto& change : item.at("changes")) {
            const TextChange edit{.offset = change.at(0),
                                  .removed_bytes = change.at(1),
                                  .range = {},
                                  .utf16_offset = 0,
                                  .removed_utf16 = 0,
                                  .text = change.at(2)};
            for (Span& range : ranges) {
                range = follow_range(range.first, range.second, edit);
            }
        }
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            const auto& expected = item.at("after").at(i);
            ASSERT_EQ(ranges[i], Span(expected.at(0), expected.at(1)))
                << "case " << number << ", range " << i << ": " << item.dump();
        }
        ++number;
    }
    EXPECT_EQ(number, 600u);
}

TEST(DiagnosticMarks, ARangeIsTakenAsItIsGiven) {
    EXPECT_EQ(marked("let value = 1;", diagnostic({{0, 4}, {0, 9}})), Span(4, 9));
    EXPECT_EQ(marked("one\ntwo", diagnostic({{0, 1}, {1, 2}})), Span(1, 6));
}

TEST(DiagnosticMarks, ARangeOutsideTheTextIsBroughtIntoIt) {
    EXPECT_EQ(marked("one\ntwo", diagnostic({{0, 1}, {0, 50}})), Span(1, 3));
    EXPECT_EQ(marked("one\ntwo", diagnostic({{1, 1}, {9, 0}})), Span(5, 7));
}

// The columns are UTF-16 units: the face takes two, and its bytes are four.
TEST(DiagnosticMarks, ARangeThatSplitsACharacterTakesItWhole) {
    EXPECT_EQ(marked("a\xf0\x9f\x98\x80z", diagnostic({{0, 2}, {0, 3}})), Span(1, 5));
    EXPECT_EQ(marked("a\xf0\x9f\x98\x80z", diagnostic({{0, 1}, {0, 2}})), Span(1, 5));
}

TEST(DiagnosticMarks, AnEmptyRangeInAWordTakesTheWord) {
    EXPECT_EQ(marked("let value = 1;", diagnostic({{0, 6}, {0, 6}})), Span(4, 9));
}

TEST(DiagnosticMarks, AnEmptyRangeAtTheEndOfALineStaysEmpty) {
    EXPECT_EQ(marked("let value  ", diagnostic({{0, 9}, {0, 9}})), Span(9, 9));
    EXPECT_EQ(marked("let value  ", diagnostic({{0, 11}, {0, 11}})), Span(11, 11));
    EXPECT_EQ(marked("a\n\nb", diagnostic({{1, 0}, {1, 0}})), Span(2, 2));
}

TEST(DiagnosticMarks, AnEmptyRangeWithNoWordAtItStaysEmpty) {
    EXPECT_EQ(marked("a  =  b", diagnostic({{0, 3}, {0, 3}})), Span(3, 3));
}

TEST(DiagnosticMarks, AWholeLineStartsAtItsFirstCharacterThatIsNotBlank) {
    EXPECT_EQ(marked("  \tcall();\nnext", diagnostic({{0, 0}, {0, end_of_line_column}})),
              Span(3, 10));
    EXPECT_EQ(marked("  call();", diagnostic({{0, 0}, {0, 100}})), Span(0, 9));
}

TEST(DiagnosticMarks, AHintIsTwoColumnsUnlessItIsAboutUnusedOrDeprecatedCode) {
    Diagnostic hint = diagnostic({{0, 4}, {1, 3}}, DiagnosticSeverity::hint);
    EXPECT_EQ(marked("let value = 1;\nnext", hint), Span(4, 6));
    hint.unnecessary = true;
    EXPECT_EQ(marked("let value = 1;\nnext", hint), Span(4, 18));
    hint.unnecessary = false;
    hint.deprecated = true;
    EXPECT_EQ(marked("let value = 1;\nnext", hint), Span(4, 18));
}

TEST(DiagnosticMarks, TheOwnerThatReportsAgainIsMarkedAnewAndTheOthersStayWhereTheyMoved) {
    Document document(*Text::from_utf8("alpha beta"));
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint", {{file, {diagnostic({{0, 0}, {0, 5}})}}});
    store.report("x", "types", {{file, {diagnostic({{0, 6}, {0, 10}})}}});
    marks.update(store.groups(file), document.text());
    ASSERT_EQ(spans(marks), (std::vector<Span>{{0, 5}, {6, 10}}));

    const auto change = document.apply_edits(std::vector<anvil::core::Edit>{{0, 0, ">> "}});
    marks.follow(*change);
    ASSERT_EQ(spans(marks), (std::vector<Span>{{3, 8}, {9, 13}}));

    // The same list again: the source looked at the text as it is now.
    store.report("x", "lint", {{file, {diagnostic({{0, 0}, {0, 5}})}}});
    marks.update(store.groups(file), document.text());

    EXPECT_EQ(spans(marks), (std::vector<Span>{{0, 5}, {9, 13}}));
}

TEST(DiagnosticMarks, WhatTheStoreNoLongerHoldsIsNoLongerMarked) {
    const Text text = *Text::from_utf8("alpha beta");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint", {{file, {diagnostic({{0, 0}, {0, 5}})}}});
    marks.update(store.groups(file), text);
    EXPECT_FALSE(marks.empty());

    store.clear("x", "lint");
    marks.update(store.groups(file), text);

    EXPECT_TRUE(marks.empty());
}

TEST(DiagnosticMarks, TheMarksOfASpanComeWithTheGravestLast) {
    const Text text = *Text::from_utf8("alpha beta gamma");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint",
                 {{file,
                   {diagnostic({{0, 0}, {0, 5}}, DiagnosticSeverity::error),
                    diagnostic({{0, 0}, {0, 5}}, DiagnosticSeverity::hint),
                    diagnostic({{0, 0}, {0, 5}}, DiagnosticSeverity::warning),
                    diagnostic({{0, 0}, {0, 5}}, DiagnosticSeverity::information),
                    diagnostic({{0, 11}, {0, 16}})}}});
    marks.update(store.groups(file), text);

    std::vector<DiagnosticSeverity> order;
    for (const DiagnosticMark& mark : marks.in(0, 6)) {
        order.push_back(mark.severity);
    }

    EXPECT_EQ(order, (std::vector<DiagnosticSeverity>{
                         DiagnosticSeverity::hint, DiagnosticSeverity::information,
                         DiagnosticSeverity::warning, DiagnosticSeverity::error}));
    EXPECT_EQ(marks.in(11, 11).size(), 1u);
}

TEST(DiagnosticMarks, NoMoreThanTheLimitIsMarked) {
    const Text text = *Text::from_utf8("a");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint",
                 {{file, std::vector<Diagnostic>(DiagnosticMarks::limit - 1,
                                                 diagnostic({{0, 0}, {0, 1}}))}});
    store.report("x", "types", {{file, std::vector<Diagnostic>(3, diagnostic({{0, 0}, {0, 1}}))}});
    marks.update(store.groups(file), text);

    EXPECT_EQ(marks.in(0, 1).size(), DiagnosticMarks::limit);
}

namespace {

std::vector<std::string> messages(const std::vector<anvil::core::MarkedDiagnostic>& found) {
    std::vector<std::string> result;
    for (const auto& entry : found) {
        result.push_back(entry.diagnostic.message);
    }
    return result;
}

Diagnostic described(std::string message, Range range,
                     DiagnosticSeverity severity = DiagnosticSeverity::error) {
    Diagnostic result = diagnostic(range, severity);
    result.message = std::move(message);
    result.source = "src";
    result.code = "E1";
    return result;
}

} // namespace

TEST(DiagnosticMarks, TheDiagnosticsOfTheMarksAtARangeComeWithTheGravestFirst) {
    const Text text = *Text::from_utf8("alpha beta gamma");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint",
                 {{file,
                   {described("hint", {{0, 0}, {0, 5}}, DiagnosticSeverity::hint),
                    described("error", {{0, 0}, {0, 5}}, DiagnosticSeverity::error),
                    described("warning", {{0, 2}, {0, 9}}, DiagnosticSeverity::warning),
                    described("far", {{0, 11}, {0, 16}})}}});
    marks.update(store.groups(file), text);

    const auto found = marks.diagnostics_at(1, 2);

    EXPECT_EQ(messages(found), (std::vector<std::string>{"error", "hint"}));
    EXPECT_EQ(messages(marks.diagnostics_at(2, 3)), (std::vector<std::string>{"error", "warning"}));
    EXPECT_EQ(found[0].diagnostic.source, "src");
    EXPECT_EQ(found[0].diagnostic.code, "E1");
    EXPECT_EQ(found[0].mark.begin, 0u);
    EXPECT_EQ(found[0].mark.end, 5u);
}

TEST(DiagnosticMarks, ACharacterAfterTheEndOfAMarkIsNotInIt) {
    const Text text = *Text::from_utf8("alpha beta");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint", {{file, {described("a", {{0, 0}, {0, 5}})}}});
    marks.update(store.groups(file), text);

    EXPECT_EQ(messages(marks.diagnostics_at(4, 5)), (std::vector<std::string>{"a"}));
    EXPECT_TRUE(marks.diagnostics_at(5, 6).empty());
}

TEST(DiagnosticMarks, ACaretIsInAMarkThatItTouches) {
    const Text text = *Text::from_utf8("alpha beta");
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint", {{file, {described("a", {{0, 0}, {0, 5}})}}});
    marks.update(store.groups(file), text);

    EXPECT_EQ(messages(marks.diagnostics_at(0, 0)), (std::vector<std::string>{"a"}));
    EXPECT_EQ(messages(marks.diagnostics_at(5, 5)), (std::vector<std::string>{"a"}));
    EXPECT_TRUE(marks.diagnostics_at(6, 6).empty());
}

TEST(DiagnosticMarks, TheDiagnosticsStayWithTheirMarksWhenTheTextChangesAndWhenAnOwnerIsKept) {
    Document document(*Text::from_utf8("alpha beta"));
    DiagnosticStore store;
    DiagnosticMarks marks;
    store.report("x", "lint", {{file, {described("one", {{0, 0}, {0, 5}})}}});
    store.report("x", "types", {{file, {described("two", {{0, 6}, {0, 10}})}}});
    marks.update(store.groups(file), document.text());
    marks.follow(*document.apply_edits(std::vector<anvil::core::Edit>{{0, 0, ">> "}}));

    store.report("x", "lint", {{file, {described("one again", {{0, 0}, {0, 5}})}}});
    marks.update(store.groups(file), document.text());

    EXPECT_EQ(messages(marks.diagnostics_at(0, 1)), (std::vector<std::string>{"one again"}));
    EXPECT_EQ(messages(marks.diagnostics_at(10, 11)), (std::vector<std::string>{"two"}));
    EXPECT_TRUE(marks.diagnostics_at(1, 2).size() == 1u);
}
