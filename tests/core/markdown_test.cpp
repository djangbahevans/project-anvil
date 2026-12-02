#include "anvil/core/markdown.hpp"

#include <chrono>
#include <gtest/gtest.h>
#include <random>
#include <string>

using namespace anvil::core;

namespace {

std::string show(const std::vector<MarkdownInline>& inlines);

std::string show(const MarkdownInline& node) {
    switch (node.kind) {
    case MarkdownInline::Kind::text:
        return node.text;
    case MarkdownInline::Kind::code:
        return "`" + node.text + "`";
    case MarkdownInline::Kind::emphasis:
        return "<em>" + show(node.children) + "</em>";
    case MarkdownInline::Kind::strong:
        return "<strong>" + show(node.children) + "</strong>";
    case MarkdownInline::Kind::strikethrough:
        return "<del>" + show(node.children) + "</del>";
    case MarkdownInline::Kind::link:
        return "<a " + node.url + ">" + show(node.children) + "</a>";
    case MarkdownInline::Kind::soft_break:
        return "\\n";
    case MarkdownInline::Kind::line_break:
        return "<br>";
    }
    return {};
}

std::string show(const std::vector<MarkdownInline>& inlines) {
    std::string result;
    for (const MarkdownInline& node : inlines) {
        result += show(node);
    }
    return result;
}

std::string show(const std::vector<MarkdownBlock>& blocks);

std::string show(const MarkdownBlock& block) {
    switch (block.kind) {
    case MarkdownBlock::Kind::paragraph:
        return "p{" + show(block.inlines) + "}";
    case MarkdownBlock::Kind::heading:
        return "h" + std::to_string(block.level) + "{" + show(block.inlines) + "}";
    case MarkdownBlock::Kind::code_block:
        return "pre:" + block.language + "{" + block.text + "}";
    case MarkdownBlock::Kind::block_quote:
        return "quote{" + show(block.children) + "}";
    case MarkdownBlock::Kind::list: {
        std::string result = block.ordered ? "ol" + std::to_string(block.start) + "{" : "ul{";
        for (const auto& item : block.items) {
            result += "li{" + show(item) + "}";
        }
        return result + "}";
    }
    case MarkdownBlock::Kind::rule:
        return "hr";
    }
    return {};
}

std::string show(const std::vector<MarkdownBlock>& blocks) {
    std::string result;
    for (const MarkdownBlock& block : blocks) {
        result += show(block);
    }
    return result;
}

std::string read(std::string_view markdown) {
    return show(parse_markdown(markdown));
}

} // namespace

TEST(MarkdownTest, NothingIsNoBlocks) {
    EXPECT_TRUE(parse_markdown("").empty());
    EXPECT_TRUE(parse_markdown("\n  \n\n").empty());
}

TEST(MarkdownTest, LinesOfOneParagraphAreSeparatedBySoftBreaks) {
    EXPECT_EQ(read("one\ntwo\n\nthree"), "p{one\\ntwo}p{three}");
}

TEST(MarkdownTest, TwoSpacesOrABackslashAtTheEndOfALineBreakIt) {
    EXPECT_EQ(read("one  \ntwo"), "p{one<br>two}");
    EXPECT_EQ(read("one\\\ntwo"), "p{one<br>two}");
    EXPECT_EQ(read("one \ntwo"), "p{one\\ntwo}");
}

TEST(MarkdownTest, LineEndingsOfAnyStyleSeparateLines) {
    EXPECT_EQ(read("a\r\nb\rc"), "p{a\\nb\\nc}");
}

TEST(MarkdownTest, EmphasisAndStrongNest) {
    EXPECT_EQ(read("*a* and _b_ and **c** and __d__"),
              "p{<em>a</em> and <em>b</em> and <strong>c</strong> and <strong>d</strong>}");
    EXPECT_EQ(read("***both***"), "p{<em><strong>both</strong></em>}");
    EXPECT_EQ(read("**a *b* c**"), "p{<strong>a <em>b</em> c</strong>}");
}

