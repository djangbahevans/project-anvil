#include "../timing.hpp"
#include "anvil/core/brackets.hpp"
#include "anvil/core/highlights.hpp"
#include "anvil/core/tree_sitter_highlighter.hpp"
#include "anvil/core/utf.hpp"

#include <algorithm>
#include <atomic>
#include <ctime>
#include <fstream>
#include <gtest/gtest.h>
#include <random>
#include <span>
#include <sstream>
#include <stop_token>
#include <string>
#include <thread>

#ifdef ANVIL_TREE_SITTER

using namespace anvil::core;
using anvil::ErrorCode;

namespace {

std::string read_file(const std::string& name) {
    std::ifstream in(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/" + name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

Text text_of(std::string_view utf8) {
    auto text = Text::from_utf8(utf8);
    EXPECT_TRUE(text.has_value());
    return text ? *text : Text{};
}

std::unique_ptr<TreeSitterHighlighter> highlighter_for(std::string_view language,
                                                       const Text& text) {
    auto highlighter = TreeSitterHighlighter::create(language, text);
    EXPECT_TRUE(highlighter.has_value()) << (highlighter ? "" : highlighter.error().message);
    return highlighter ? std::move(*highlighter) : nullptr;
}

std::unique_ptr<TreeSitterHighlighter> json_highlighter(const Text& text) {
    return highlighter_for("json", text);
}

// One line per span: `<line> <begin>-<end> <scope>`.
std::string render(const Highlighter& highlighter, const Text& text) {
    std::string out;
    for (std::size_t line = 0; line < text.line_count(); ++line) {
        for (const HighlightSpan& span : highlighter.spans(line)) {
            out += std::to_string(line) + " " + std::to_string(span.begin) + "-" +
                   std::to_string(span.end) + " " + std::string(span.scope) + "\n";
        }
    }
    return out;
}

void expect_well_formed(const Highlighter& highlighter, const Text& text) {
    for (std::size_t line = 0; line < text.line_count(); ++line) {
        const std::size_t length = *utf16_length(text.line(line));
        std::size_t previous_end = 0;
        for (const HighlightSpan& span : highlighter.spans(line)) {
            EXPECT_LT(span.begin, span.end) << "line " << line;
            EXPECT_GE(span.begin, previous_end) << "line " << line;
            EXPECT_LE(span.end, length) << "line " << line;
            EXPECT_FALSE(span.scope.empty());
            previous_end = span.end;
        }
    }
}

// What a fresh highlighter says about the text, which an edited one must agree with.
std::string fresh_render(const Text& text, std::string_view language = "json") {
    const auto highlighter = highlighter_for(language, text);
    return highlighter ? render(*highlighter, text) : std::string();
}

// A document with enough variety that random edits break it in many ways: nested containers,
// strings with escapes, multibyte text, comments and a line comment that ends the line.
std::string json_document(std::mt19937& random, int items) {
    static const char* const values[] = {"1",
                                         "-2.5e3",
                                         "true",
                                         "null",
                                         "\"plain\"",
                                         "\"caf\xC3\xA9 \xF0\x9F\x98\x80\"",
                                         "\"a\\n\\\"b\"",
                                         "[1, [2, {\"k\": 3}]]",
                                         "{}"};
    std::string out = "{\n";
    for (int i = 0; i < items; ++i) {
        out += "  \"key" + std::to_string(i) + "\": ";
        out += values[random() % std::size(values)];
        if (random() % 5 == 0) {
            out += " // note \xC3\xA9";
        }
        if (random() % 7 == 0) {
            out += "\n  /* block\n     comment */";
        }
        out += i + 1 < items ? ",\n" : "\n";
    }
    return out + "}\n";
}

const char* const fragments[] = {
    "",   "{",  "}",  "[",    "]",         ",", ":",    "\"",    "\\",       "/*",
    "*/", "//", "\n", "\n\n", " ",         "1", "null", "\"x\"", "\xC3\xA9", "\xF0\x9F\x98\x80",
    "tr", "ue", "-",  "e5",   "\"k\": 1, "};

// A random edit: a range on character boundaries and a replacement made of fragments.
struct RandomEdit {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string text;
};

RandomEdit random_edit(std::mt19937& random, const Text& text,
                       std::span<const char* const> pieces = fragments) {
    const std::size_t size = text.size();
    auto boundary = [&](std::size_t offset) {
        offset = std::min(offset, size);
        while (!text.is_char_boundary(offset)) {
            ++offset;
        }
        return offset;
    };
    RandomEdit edit;
    edit.start = boundary(random() % (size + 1));
    const std::size_t length = random() % 3 == 0 ? random() % 40 : random() % 4;
    edit.end = boundary(edit.start + length);
    const int parts = static_cast<int>(random() % 4);
    for (int i = 0; i < parts; ++i) {
        edit.text += pieces[random() % pieces.size()];
    }
    return edit;
}

} // namespace

TEST(TreeSitterHighlighter, TheJsonSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_json_sample.json"));
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_json_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheCSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_c_sample.c"));
    const auto highlighter = highlighter_for("c", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_c_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheJsSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_js_sample.js"));
    const auto highlighter = highlighter_for("javascript", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_js_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheJsxSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_jsx_sample.jsx"));
    const auto highlighter = highlighter_for("javascriptreact", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_jsx_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheTsSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_ts_sample.ts"));
    const auto highlighter = highlighter_for("typescript", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_ts_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheTsxSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_tsx_sample.tsx"));
    const auto highlighter = highlighter_for("typescriptreact", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_tsx_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheMarkdownSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_markdown_sample.md"));
    const auto highlighter = highlighter_for("markdown", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_markdown_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheCppSampleMatchesTheGoldenFile) {
    const Text text = text_of(read_file("highlight_cpp_sample.cpp"));
    const auto highlighter = highlighter_for("cpp", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(render(*highlighter, text), read_file("highlight_cpp_sample.spans"));
    expect_well_formed(*highlighter, text);
}

TEST(TreeSitterHighlighter, TheCapturesWithoutAScopeAreTheOnesTheTablesLeaveOut) {
    const auto unmapped = [](const char* language) {
        auto names = TreeSitterHighlighter::unmapped_captures(language);
        std::ranges::sort(names);
        return names;
    };
    EXPECT_TRUE(unmapped("json").empty());
    const std::vector<std::string> c = {"delimiter", "variable"};
    EXPECT_EQ(unmapped("c"), c);
    EXPECT_EQ(unmapped("cpp"), c);
    const std::vector<std::string> javascript = {"punctuation.bracket", "punctuation.delimiter"};
    for (const char* language :
         {"javascript", "javascriptreact", "typescript", "typescriptreact"}) {
        EXPECT_EQ(unmapped(language), javascript) << language;
    }
    const std::vector<std::string> markdown = {"none", "punctuation.delimiter",
                                               "punctuation.delimiter", "punctuation.special"};
    EXPECT_EQ(unmapped("markdown"), markdown);
    EXPECT_TRUE(unmapped("python").empty());
}

TEST(TreeSitterHighlighter, AnIdentifierIsAConstantOnlyWhenItsTextMatchesThePredicate) {
    const Text text = text_of("int a = MAX_SIZE + x + Y2 + v1 + _A;\n");
    const auto highlighter = highlighter_for("c", text);
    ASSERT_TRUE(highlighter);
    std::string constants;
    for (const HighlightSpan& span : highlighter->spans(0)) {
        if (span.scope == "variable.other.constant.c") {
            constants += text.line(0).substr(span.begin, span.end - span.begin) + " ";
        }
    }
    EXPECT_EQ(constants, "MAX_SIZE Y2 ");
}

namespace {

std::vector<std::string> strings_matching(std::string_view predicate) {
    const Text text = text_of(R"(["apple", "banana", "avocado", 7])");
    const std::string query = "((string) @string " + std::string(predicate) + ")";
    const auto highlighter = TreeSitterHighlighter::create_with_query("json", query, text);
    EXPECT_TRUE(highlighter.has_value()) << (highlighter ? "" : highlighter.error().message);
    std::vector<std::string> found;
    if (highlighter) {
        for (const HighlightSpan& span : (*highlighter)->spans(0)) {
            found.push_back(text.line(0).substr(span.begin, span.end - span.begin));
        }
    }
    return found;
}

} // namespace

TEST(TreeSitterHighlighter, AMatchPredicateKeepsTheNodesWhoseTextMatches) {
    EXPECT_EQ(strings_matching(R"q((#match? @string "^\"a"))q"),
              (std::vector<std::string>{"\"apple\"", "\"avocado\""}));
    EXPECT_TRUE(strings_matching(R"q((#match? @string "zzz"))q").empty());
}

TEST(TreeSitterHighlighter, ANotMatchPredicateKeepsTheNodesWhoseTextDoesNotMatch) {
    EXPECT_EQ(strings_matching(R"q((#not-match? @string "^\"a"))q"),
              (std::vector<std::string>{"\"banana\""}));
}

TEST(TreeSitterHighlighter, AnEqPredicateComparesTheTextOfTheCapture) {
    EXPECT_EQ(strings_matching(R"q((#eq? @string "\"banana\""))q"),
              (std::vector<std::string>{"\"banana\""}));
    EXPECT_EQ(strings_matching(R"q((#not-eq? @string "\"banana\""))q"),
              (std::vector<std::string>{"\"apple\"", "\"avocado\""}));
}

TEST(TreeSitterHighlighter, TheLocalPredicatesAnswerThatNothingIsLocal) {
    EXPECT_EQ(strings_matching(R"q((#is-not? local))q").size(), 3u);
    EXPECT_TRUE(strings_matching(R"q((#is? local))q").empty());
    const auto refused = TreeSitterHighlighter::create_with_query(
        "json", R"q(((string) @s (#is-not? global)))q", Text{});
    EXPECT_FALSE(refused.has_value());
}

TEST(TreeSitterHighlighter, AQueryWithAPredicateThatIsNotUnderstoodIsRefused) {
    const auto refused = TreeSitterHighlighter::create_with_query(
        "json", R"q(((string) @s (#any-of? @s "\"a\"" "\"b\"")))q", Text{});
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code, ErrorCode::environment_unavailable);
    EXPECT_NE(refused.error().message.find("#any-of?"), std::string::npos)
        << refused.error().message;
}

TEST(TreeSitterHighlighter, AQueryThatDoesNotCompileSaysWhatIsWrongAndWhere) {
    const auto refused =
        TreeSitterHighlighter::create_with_query("json", "(string) @s\n(nonsense) @t", Text{});
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("node type"), std::string::npos)
        << refused.error().message;
    EXPECT_NE(refused.error().message.find("nonsense"), std::string::npos)
        << refused.error().message;
}

TEST(TreeSitterHighlighter, EveryLanguageWithAGrammarCanBeMade) {
    for (const char* language : {"json", "jsonc", "c", "cpp", "javascript", "javascriptreact",
                                 "typescript", "typescriptreact"}) {
        EXPECT_TRUE(TreeSitterHighlighter::supports(language)) << language;
        const auto made = TreeSitterHighlighter::create(language, Text{});
        EXPECT_TRUE(made.has_value()) << language << ": " << (made ? "" : made.error().message);
    }
}

TEST(TreeSitterHighlighter, TheRootScopeIsTheLanguages) {
    const auto highlighter = json_highlighter(text_of("[]"));
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(highlighter->root_scope(), "source.json");
}

TEST(TreeSitterHighlighter, AGrammarIsFoundByLanguageId) {
    EXPECT_TRUE(TreeSitterHighlighter::supports("json"));
    EXPECT_TRUE(TreeSitterHighlighter::supports("c"));
    EXPECT_TRUE(TreeSitterHighlighter::supports("cpp"));
    EXPECT_FALSE(TreeSitterHighlighter::supports("python"));
    EXPECT_FALSE(TreeSitterHighlighter::supports(""));
    const auto missing = TreeSitterHighlighter::create("python", Text{});
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error().code, ErrorCode::unsupported);
}

