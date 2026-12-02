#include "anvil/core/snippet.hpp"

#include <gtest/gtest.h>

using namespace anvil::core;

namespace {

// The selected part of an expansion, which is empty for a caret.
std::string selected(const SnippetExpansion& expansion) {
    return expansion.text.substr(expansion.select_start,
                                 expansion.select_end - expansion.select_start);
}

} // namespace

TEST(SnippetTest, PlainTextIsItselfWithTheCaretAtItsEnd) {
    const SnippetExpansion expansion = expand_snippet("console.log");
    EXPECT_EQ(expansion.text, "console.log");
    EXPECT_EQ(expansion.select_start, 11u);
    EXPECT_EQ(expansion.select_end, 11u);
}

TEST(SnippetTest, ATabStopWithoutADefaultIsEmptyAndTheCaretIsThere) {
    const SnippetExpansion expansion = expand_snippet("foo($1)");
    EXPECT_EQ(expansion.text, "foo()");
    EXPECT_EQ(expansion.select_start, 4u);
    EXPECT_EQ(expansion.select_end, 4u);
}

TEST(SnippetTest, ADefaultIsWrittenAndSelected) {
    const SnippetExpansion expansion = expand_snippet("for (${1:item} of ${2:items}) {}");
    EXPECT_EQ(expansion.text, "for (item of items) {}");
    EXPECT_EQ(selected(expansion), "item");
}

TEST(SnippetTest, TheFirstTabStopIsTheLowestAboveZeroWhateverTheOrderInTheText) {
    const SnippetExpansion expansion = expand_snippet("${3:c} ${2:b} ${5:e}");
    EXPECT_EQ(expansion.text, "c b e");
    EXPECT_EQ(selected(expansion), "b");
}

TEST(SnippetTest, ZeroIsWhereTheCaretGoesWhenThereIsNoOtherTabStop) {
    const SnippetExpansion expansion = expand_snippet("a$0b");
    EXPECT_EQ(expansion.text, "ab");
    EXPECT_EQ(expansion.select_start, 1u);
    EXPECT_EQ(expansion.select_end, 1u);

    const SnippetExpansion with_others = expand_snippet("a$0${1:b}c");
    EXPECT_EQ(with_others.text, "abc");
    EXPECT_EQ(selected(with_others), "b");
}

TEST(SnippetTest, AllPlacesOfATabStopShowItsDefault) {
    const SnippetExpansion expansion = expand_snippet("$1 = ${1:name};");
    EXPECT_EQ(expansion.text, "name = name;");
    EXPECT_EQ(expansion.select_start, 0u);
    EXPECT_EQ(selected(expansion), "name");
}

TEST(SnippetTest, TheFirstDefaultThatIsGivenForANumberIsTheOneEveryPlaceShows) {
    EXPECT_EQ(expand_snippet("${1:first} ${1:second} $1").text, "first first first");
}

TEST(SnippetTest, DefaultsNest) {
    EXPECT_EQ(expand_snippet("${1:a ${2:b} c}").text, "a b c");
    EXPECT_EQ(selected(expand_snippet("${1:a ${2:b} c}")), "a b c");
}

TEST(SnippetTest, AChoiceShowsItsFirstOption) {
    const SnippetExpansion expansion = expand_snippet("${1|one,two,three|} x");
    EXPECT_EQ(expansion.text, "one x");
    EXPECT_EQ(selected(expansion), "one");
}

TEST(SnippetTest, AVariableIsItsNameOrItsDefault) {
    EXPECT_EQ(expand_snippet("$TM_FILENAME ${TM_LINE_INDEX}").text, "TM_FILENAME TM_LINE_INDEX");
    EXPECT_EQ(expand_snippet("${name:Anon}").text, "Anon");
}

TEST(SnippetTest, ATransformationIsLeftOut) {
    EXPECT_EQ(expand_snippet("a${1/(.*)/${1:/upcase}/}b").text, "ab");
}

TEST(SnippetTest, EscapesWriteTheirCharacter) {
    EXPECT_EQ(expand_snippet("\\$1 \\} \\\\ \\n").text, "$1 } \\ \\n");
    EXPECT_EQ(expand_snippet("${1:a\\}b}").text, "a}b");
}

TEST(SnippetTest, ADollarThatStartsNothingIsItself) {
    EXPECT_EQ(expand_snippet("$ and $- and ${} and {}").text, "$ and $- and ${} and {}");
    EXPECT_EQ(expand_snippet("price: 5$").text, "price: 5$");
}

TEST(SnippetTest, ATabStopThatIsNotClosedIsText) {
    EXPECT_EQ(expand_snippet("${1:abc").text, "${1:abc");
}

TEST(SnippetTest, NoSyntaxIsLeftInTheText) {
    const SnippetExpansion expansion = expand_snippet(
        "function ${1:name}(${2:args}) {\n\t$0\n}\n${3|a,b|} $4 ${5:x} $UNKNOWN ${6/a/b/}");
    EXPECT_EQ(expansion.text.find("${"), std::string::npos);
    EXPECT_EQ(expansion.text.find("$1"), std::string::npos);
    EXPECT_EQ(expansion.text.find("$0"), std::string::npos);
}

TEST(SnippetTest, ARecursiveDefaultEndsAndWritesWhatItCan) {
    const SnippetExpansion expansion = expand_snippet("${1:a${1:b}}");
    EXPECT_EQ(expansion.text, "ab");
}

TEST(SnippetTest, ANumberTooLargeToUseIsStillATabStop) {
    EXPECT_EQ(expand_snippet("x$99999999999999999999y").text, "xy");
}

TEST(SnippetTest, EscapingTextMakesItWriteOutAsItself) {
    for (const char* text : {"plain", "a$1b", "${x}", "back\\slash", "}{", "$"}) {
        EXPECT_EQ(expand_snippet(escape_snippet(text)).text, text) << text;
    }
}