TEST(MarkdownTest, DelimitersThatDoNotPairStayText) {
    EXPECT_EQ(read("2 * 3 * 4"), "p{2 * 3 * 4}");
    EXPECT_EQ(read("*a"), "p{*a}");
    EXPECT_EQ(read("snake_case_name"), "p{snake_case_name}");
    EXPECT_EQ(read("a ** b"), "p{a ** b}");
}

TEST(MarkdownTest, ADelimiterRunMatchesInPartAndTheRestStaysText) {
    EXPECT_EQ(read("**a*"), "p{*<em>a</em>}");
    EXPECT_EQ(read("*a**"), "p{<em>a</em>*}");
}

TEST(MarkdownTest, TheRuleOfThreeKeepsOddRunsApart) {
    EXPECT_EQ(read("*foo**bar**baz*"), "p{<em>foo<strong>bar</strong>baz</em>}");
}

TEST(MarkdownTest, StrikethroughNeedsTwoTildes) {
    EXPECT_EQ(read("~~gone~~ ~kept~"), "p{<del>gone</del> ~kept~}");
}

TEST(MarkdownTest, CodeSpansHoldTheirTextAsItIs) {
    EXPECT_EQ(read("use `a*b*c` here"), "p{use `a*b*c` here}");
    EXPECT_EQ(read("``a ` b``"), "p{`a ` b`}");
    EXPECT_EQ(read("` a `"), "p{`a`}");
    EXPECT_EQ(read("`a\nb`"), "p{`a b`}");
    EXPECT_EQ(read("a ` b"), "p{a ` b}");
}

TEST(MarkdownTest, BackslashEscapesPunctuation) {
    EXPECT_EQ(read("\\*not\\* \\# \\a"), "p{*not* # \\a}");
}

TEST(MarkdownTest, EntitiesAreDecoded) {
    EXPECT_EQ(read("a &amp; b &lt;c&gt; &#65;&#x42; &bogus;"), "p{a & b <c> AB &bogus;}");
}

TEST(MarkdownTest, NumericEntitiesHaveAtMostSevenDigits) {
    EXPECT_EQ(read("&#0000065;"), "p{A}");
    EXPECT_EQ(read("&#00000065;"), "p{&#00000065;}");
    EXPECT_EQ(read("&#x0000041;"), "p{A}");
    EXPECT_EQ(read("&#x00000041;"), "p{&#x00000041;}");
}

TEST(MarkdownTest, LinksKeepTheirAddressAndDescription) {
    EXPECT_EQ(read("see [the *docs*](https://example.com/a?b=c) now"),
              "p{see <a https://example.com/a?b=c>the <em>docs</em></a> now}");
    EXPECT_EQ(read("[a](<https://x.y/with space> \"title\")"),
              "p{<a https://x.y/with space>a</a>}");
    EXPECT_EQ(read("[a](https://x.y/(b)) c"), "p{<a https://x.y/(b)>a</a> c}");
}

TEST(MarkdownTest, AnAddressOfAnySchemeIsKept) {
    EXPECT_EQ(read("[run](command:workbench.action.quit)"),
              "p{<a command:workbench.action.quit>run</a>}");
}

TEST(MarkdownTest, WhatIsNotACompleteLinkIsText) {
    EXPECT_EQ(read("[a] and [b](unfinished and [c][ref]"),
              "p{[a] and [b](unfinished and [c][ref]}");
}

TEST(MarkdownTest, ALinkDoesNotHoldAnotherLink) {
    EXPECT_EQ(read("[a [b](https://b.c) d](https://a.b)"),
              "p{<a https://a.b>a [b](https://b.c) d</a>}");
}

TEST(MarkdownTest, AnImageIsItsDescription) {
    EXPECT_EQ(read("![badge *x*](https://img.example/b.svg) text"), "p{badge <em>x</em> text}");
}

TEST(MarkdownTest, AutolinksAndBareAddressesAreLinks) {
    EXPECT_EQ(read("<https://a.b/c> and https://d.e/f_g_h, and <mailto:me@x.y>"),
              "p{<a https://a.b/c>https://a.b/c</a> and <a https://d.e/f_g_h>https://d.e/f_g_h</a>"
              ", and <a mailto:me@x.y>mailto:me@x.y</a>}");
    EXPECT_EQ(read("nothttps://a.b"), "p{nothttps://a.b}");
}