TEST(TreeSitterHighlighter, AnEmptyDocumentHasNoSpans) {
    const Text text;
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    EXPECT_TRUE(highlighter->spans(0).empty());
    EXPECT_TRUE(highlighter->spans(1).empty());
    EXPECT_TRUE(highlighter->spans(1000).empty());
}

TEST(TreeSitterHighlighter, ALinePastTheEndAndABlankLineHaveNoSpans) {
    const Text text = text_of("{\n\n  \"a\": 1\n}\n");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    EXPECT_TRUE(highlighter->spans(1).empty());
    EXPECT_TRUE(highlighter->spans(4).empty());
    EXPECT_TRUE(highlighter->spans(5).empty());
    EXPECT_FALSE(highlighter->spans(2).empty());
}

TEST(TreeSitterHighlighter, AKeyIsAPropertyNameAndAValueIsAString) {
    const Text text = text_of(R"({"key": "value"})");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    const auto spans = highlighter->spans(0);
    ASSERT_EQ(spans.size(), 2u);
    EXPECT_EQ(spans[0].begin, 1u);
    EXPECT_EQ(spans[0].end, 6u);
    EXPECT_EQ(spans[0].scope, "support.type.property-name.json");
    EXPECT_EQ(spans[1].begin, 8u);
    EXPECT_EQ(spans[1].end, 15u);
    EXPECT_EQ(spans[1].scope, "string.quoted.double.json");
}

