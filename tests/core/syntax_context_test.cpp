#include "anvil/core/string_content.hpp"

#include <gtest/gtest.h>
#include <map>

using namespace anvil::core;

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

// `x = "str" // note` on the first line, `foo` on the second.
struct Sample {
    Sample() {
        spans.lines[0] = {{0, 1, "variable.other"},
                          {4, 9, "string.quoted.double"},
                          {10, 17, "comment.line.double-slash"}};
    }
    Text text = *Text::from_utf8("x = \"str\" // note\nfoo");
    FixedSpans spans;
};

} // namespace

TEST(SyntaxContext, TheTextBeforeTheOffsetIsInAStringACommentOrCode) {
    const Sample sample;
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 1), SyntaxContext::code);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 7), SyntaxContext::string);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 15), SyntaxContext::comment);
}

TEST(SyntaxContext, TheCharacterBeforeTheOffsetDecidesNotTheOneAfter) {
    const Sample sample;
    // Just after the closing quote is still the string, and just before the opening one is not.
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 9), SyntaxContext::string);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 4), SyntaxContext::code);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 5), SyntaxContext::string);
}

TEST(SyntaxContext, TheStartOfALineAndALineWithoutSpansAreCode) {
    const Sample sample;
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 0), SyntaxContext::code);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 19), SyntaxContext::code);
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 22), SyntaxContext::code);
}

TEST(SyntaxContext, AnEscapeSequenceIsPartOfItsString) {
    Sample sample;
    sample.spans.lines[0] = {{4, 6, "string.quoted"}, {6, 8, "constant.character.escape"}};
    EXPECT_EQ(syntax_context_before(sample.text, sample.spans, 8), SyntaxContext::string);
}