TEST(MarkdownTest, HtmlIsText) {
    EXPECT_EQ(read("a <b>bold</b> <script>x()</script>"), "p{a <b>bold</b> <script>x()</script>}");
    EXPECT_EQ(read("<div>\nhi\n</div>"), "p{<div>\\nhi\\n</div>}");
}

TEST(MarkdownTest, HeadingsHaveALevel) {
    EXPECT_EQ(read("# One\n## Two ##\n###### Six\n####### seven"),
              "h1{One}h2{Two}h6{Six}p{####### seven}");
    EXPECT_EQ(read("#hashtag"), "p{#hashtag}");
    EXPECT_EQ(read("#"), "h1{}");
}

TEST(MarkdownTest, ALineOfEqualsOrDashesUnderTextMakesItAHeading) {
    EXPECT_EQ(read("Title\n=====\nSub\n---\n"), "h1{Title}h2{Sub}");
    EXPECT_EQ(read("a\nb\n---"), "h2{a\\nb}");
}

TEST(MarkdownTest, AThematicBreakIsARule) {
    EXPECT_EQ(read("a\n\n---\n\n***\n\n_ _ _\n"), "p{a}hrhrhr");
}

TEST(MarkdownTest, FencedCodeKeepsItsLinesAndNamesItsLanguage) {
    EXPECT_EQ(read("```ts extra\nlet a = 1;\n\n  b();\n```\nafter"),
              "pre:ts{let a = 1;\n\n  b();}p{after}");
    EXPECT_EQ(read("~~~\n```\n~~~"), "pre:{```}");
    EXPECT_EQ(read("````\n```\n````"), "pre:{```}");
}

TEST(MarkdownTest, AFenceThatIsNotClosedRunsToTheEnd) {
    EXPECT_EQ(read("```\na\nb"), "pre:{a\nb}");
    EXPECT_EQ(read("```"), "pre:{}");
}

TEST(MarkdownTest, FencedCodeInterruptsAParagraph) {
    EXPECT_EQ(read("text\n```\ncode\n```"), "p{text}pre:{code}");
}

TEST(MarkdownTest, IndentedCodeIsCode) {
    EXPECT_EQ(read("    a\n\n      b\n\ntext"), "pre:{a\n\n  b}p{text}");
    EXPECT_EQ(read("text\n    still text"), "p{text\\nstill text}");
}

TEST(MarkdownTest, AMarkerOfAListMakesItems) {
    EXPECT_EQ(read("- a\n- b\n* c"), "ul{li{p{a}}li{p{b}}}ul{li{p{c}}}");
    EXPECT_EQ(read("1. a\n2. b"), "ol1{li{p{a}}li{p{b}}}");
    EXPECT_EQ(read("3) a\n4) b"), "ol3{li{p{a}}li{p{b}}}");
}

TEST(MarkdownTest, AListHasItsItemsAfterBlankLinesToo) {
    EXPECT_EQ(read("- a\n\n- b"), "ul{li{p{a}}li{p{b}}}");
}

TEST(MarkdownTest, AnItemHoldsWhatIsIndentedUnderIt) {
    EXPECT_EQ(read("- a\n  b\n- c\n\n  d\n"), "ul{li{p{a\\nb}}li{p{c}p{d}}}");
    EXPECT_EQ(read("- a\n  - b\n    - c\n- d"), "ul{li{p{a}ul{li{p{b}ul{li{p{c}}}}}}li{p{d}}}");
    EXPECT_EQ(read("1. a\n   ```\n   code\n   ```"), "ol1{li{p{a}pre:{code}}}");
}

TEST(MarkdownTest, ALazyLineContinuesTheParagraphOfAnItem) {
    EXPECT_EQ(read("- a\nb\n\nc"), "ul{li{p{a\\nb}}}p{c}");
}

TEST(MarkdownTest, AListInterruptsAParagraphOnlyWithAFilledItem) {
    EXPECT_EQ(read("text\n- a"), "p{text}ul{li{p{a}}}");
    EXPECT_EQ(read("text\n2. a"), "p{text\\n2. a}");
    EXPECT_EQ(read("text\n-"), "h2{text}");
}