TEST(TreeSitterHighlighter, AnEscapeSplitsTheStringItIsIn) {
    const Text text = text_of(R"(["a\nb"])");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    const auto spans = highlighter->spans(0);
    ASSERT_EQ(spans.size(), 3u);
    EXPECT_EQ(spans[0].scope, "string.quoted.double.json");
    EXPECT_EQ(spans[0].end, 3u);
    EXPECT_EQ(spans[1].scope, "constant.character.escape.json");
    EXPECT_EQ(spans[1].begin, 3u);
    EXPECT_EQ(spans[1].end, 5u);
    EXPECT_EQ(spans[2].scope, "string.quoted.double.json");
    EXPECT_EQ(spans[2].begin, 5u);
    EXPECT_EQ(spans[2].end, 7u);
}

TEST(TreeSitterHighlighter, ABlockCommentIsClippedToEachOfItsLines) {
    const Text text = text_of("[1, /* a\n b\n c */ 2]");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    const auto first = highlighter->spans(0);
    ASSERT_EQ(first.size(), 2u);
    EXPECT_EQ(first[1].begin, 4u);
    EXPECT_EQ(first[1].end, 8u);
    EXPECT_EQ(first[1].scope, "comment.json");
    const auto middle = highlighter->spans(1);
    ASSERT_EQ(middle.size(), 1u);
    EXPECT_EQ(middle[0].begin, 0u);
    EXPECT_EQ(middle[0].end, 2u);
    const auto last = highlighter->spans(2);
    ASSERT_EQ(last.size(), 2u);
    EXPECT_EQ(last[0].begin, 0u);
    EXPECT_EQ(last[0].end, 5u);
    EXPECT_EQ(last[1].scope, "constant.numeric.json");
}

TEST(TreeSitterHighlighter, JsonWithCommentsHasTheScopesOfItsOwnGrammar) {
    const Text text = text_of("// line\n{\"a\": 1, /* block\nover */ \"b\": \"s\"}");
    const auto highlighter = highlighter_for("jsonc", text);
    ASSERT_TRUE(highlighter);
    EXPECT_EQ(highlighter->root_scope(), "source.json.comments");
    EXPECT_EQ(render(*highlighter, text), "0 0-7 comment.json.comments\n"
                                          "1 1-4 support.type.property-name.json.comments\n"
                                          "1 6-7 constant.numeric.json.comments\n"
                                          "1 9-17 comment.json.comments\n"
                                          "2 0-7 comment.json.comments\n"
                                          "2 8-11 support.type.property-name.json.comments\n"
                                          "2 13-16 string.quoted.double.json.comments\n");
}

