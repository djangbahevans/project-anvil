#include "anvil/core/language_selector.hpp"

#include <gtest/gtest.h>

using namespace anvil::core;

namespace {

Uri file(std::string path) {
    return Uri{"file", "", std::move(path), "", ""};
}

int score(const LanguageSelector& selector, const Uri& resource, std::string_view language = "ts",
          bool synchronized = true) {
    return score_selector(selector, {resource, language, synchronized});
}

DocumentFilter language(std::string id) {
    return {.language = std::move(id)};
}

DocumentFilter glob(std::string pattern) {
    return {.pattern = std::move(pattern)};
}

} // namespace

TEST(LanguageSelector, AnExactLanguageOrSchemeScoresTenAndAWildcardFive) {
    EXPECT_EQ(score({language("ts")}, file("/a.ts")), 10);
    EXPECT_EQ(score({language("*")}, file("/a.ts")), 5);
    EXPECT_EQ(score({language("py")}, file("/a.ts")), 0);
    EXPECT_EQ(score({{.scheme = "file"}}, file("/a.ts")), 10);
    EXPECT_EQ(score({{.scheme = "*"}}, file("/a.ts")), 5);
    EXPECT_EQ(score({{.scheme = "untitled"}}, file("/a.ts")), 0);
}

TEST(LanguageSelector, AFilterNeedsEveryPropertyItGivesAndScoresTheBestOfThem) {
    EXPECT_EQ(score({{.language = "ts", .scheme = "*"}}, file("/a.ts")), 10);
    EXPECT_EQ(score({{.language = "*", .scheme = "*"}}, file("/a.ts")), 5);
    EXPECT_EQ(score({{.language = "py", .scheme = "file"}}, file("/a.ts")), 0);
    EXPECT_EQ(score({{.language = "ts", .scheme = "untitled"}}, file("/a.ts")), 0);
}

TEST(LanguageSelector, AFilterThatGivesNothingMatchesNothingAndTheBestFilterCounts) {
    EXPECT_EQ(score({}, file("/a.ts")), 0);
    EXPECT_EQ(score({DocumentFilter{}}, file("/a.ts")), 0);
    EXPECT_EQ(score({language("*"), language("py"), language("ts")}, file("/a.ts")), 10);
    EXPECT_EQ(score({language("py"), language("*")}, file("/a.ts")), 5);
}

TEST(LanguageSelector, ADocumentThatIsNotSharedIsNotServed) {
    EXPECT_EQ(score({language("ts")}, file("/a.ts"), "ts", false), 0);
}

TEST(LanguageSelector, AGlobMatchesTheWholePathAndScoresTen) {
    EXPECT_EQ(score({glob("**/*.ts")}, file("/a/b.ts")), 10);
    EXPECT_EQ(score({glob("*.ts")}, file("/b.ts")), 0);
    EXPECT_EQ(score({glob("/a/b.ts")}, file("/a/b.ts")), 10);
    EXPECT_EQ(score({{.language = "py", .pattern = "**/*.ts"}}, file("/a/b.ts")), 0);
    EXPECT_EQ(score({{.language = "*", .pattern = "**/*.ts"}}, file("/a/b.ts")), 10);
}

TEST(LanguageSelector, APatternThatIsTheWholePathMatchesWhateverItsCharactersMean) {
    EXPECT_EQ(score({glob("/a/[b].ts")}, file("/a/[b].ts")), 10);
    EXPECT_EQ(score({glob("/a/[b].ts")}, file("/a/b.ts")), 10);
}

TEST(LanguageSelector, SurroundingWhitespaceOfAGlobIsLeftOut) {
    EXPECT_EQ(score({glob(" **/*.ts ")}, file("/a/b.ts")), 10);
}

TEST(LanguageSelector, TheFileOfAnAuthorityIsMatchedWithItsAuthority) {
    const Uri share{"file", "server", "/a/b.ts", "", ""};
    EXPECT_EQ(score({glob("//server/a/*.ts")}, share), 10);
    EXPECT_EQ(score({glob("/a/*.ts")}, share), 0);
}

TEST(LanguageSelector, ARelativePatternMatchesWhatIsBelowItsBase) {
    const auto relative = [](std::string base, std::string pattern) {
        return LanguageSelector{
            DocumentFilter{.pattern = RelativePattern{std::move(base), std::move(pattern)}}};
    };
    EXPECT_EQ(score(relative("/a", "*.ts"), file("/a/b.ts")), 10);
    EXPECT_EQ(score(relative("/a", "*.ts"), file("/a/c/b.ts")), 0);
    EXPECT_EQ(score(relative("/a", "**/*.ts"), file("/a/c/b.ts")), 10);
    EXPECT_EQ(score(relative("/a/", "b.ts"), file("/a/b.ts")), 10);
    EXPECT_EQ(score(relative("/ab", "*.ts"), file("/a/b.ts")), 0);
    EXPECT_EQ(score(relative("/a/./b", "*.ts"), file("/a/b/c.ts")), 10);
    EXPECT_EQ(score(relative("/a/../a", "*.ts"), file("/a/c.ts")), 10);
    EXPECT_EQ(score(relative("/x", "**"), file("/a/c.ts")), 0);
}

TEST(LanguageSelector, ANotebookFilterMatchesNoDocument) {
    EXPECT_EQ(score({{.language = "ts", .notebook_type = "jupyter-notebook"}}, file("/a.ts")), 0);
    EXPECT_EQ(score({{.notebook_type = "*"}}, file("/a.ts")), 0);
}

TEST(LanguageSelector, ASelectorIsExclusiveWhenEveryFilterIsAndBuiltInWhenOneIs) {
    EXPECT_TRUE(is_exclusive({{.language = "a", .exclusive = true}, {.exclusive = true}}));
    EXPECT_FALSE(is_exclusive({{.exclusive = true}, language("b")}));
    EXPECT_TRUE(is_builtin({language("a"), {.builtin = true}}));
    EXPECT_FALSE(is_builtin({language("a")}));
}