TEST(MarkdownTest, ADashLineIsARuleAndNotAnItem) {
    EXPECT_EQ(read("- - -"), "hr");
    EXPECT_EQ(read("a\n\n* * *\n\nb"), "p{a}hrp{b}");
}

TEST(MarkdownTest, AnEmptyItemIsAnItem) {
    EXPECT_EQ(read("-\n- a"), "ul{li{}li{p{a}}}");
}

TEST(MarkdownTest, BlockQuotesHoldBlocks) {
    EXPECT_EQ(read("> a\n> b\n>\n> - c"), "quote{p{a\\nb}ul{li{p{c}}}}");
    EXPECT_EQ(read("> a\nlazy\n\nb"), "quote{p{a\\nlazy}}p{b}");
    EXPECT_EQ(read("> > deep"), "quote{quote{p{deep}}}");
}

TEST(MarkdownTest, ATabAtTheStartOfALineIsFourSpaces) {
    EXPECT_EQ(read("\tcode"), "pre:{code}");
    EXPECT_EQ(read("- a\n\t- b"), "ul{li{p{a}ul{li{p{b}}}}}");
}

TEST(MarkdownTest, ATabAfterSpacesReachesTheNextMultipleOfFour) {
    EXPECT_EQ(read("  \tcode"), "pre:{code}");
    EXPECT_EQ(read(" \t \tcode"), "pre:{    code}");
}

TEST(MarkdownTest, ANulCharacterIsTheReplacementCharacter) {
    EXPECT_EQ(read(std::string("a\0b", 3)), "p{a\xEF\xBF\xBD"
                                            "b}");
}

TEST(MarkdownTest, NestingStopsAtSixteenLevels) {
    const std::string deep = std::string(40, '>') + " text";
    const std::vector<MarkdownBlock> blocks = parse_markdown(deep);
    int levels = 0;
    const std::vector<MarkdownBlock>* at = &blocks;
    while (at->size() == 1 && at->front().kind == MarkdownBlock::Kind::block_quote) {
        at = &at->front().children;
        ++levels;
    }
    EXPECT_EQ(levels, 16);
    ASSERT_EQ(at->size(), 1u);
    EXPECT_EQ(at->front().kind, MarkdownBlock::Kind::paragraph);
}

TEST(MarkdownTest, TextPastTheLimitIsDroppedWhereACharacterEnds) {
    std::string text(markdown_limit - 1, 'a');
    text += "\xC3\xA9"
            "tail";
    const std::vector<MarkdownBlock> blocks = parse_markdown(text);
    ASSERT_EQ(blocks.size(), 1u);
    ASSERT_EQ(blocks.front().inlines.size(), 1u);
    EXPECT_EQ(blocks.front().inlines.front().text.size(), markdown_limit - 1);
}

TEST(MarkdownTest, ArbitraryTextIsReadWithoutFailing) {
    std::mt19937 random(7);
    const std::string alphabet = "ab *_~`[]()<>!\\\n#-+1.>&;:hpt/ \t";
    for (int round = 0; round < 3000; ++round) {
        std::string text;
        const std::size_t length = random() % 120;
        for (std::size_t i = 0; i < length; ++i) {
            text.push_back(alphabet[random() % alphabet.size()]);
        }
        (void)parse_markdown(text);
    }
}

TEST(MarkdownTest, ManyUnpairedDelimitersAreReadInGoodTime) {
    std::string text;
    for (int i = 0; i < 20000; ++i) {
        text += "*a _b ";
    }
    EXPECT_FALSE(parse_markdown(text).empty());
}

TEST(MarkdownTest, ClosersThatFindNoOpenerDoNotScanBackOverAllTheDelimitersAgain) {
    std::string text;
    for (std::size_t i = 0; i + 3 <= markdown_limit; i += 3) {
        text += "a* ";
    }
    const auto begin = std::chrono::steady_clock::now();
    EXPECT_FALSE(parse_markdown(text).empty());
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    EXPECT_LT(elapsed, std::chrono::milliseconds(1000));
}