TEST(TreeSitterHighlighter, TrailingCommasDoNotLoseTheHighlightingOfWhatFollows) {
    // As in a settings file: commas before `]` and `}`, and more after them.
    const Text text = text_of("{\n  \"a\": [1, 2,],\n  \"b\": {\"c\": true,},\n  // note\n"
                              "  \"d\": \"e\",\n}\n");
    const auto highlighter = highlighter_for("jsonc", text);
    ASSERT_TRUE(highlighter);
    expect_well_formed(*highlighter, text);
    EXPECT_EQ(render(*highlighter, text), "1 2-5 support.type.property-name.json.comments\n"
                                          "1 8-9 constant.numeric.json.comments\n"
                                          "1 11-12 constant.numeric.json.comments\n"
                                          "2 2-5 support.type.property-name.json.comments\n"
                                          "2 8-11 support.type.property-name.json.comments\n"
                                          "2 13-17 constant.language.json.comments\n"
                                          "3 2-9 comment.json.comments\n"
                                          "4 2-5 support.type.property-name.json.comments\n"
                                          "4 7-10 string.quoted.double.json.comments\n");
}

TEST(TreeSitterHighlighter, ColumnsAreUtf16CodeUnitsNotBytes) {
    // "é" is two bytes and one unit, the emoji four bytes and two units.
    const Text text = text_of("[\"\xC3\xA9\xF0\x9F\x98\x80\", 12, \"z\"]");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    const auto spans = highlighter->spans(0);
    ASSERT_EQ(spans.size(), 3u);
    EXPECT_EQ(spans[0].begin, 1u);
    EXPECT_EQ(spans[0].end, 6u);
    EXPECT_EQ(spans[1].begin, 8u);
    EXPECT_EQ(spans[1].end, 10u);
    EXPECT_EQ(spans[1].scope, "constant.numeric.json");
    EXPECT_EQ(spans[2].begin, 12u);
    EXPECT_EQ(spans[2].end, 15u);
}

TEST(TreeSitterHighlighter, ASyntaxErrorLeavesTheRestHighlighted) {
    const Text text = text_of("{\"a\": 1,, \"b\": [true,\n \"c\": ]\n}\n[null]");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    expect_well_formed(*highlighter, text);

    const std::string rendered = render(*highlighter, text);
    EXPECT_NE(rendered.find("0 1-4 support.type.property-name.json"), std::string::npos)
        << rendered;
    EXPECT_NE(rendered.find("0 6-7 constant.numeric.json"), std::string::npos) << rendered;
    EXPECT_NE(rendered.find("constant.language.json"), std::string::npos) << rendered;
    EXPECT_NE(rendered.find("3 1-5 constant.language.json"), std::string::npos) << rendered;
}

TEST(TreeSitterHighlighter, ALongLineIsHighlightedWhole) {
    constexpr std::size_t count = 40000;
    std::string source = "[";
    for (std::size_t i = 0; i < count; ++i) {
        source += i == 0 ? "1" : ",1";
    }
    source += "]\n";
    const Text text = text_of(source);
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    const auto spans = highlighter->spans(0);
    ASSERT_EQ(spans.size(), count);
    EXPECT_EQ(spans.front().begin, 1u);
    EXPECT_EQ(spans.front().end, 2u);
    EXPECT_EQ(spans.back().begin, 2 * count - 1);
    EXPECT_EQ(spans.back().end, 2 * count);
    EXPECT_TRUE(highlighter->spans(1).empty());
}

TEST(TreeSitterHighlighter, ADocumentOfManyChunksIsReadWhole) {
    std::string source = "[\n";
    for (int i = 0; i < 6000; ++i) {
        source += "  \"row " + std::to_string(i) + "\",\n";
    }
    source += "  null\n]\n";
    const Text text = text_of(source);
    ASSERT_GT(text.chunk_count(), 3u);
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    for (const std::size_t line : {std::size_t{1}, std::size_t{3000}, std::size_t{6000}}) {
        const auto spans = highlighter->spans(line);
        ASSERT_EQ(spans.size(), 1u) << line;
        EXPECT_EQ(spans[0].scope, "string.quoted.double.json");
    }
    const auto last = highlighter->spans(6001);
    ASSERT_EQ(last.size(), 1u);
    EXPECT_EQ(last[0].scope, "constant.language.json");
}

TEST(TreeSitterHighlighter, TheHighlighterKeepsTheSnapshotItWasMadeFrom) {
    Text text = text_of("[1]");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    text = *text.replaced(0, 3, "\"changed\"");
    const auto spans = highlighter->spans(0);
    ASSERT_EQ(spans.size(), 1u);
    EXPECT_EQ(spans[0].scope, "constant.numeric.json");
}

