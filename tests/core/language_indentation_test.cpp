#include "anvil/core/indent_rules.hpp"
#include "anvil/core/language_indentation.hpp"
#include "anvil/core/language_indentation_table.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

using namespace anvil::core;

namespace {

std::string read_text(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    EXPECT_TRUE(stream.is_open()) << file;
    std::ostringstream text;
    text << stream.rdbuf();
    return text.str();
}

} // namespace

TEST(LanguageIndentation, TheRulesOfAConfigurationAreRead) {
    const ReadIndentation read = read_language_indentation(R"j({
        // comment
        "indentationRules": {
            "increaseIndentPattern": "a",
            "decreaseIndentPattern": {"pattern": "b", "flags": "i"},
            "indentNextLinePattern": "c",
            "unIndentedLinePattern": "d",
        },
        "onEnterRules": [
            {"beforeText": "x", "action": {"indent": "none"}},
            {"beforeText": "x", "afterText": "y", "previousLineText": "z",
             "action": {"indent": "indent", "appendText": "* ", "removeText": 2}},
            {"beforeText": "x", "action": {"indent": "indentOutdent"}},
            {"beforeText": "x", "action": {"indent": "outdent"}}
        ]
    })j");
    EXPECT_TRUE(read.problems.empty());
    ASSERT_TRUE(read.indentation.rules);
    EXPECT_EQ(read.indentation.rules->increase, (RegExpSource{"a", ""}));
    EXPECT_EQ(read.indentation.rules->decrease, (RegExpSource{"b", "i"}));
    EXPECT_EQ(read.indentation.rules->indent_next_line, (RegExpSource{"c", ""}));
    EXPECT_EQ(read.indentation.rules->unindented_line, (RegExpSource{"d", ""}));
    ASSERT_TRUE(read.indentation.on_enter);
    ASSERT_EQ(read.indentation.on_enter->size(), 4u);
    const OnEnterRule& full = (*read.indentation.on_enter)[1];
    EXPECT_EQ(full.after_text, (RegExpSource{"y", ""}));
    EXPECT_EQ(full.previous_line_text, (RegExpSource{"z", ""}));
    EXPECT_EQ(full.action, IndentAction::indent);
    EXPECT_EQ(full.append_text, "* ");
    EXPECT_EQ(full.remove_text, 2u);
    EXPECT_EQ((*read.indentation.on_enter)[0].action, IndentAction::none);
    EXPECT_EQ((*read.indentation.on_enter)[2].action, IndentAction::indent_outdent);
    EXPECT_EQ((*read.indentation.on_enter)[3].action, IndentAction::outdent);
}

TEST(LanguageIndentation, WhatIsWrongIsLeftOutWithAProblem) {
    const ReadIndentation read = read_language_indentation(R"j({
        "indentationRules": {"increaseIndentPattern": "a"},
        "onEnterRules": [
            1,
            {"beforeText": "x", "action": {"indent": "sideways"}},
            {"action": {"indent": "none"}},
            {"beforeText": {"pattern": 1}, "action": {"indent": "none"}},
            {"beforeText": "x", "action": {"indent": "none", "appendText": 1, "removeText": -1}}
        ]
    })j");
    EXPECT_FALSE(read.indentation.rules);
    ASSERT_TRUE(read.indentation.on_enter);
    EXPECT_EQ(read.indentation.on_enter->size(), 1u);
    EXPECT_TRUE(read.indentation.on_enter->front().append_text.empty());
    EXPECT_EQ(read.indentation.on_enter->front().remove_text, 0u);
    EXPECT_EQ(read.problems.size(), 8u);
    EXPECT_EQ(read_language_indentation("[]").problems.size(), 1u);
    EXPECT_TRUE(read_language_indentation("{}").indentation.empty());
}