TEST(TreeSitterHighlighter, EditedHighlightingEqualsAFreshParseOfTheNewText) {
    std::mt19937 random(2026);
    for (int document = 0; document < 10; ++document) {
        TextBuffer buffer(text_of(json_document(random, 4 + document * 3)));
        const auto highlighter = json_highlighter(buffer.snapshot());
        ASSERT_TRUE(highlighter);
        for (int step = 0; step < 120; ++step) {
            // Fill the cache, so that a span kept past an edit that should have dropped it shows.
            (void)render(*highlighter, buffer.snapshot());

            const RandomEdit edit = random_edit(random, buffer.snapshot());
            const auto change = buffer.replace(edit.start, edit.end, edit.text);
            ASSERT_TRUE(change.has_value());
            ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
            ASSERT_EQ(highlighter->describe_tree(),
                      json_highlighter(buffer.snapshot())->describe_tree())
                << "document " << document << " step " << step;
            ASSERT_EQ(render(*highlighter, buffer.snapshot()), fresh_render(buffer.snapshot()))
                << "document " << document << " step " << step << " edit [" << edit.start << ", "
                << edit.end << ") -> \"" << edit.text << "\"\n"
                << buffer.snapshot().to_string();
        }
    }
}

namespace {

const char* const c_fragments[] = {"",     "{",         "}",           "(",
                                   ")",    ";",         "\n",          "\n\n",
                                   "\"",   "'",         "/*",          "*/",
                                   "//",   "#include ", "#if",         "#define X ",
                                   "int ", "const ",    "if (",        "return ",
                                   "x",    "_t",        "1",           "0x",
                                   "->",   "struct ",   "caf\xC3\xA9", "\xF0\x9F\x98\x80",
                                   "\\",   "<",         ">",           "NULL",
                                   "FOO",  "::",        "class ",      "template <typename T> ",
                                   "new ", "nullptr",   "R\"("};

// Random edits to a sample document, after each of which an edited highlighter must agree with a
// fresh one on every line and on the tree.
const char* const script_fragments[] = {"",
                                        "{",
                                        "}",
                                        "(",
                                        ")",
                                        ";",
                                        "\n",
                                        "\n\n",
                                        "\"",
                                        "'",
                                        "`",
                                        "${",
                                        "/*",
                                        "*/",
                                        "//",
                                        "/",
                                        "=>",
                                        "<div>",
                                        "</div>",
                                        "<",
                                        ">",
                                        "/>",
                                        "import ",
                                        "from ",
                                        "async ",
                                        "await ",
                                        "class ",
                                        "const ",
                                        "x",
                                        "X",
                                        "1",
                                        "0x",
                                        ".",
                                        "?.",
                                        "...",
                                        ": number",
                                        "interface ",
                                        "type ",
                                        " as ",
                                        "<T>",
                                        "enum ",
                                        "caf\xC3\xA9",
                                        "\xF0\x9F\x98\x80",
                                        "\\",
                                        "null",
                                        "this",
                                        "return ",
                                        "#priv",
                                        "@",
                                        "\\n"};

void expect_edits_to_agree_with_a_fresh_parse(std::string_view language, const char* sample,
                                              unsigned seed,
                                              std::span<const char* const> pieces = c_fragments) {
    std::mt19937 random(seed);
    for (int round = 0; round < 3; ++round) {
        TextBuffer buffer(text_of(read_file(sample)));
        const auto highlighter = highlighter_for(language, buffer.snapshot());
        ASSERT_TRUE(highlighter);
        for (int step = 0; step < 100; ++step) {
            (void)render(*highlighter, buffer.snapshot());
            const RandomEdit edit = random_edit(random, buffer.snapshot(), pieces);
            const auto change = buffer.replace(edit.start, edit.end, edit.text);
            ASSERT_TRUE(change.has_value());
            ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
            ASSERT_EQ(highlighter->describe_tree(),
                      highlighter_for(language, buffer.snapshot())->describe_tree())
                << "round " << round << " step " << step;
            ASSERT_EQ(render(*highlighter, buffer.snapshot()),
                      fresh_render(buffer.snapshot(), language))
                << "round " << round << " step " << step << " edit [" << edit.start << ", "
                << edit.end << ") -> \"" << edit.text << "\"\n"
                << buffer.snapshot().to_string();
        }
    }
}

} // namespace

TEST(TreeSitterHighlighter, EditedCHighlightingEqualsAFreshParseOfTheNewText) {
    expect_edits_to_agree_with_a_fresh_parse("c", "highlight_c_sample.c", 11);
}

TEST(TreeSitterHighlighter, EditedCppHighlightingEqualsAFreshParseOfTheNewText) {
    expect_edits_to_agree_with_a_fresh_parse("cpp", "highlight_cpp_sample.cpp", 12);
}

TEST(TreeSitterHighlighter, EditedJavascriptHighlightingEqualsAFreshParseOfTheNewText) {
    expect_edits_to_agree_with_a_fresh_parse("javascript", "highlight_js_sample.js", 21,
                                             script_fragments);
    expect_edits_to_agree_with_a_fresh_parse("javascriptreact", "highlight_jsx_sample.jsx", 22,
                                             script_fragments);
}

TEST(TreeSitterHighlighter, EditedTypescriptHighlightingEqualsAFreshParseOfTheNewText) {
    expect_edits_to_agree_with_a_fresh_parse("typescript", "highlight_ts_sample.ts", 23,
                                             script_fragments);
    expect_edits_to_agree_with_a_fresh_parse("typescriptreact", "highlight_tsx_sample.tsx", 24,
                                             script_fragments);
}

namespace {

const char* const markdown_fragments[] = {"",
                                          "\n",
                                          "\n\n",
                                          "# ",
                                          "## ",
                                          "> ",
                                          "- ",
                                          "1. ",
                                          "* ",
                                          "`",
                                          "```",
                                          "~~",
                                          "**",
                                          "*",
                                          "_",
                                          "[",
                                          "]",
                                          "(",
                                          ")",
                                          "![",
                                          "<",
                                          ">",
                                          "|",
                                          "---",
                                          "===",
                                          "    ",
                                          "\\",
                                          "text",
                                          " ",
                                          "caf\xC3\xA9",
                                          "\xF0\x9F\x98\x80",
                                          "http://x.y",
                                          "[a]: b",
                                          "  ",
                                          "\t",
                                          "***"};

}

TEST(TreeSitterHighlighter, EditedMarkdownHighlightingEqualsAFreshParseOfTheNewText) {
    expect_edits_to_agree_with_a_fresh_parse("markdown", "highlight_markdown_sample.md", 31,
                                             markdown_fragments);
}

TEST(TreeSitterHighlighter, SeveralEditsToAMarkdownDocumentAtOnceAreFollowed) {
    std::mt19937 random(41);
    Document document(text_of(read_file("highlight_markdown_sample.md")));
    const auto highlighter = highlighter_for("markdown", document.text());
    ASSERT_TRUE(highlighter);
    for (int step = 0; step < 120; ++step) {
        (void)render(*highlighter, document.text());
        std::vector<Edit> edits;
        std::size_t floor = 0;
        for (int i = 0, count = 1 + static_cast<int>(random() % 4); i < count; ++i) {
            const RandomEdit edit = random_edit(random, document.text(), markdown_fragments);
            if (edit.start < floor) {
                continue;
            }
            floor = edit.end;
            edits.push_back(Edit{edit.start, edit.end, edit.text});
        }
        const auto change = document.apply_edits(edits);
        ASSERT_TRUE(change.has_value());
        ASSERT_TRUE(highlighter->apply(*change, document.text()).has_value());
        ASSERT_EQ(highlighter->describe_tree(),
                  highlighter_for("markdown", document.text())->describe_tree())
            << "step " << step;
        ASSERT_EQ(render(*highlighter, document.text()), fresh_render(document.text(), "markdown"))
            << "step " << step;
    }
}

namespace {

std::string markdown_paragraphs(int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += "A *paragraph* number " + std::to_string(i) + " with `code`.\n\n";
    }
    return out;
}

} // namespace

TEST(TreeSitterHighlighter, AnEditLooksAtTheInlineNodesNearItAndNotAtTheWholeDocument) {
    TextBuffer buffer(text_of(markdown_paragraphs(3000)));
    const auto highlighter = highlighter_for("markdown", buffer.snapshot());
    ASSERT_TRUE(highlighter);
    EXPECT_GE(highlighter->inline_nodes_visited(), 3000u);

    for (const std::size_t at :
         {std::size_t{40}, buffer.snapshot().size() / 2, buffer.snapshot().size() - 20}) {
        const std::size_t before = highlighter->inline_nodes_visited();
        const auto change = buffer.insert(at, "x");
        ASSERT_TRUE(change.has_value());
        ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
        EXPECT_LE(highlighter->inline_nodes_visited() - before, 6u) << at;
        EXPECT_EQ(render(*highlighter, buffer.snapshot()),
                  fresh_render(buffer.snapshot(), "markdown"))
            << at;
    }
}

TEST(TreeSitterHighlighter, ADocumentChangeOfSeveralEditsIsFollowed) {
    std::mt19937 random(7);
    Document document(text_of(json_document(random, 30)));
    const auto highlighter = json_highlighter(document.text());
    ASSERT_TRUE(highlighter);
    for (int step = 0; step < 120; ++step) {
        (void)render(*highlighter, document.text());
        std::vector<Edit> edits;
        std::size_t floor = 0;
        for (int i = 0, count = 1 + static_cast<int>(random() % 4); i < count; ++i) {
            const Text rest = document.text();
            RandomEdit edit = random_edit(random, rest);
            if (edit.start < floor) {
                continue;
            }
            floor = edit.end;
            edits.push_back(Edit{edit.start, edit.end, edit.text});
        }
        const auto change = document.apply_edits(edits);
        ASSERT_TRUE(change.has_value());
        ASSERT_TRUE(highlighter->apply(*change, document.text()).has_value());
        ASSERT_EQ(highlighter->describe_tree(), json_highlighter(document.text())->describe_tree())
            << "step " << step;
        ASSERT_EQ(render(*highlighter, document.text()), fresh_render(document.text()))
            << "step " << step;
    }
}

TEST(TreeSitterHighlighter, AnEditThatDoesNotLeadToTheNewTextIsRefusedAndChangesNothing) {
    TextBuffer buffer(text_of("[1, 2]\n[3]"));
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const std::string before = render(*highlighter, buffer.snapshot());
    const auto change = buffer.replace(1, 2, "\"long\"");
    ASSERT_TRUE(change.has_value());

    const auto wrong_text = highlighter->apply(*change, text_of("[1, 2]\n[3]"));
    ASSERT_FALSE(wrong_text.has_value());
    EXPECT_EQ(wrong_text.error().code, ErrorCode::invalid_argument);

    TextChange past_the_end = *change;
    past_the_end.offset = 1000;
    EXPECT_FALSE(highlighter->apply(past_the_end, buffer.snapshot()).has_value());
    EXPECT_EQ(render(*highlighter, text_of("[1, 2]\n[3]")), before);

    ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    EXPECT_EQ(render(*highlighter, buffer.snapshot()), fresh_render(buffer.snapshot()));
}