TEST(LanguageIndentation, ReadsWhetherBlocksAreOffSide) {
    const auto read = [](const char* text) { return read_language_indentation(text); };
    EXPECT_EQ(read(R"j({"folding": {"offSide": true}})j").indentation.off_side, true);
    EXPECT_EQ(read(R"j({"folding": {"offSide": false}})j").indentation.off_side, false);
    EXPECT_EQ(read(R"j({"folding": {"markers": {}}})j").indentation.off_side, std::nullopt);
    EXPECT_FALSE(read(R"j({"folding": {"offSide": false}})j").indentation.empty());
    const ReadIndentation wrong = read(R"j({"folding": {"offSide": "yes"}})j");
    EXPECT_EQ(wrong.indentation.off_side, std::nullopt);
    EXPECT_EQ(wrong.problems.size(), 1u);

    const LanguageIndentation base = read(R"j({"folding": {"offSide": true}})j").indentation;
    EXPECT_EQ(base.overlaid_with({}).off_side, true);
    EXPECT_EQ(base.overlaid_with(read(R"j({"folding": {"offSide": false}})j").indentation).off_side,
              false);
    EXPECT_EQ(builtin_language_indentation("python")->off_side, true);
    EXPECT_EQ(builtin_language_indentation("plaintext")->off_side, true);
    EXPECT_EQ(builtin_language_indentation("cpp")->off_side, std::nullopt);
}

TEST(LanguageIndentation, AnOverlayReplacesThePropertiesThatItSets) {
    const LanguageIndentation base =
        read_language_indentation(R"j({"indentationRules": {"increaseIndentPattern": "a",
            "decreaseIndentPattern": "b"}})j")
            .indentation;
    const LanguageIndentation overlay =
        read_language_indentation(
            R"j({"onEnterRules": [{"beforeText": "x", "action": {"indent": "none"}}]})j")
            .indentation;
    const LanguageIndentation both = base.overlaid_with(overlay);
    EXPECT_EQ(both.rules, base.rules);
    EXPECT_EQ(both.on_enter, overlay.on_enter);
}

TEST(IndentSupport, AnExpressionThatDoesNotCompileIsLeftOutAndSaid) {
    LanguageIndentation indentation;
    indentation.on_enter = std::vector<OnEnterRule>{
        {{"(", ""}, std::nullopt, std::nullopt, IndentAction::indent, "", 0}};
    std::vector<std::string> problems;
    IndentSupport::create({}, indentation, &problems);
    EXPECT_EQ(problems.size(), 1u);
}

// A `-` beside `\w` in a class is a character in JavaScript and an error for PCRE2 as it is.
TEST(IndentSupport, EveryExpressionOfTheBuiltInLanguagesCompiles) {
    for (const LanguageIndentationRow& row : language_indentation_table) {
        std::vector<std::string> problems;
        IndentSupport::create({}, *builtin_language_indentation(row.id), &problems);
        EXPECT_TRUE(problems.empty()) << row.id << ": " << problems.front();
    }
}

// The table is what the reader makes of the language configuration files of the pinned checkout,
// merged for a language that several contributions name, in the order of the extension folders.
TEST(BuiltinLanguageIndentation, TheTableIsWhatTheReaderMakesOfTheConfigurationsOfTheCheckout) {
    const std::filesystem::path extensions = std::filesystem::path(ANVIL_VSCODE_DIR) / "extensions";
    if (!std::filesystem::exists(extensions)) {
        GTEST_SKIP() << "no VS Code checkout";
    }
    std::vector<std::filesystem::path> folders;
    for (const auto& entry : std::filesystem::directory_iterator(extensions)) {
        if (entry.is_directory() && std::filesystem::exists(entry.path() / "package.json")) {
            folders.push_back(entry.path());
        }
    }
    std::ranges::sort(folders);

    std::map<std::string, LanguageIndentation> expected;
    // Plain text is configured by the editor itself rather than by an extension.
    expected["plaintext"].off_side = true;
    for (const std::filesystem::path& folder : folders) {
        const auto manifest = nlohmann::json::parse(read_text(folder / "package.json"));
        for (const nlohmann::json& language :
             manifest.value("contributes", nlohmann::json::object())
                 .value("languages", nlohmann::json::array())) {
            if (!language.contains("configuration")) {
                continue;
            }
            const std::string id = language.at("id").get<std::string>();
            const std::filesystem::path file =
                folder / language.at("configuration").get<std::string>();
            const ReadIndentation read = read_language_indentation(read_text(file));
            EXPECT_TRUE(read.problems.empty()) << file;
            expected[id] = expected[id].overlaid_with(read.indentation);
        }
    }
    std::erase_if(expected, [](const auto& entry) { return entry.second.empty(); });
    EXPECT_GT(expected.size(), 30u);
    EXPECT_EQ(std::size(language_indentation_table), expected.size());
    for (const auto& [id, indentation] : expected) {
        const LanguageIndentation* builtin = builtin_language_indentation(id);
        ASSERT_NE(builtin, nullptr) << id;
        EXPECT_TRUE(*builtin == indentation) << id;
    }
}