TEST(TreeSitterHighlighter, TheVersionChangesWithEachEdit) {
    TextBuffer buffer(text_of("[1]"));
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const std::uint64_t first = highlighter->version();
    const auto change = buffer.insert(2, "2");
    ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    EXPECT_NE(highlighter->version(), first);
}

namespace {

// Objects within objects, so that no node has more than a few dozen children.
std::string nested_json(int groups) {
    std::string out = "{\n";
    for (int a = 0; a < groups; ++a) {
        out += "  \"group" + std::to_string(a) + "\": {\n";
        for (int b = 0; b < 30; ++b) {
            out += "    \"item" + std::to_string(b) +
                   "\": [1, 2.5, \"value\", true, null, {\"a\": \"b\"}]";
            out += b + 1 < 30 ? ",\n" : "\n";
        }
        out += a + 1 < groups ? "  },\n" : "  }\n";
    }
    return out + "}\n";
}

} // namespace

namespace {

// One object with many members, which is what a long list or a flat data file looks like.
std::string flat_json(int members) {
    std::string out = "{\n";
    for (int i = 0; i < members; ++i) {
        out +=
            "  \"key" + std::to_string(i) + "\": [1, 2.5, \"value\", true, null, {\"a\": \"b\"}]";
        out += i + 1 < members ? ",\n" : "\n";
    }
    return out + "}\n";
}

double cpu_seconds() {
    return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
}

} // namespace

// The runtime that fetch-tree-sitter.sh pins reuses the nodes of a long list in logarithmic time;
// the release before it parsed each member again, so that an edit cost a tenth of the first parse
// on a document of this size and grew with it. Processor time, with a margin of a hundred.
TEST(TreeSitterHighlighter, AnEditToADocumentWithManyMembersCostsAFractionOfTheFirstParse) {
    TextBuffer buffer(text_of(flat_json(15000)));
    const double before_first = cpu_seconds();
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const double first_parse = cpu_seconds() - before_first;

    constexpr int edits = 10;
    const std::size_t at = buffer.snapshot().size() / 2;
    const double before_edits = cpu_seconds();
    for (int i = 0; i < edits; ++i) {
        const auto change = i % 2 == 0 ? buffer.insert(at, " ") : buffer.erase(at, at + 1);
        ASSERT_TRUE(change.has_value());
        ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    }
    const double per_edit = (cpu_seconds() - before_edits) / edits;
    EXPECT_LT(per_edit * 100, first_parse)
        << "first parse " << first_parse << " s, an edit " << per_edit << " s";
    EXPECT_EQ(render(*highlighter, buffer.snapshot()), fresh_render(buffer.snapshot()));
}

TEST(TreeSitterHighlighter, AnEditReparsesAFractionOfTheBytesOfTheFirstParse) {
    TextBuffer buffer(text_of(nested_json(700)));
    ASSERT_GT(buffer.snapshot().size(), 1000u * 1000);
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const std::size_t first_parse = highlighter->bytes_read();
    ASSERT_GE(first_parse, buffer.snapshot().size());

    const std::size_t at = buffer.snapshot().size() / 2;
    const auto change = buffer.replace(at, at, " ");
    ASSERT_TRUE(change.has_value());
    ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    const std::size_t reparse = highlighter->bytes_read() - first_parse;
    EXPECT_GT(reparse, 0u);
    EXPECT_LT(reparse * 50, first_parse) << reparse << " of " << first_parse;
}

TEST(TreeSitterHighlighter, AStopEndsTheParseOfALargeText) {
    const Text text = text_of(nested_json(700));
    std::stop_source source;
    source.request_stop();
    const auto cancelled = TreeSitterHighlighter::create("json", text, source.get_token());
    ASSERT_FALSE(cancelled.has_value());
    EXPECT_EQ(cancelled.error().message, "cancelled");
    EXPECT_TRUE(TreeSitterHighlighter::create("json", text, std::stop_token{}).has_value());
}

TEST(TreeSitterHighlighter, AStopEndsTheReparseAndLeavesNoTree) {
    TextBuffer buffer(text_of(nested_json(700)));
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const auto change = buffer.insert(buffer.snapshot().size() / 2, "[");
    std::stop_source source;
    source.request_stop();
    // A reparse of one edit may finish before the parser looks at the flag; a failure leaves no
    // tree, and a success is a correct one.
    const auto result = highlighter->apply(std::span<const TextChange>(&*change, 1),
                                           buffer.snapshot(), source.get_token());
    if (!result) {
        EXPECT_TRUE(highlighter->spans(1).empty());
        EXPECT_FALSE(highlighter->apply(*change, buffer.snapshot()).has_value());
    } else {
        EXPECT_EQ(render(*highlighter, buffer.snapshot()), fresh_render(buffer.snapshot()));
    }
}

TEST(TreeSitterHighlighter, ASnapshotKeepsTheTextItWasTakenAt) {
    TextBuffer buffer(text_of("[1, true]\n[2]"));
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const auto snapshot = highlighter->snapshot();
    const std::string before = render(*snapshot, buffer.snapshot());
    EXPECT_EQ(before, render(*highlighter, buffer.snapshot()));
    EXPECT_EQ(snapshot->root_scope(), "source.json");

    const auto change = buffer.replace(1, 2, "\"changed\"");
    ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    EXPECT_EQ(render(*snapshot, text_of("[1, true]\n[2]")), before);
    EXPECT_NE(render(*highlighter, buffer.snapshot()), before);
}

TEST(TreeSitterHighlighter, ASnapshotHasNoSpansOnALineOfMoreThanTheLimit) {
    std::string long_line = "[1";
    for (std::size_t i = 0; i < max_highlighted_line_units; ++i) {
        long_line += ",1";
    }
    const Text text = text_of(long_line + "]\n[2]\n");
    const auto highlighter = json_highlighter(text);
    ASSERT_TRUE(highlighter);
    EXPECT_FALSE(highlighter->spans(0).empty());
    const auto snapshot = highlighter->snapshot();
    EXPECT_TRUE(snapshot->spans(0).empty());
    EXPECT_EQ(snapshot->spans(1).size(), 1u);
}

TEST(TreeSitterHighlighter, ASnapshotCanBeReadWhileTheHighlighterGoesOnEditing) {
    TextBuffer buffer(text_of(nested_json(100)));
    const auto highlighter = json_highlighter(buffer.snapshot());
    ASSERT_TRUE(highlighter);
    const auto snapshot = highlighter->snapshot();
    const Text original = buffer.snapshot();
    const std::string expected = render(*snapshot, original);

    std::atomic<bool> done = false;
    // A second snapshot of the same tree, read on this thread's behalf while the first is.
    std::thread reader([&] {
        while (!done) {
            EXPECT_EQ(render(*snapshot, original), expected);
        }
    });
    for (int i = 0; i < 200; ++i) {
        const auto change = buffer.insert(buffer.snapshot().line_start(3) + 3, "x");
        ASSERT_TRUE(highlighter->apply(*change, buffer.snapshot()).has_value());
    }
    done = true;
    reader.join();
    EXPECT_EQ(render(*snapshot, original), expected);
}

// The brackets of strings and comments are left out of the pairs that a caret matches, with the
// grammar that tells them apart, and the work is limited to the lines near the caret.
TEST(TreeSitterHighlighter, TheBracketsOfStringsAndCommentsAreNotMatched) {
    std::string source = "int f(int a) {\n  return g(\"(\", a); // )\n}\n";
    const Text text = text_of(source);
    const auto highlighter = highlighter_for("cpp", text);
    ASSERT_NE(highlighter, nullptr);
    const std::size_t call = source.find("g(") + 1;
    const std::size_t close = source.find("a);") + 1;
    EXPECT_EQ(matched_brackets(text, 0, text.size(), {Selection::caret(call)}, MatchBrackets::near,
                               highlighter.get()),
              (std::vector<std::size_t>{call, close}));
    EXPECT_NE(matched_brackets(text, 0, text.size(), {Selection::caret(call)}, MatchBrackets::near),
              (std::vector<std::size_t>{call, close}))
        << "without the grammar, the bracket in the string closes the call";
}

TEST(TreeSitterHighlighter, MatchingBracketsCostsTheSameInALongDocumentAsInAShortOne) {
    const auto milliseconds = [](int lines, std::size_t& asked) {
        std::string source;
        for (int line = 0; line < lines; ++line) {
            source += "  if (f(a[1], \"(x\")) { g(b); }  // )\n";
        }
        const Text text = text_of(source);
        const auto highlighter = highlighter_for("cpp", text);
        EXPECT_NE(highlighter, nullptr);
        struct Counting final : Highlighter {
            const Highlighter& inner;
            mutable std::size_t asked = 0;
            explicit Counting(const Highlighter& inner) : inner(inner) {}
            std::vector<HighlightSpan> spans(std::size_t line) const override {
                ++asked;
                return inner.spans(line);
            }
            std::string_view root_scope() const override {
                return inner.root_scope();
            }
            std::uint64_t version() const override {
                return inner.version();
            }
        } counting(*highlighter);
        const std::size_t caret = text.line_start(static_cast<std::size_t>(lines) / 2) + 5;
        const std::clock_t begin = std::clock();
        std::vector<std::size_t> marked;
        for (int i = 0; i < 5; ++i) {
            marked = matched_brackets(text, caret - 500, caret + 1500, {Selection::caret(caret)},
                                      MatchBrackets::near, &counting);
        }
        EXPECT_EQ(marked.size(), 2u);
        asked = counting.asked / 5;
        return 1000.0 * static_cast<double>(std::clock() - begin) / CLOCKS_PER_SEC;
    };
    std::size_t asked_short = 0;
    std::size_t asked_long = 0;
    const double short_document = milliseconds(3'000, asked_short);
    const double long_document = milliseconds(60'000, asked_long);
    EXPECT_EQ(asked_long, asked_short) << "the lines asked about are those near the caret";
    EXPECT_LE(asked_long, 2 * marked_bracket_lines + 1);
    if (anvil::test::timing_is_meaningful) {
        EXPECT_LT(long_document, 4 * short_document + 20.0);
    }
}

#else

TEST(TreeSitterHighlighter, NeedsTheTreeSitterSources) {
    GTEST_SKIP() << "built without .deps/tree-sitter; run scripts/fetch-tree-sitter.sh";
}

#endif
