#include "anvil/core/snippet.hpp"
#include "anvil/core/snippet_session.hpp"
#include "anvil/core/snippet_variables.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::core;

namespace {

// Where the user starts in an expansion that is inserted at the start of a text.
Selection start_of(const SnippetExpansion& expansion) {
    return SnippetSession({expansion.placeholders}).move(true).front();
}

std::string selected(const SnippetExpansion& expansion) {
    const Selection selection = start_of(expansion);
    return expansion.text.substr(selection.start(), selection.end() - selection.start());
}

nlohmann::json transform_of(const std::optional<SnippetTransform>& transform) {
    if (!transform) {
        return nullptr;
    }
    const auto optional = [](const std::optional<std::string>& value) {
        return value ? nlohmann::json(*value) : nlohmann::json(nullptr);
    };
    nlohmann::json format = nlohmann::json::array();
    for (const auto& part : transform->format) {
        if (const auto* text = std::get_if<std::string>(&part)) {
            format.push_back(*text);
        } else {
            const auto& group = std::get<SnippetFormat>(part);
            format.push_back({group.group, group.shorthand, optional(group.if_value),
                              optional(group.else_value)});
        }
    }
    return {{"pattern", transform->pattern}, {"options", transform->options}, {"format", format}};
}

nlohmann::json placeholders_of(const SnippetExpansion& expansion) {
    nlohmann::json places = nlohmann::json::array();
    for (const SnippetPlaceholder& place : expansion.placeholders) {
        places.push_back({place.index, place.begin, place.end,
                          place.enclosing ? static_cast<std::int64_t>(*place.enclosing) : -1,
                          place.choices, transform_of(place.transform)});
    }
    return places;
}

// A transform that is copied to a mirror is made of the `source` of the regular expression, which
// writes `/` as `\/` and no pattern as `(?:)`.
nlohmann::json with_plain_patterns(nlohmann::json places) {
    for (nlohmann::json& place : places) {
        if (!place[5].is_null()) {
            std::string pattern = place[5]["pattern"];
            for (std::size_t at = 0; (at = pattern.find("\\/", at)) != std::string::npos; ++at) {
                pattern.erase(at, 1);
            }
            place[5]["pattern"] = pattern == "(?:)" ? "" : pattern;
        }
    }
    return places;
}

} // namespace

TEST(SnippetTest, MatchesVisualStudioCode) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/snippet_cases.json");
    const nlohmann::json recorded = nlohmann::json::parse(file);
    int failures = 0;
    for (const nlohmann::json& expected : recorded["cases"]) {
        const std::string snippet = expected["snippet"];
        const SnippetExpansion expansion = expand_snippet(snippet);
        const nlohmann::json places = with_plain_patterns(placeholders_of(expansion));
        if (nlohmann::json(expansion.text) != expected["text"] ||
            places != with_plain_patterns(expected["placeholders"])) {
            ADD_FAILURE() << expected["snippet"].dump() << "\nexpected " << expected["text"].dump()
                          << " " << expected["placeholders"].dump() << "\ngot "
                          << nlohmann::json(expansion.text).dump() << " " << places.dump();
            if (++failures == 5) {
                break;
            }
        }
    }
    EXPECT_EQ(recorded["cases"].size(), 3551u);
}

TEST(SnippetTest, PlainTextIsItselfWithoutTabStops) {
    const SnippetExpansion expansion = expand_snippet("console.log");
    EXPECT_EQ(expansion.text, "console.log");
    EXPECT_TRUE(expansion.placeholders.empty());
}

TEST(SnippetTest, ATabStopWithoutADefaultIsEmptyAndTheCaretIsThere) {
    const SnippetExpansion expansion = expand_snippet("foo($1)");
    EXPECT_EQ(expansion.text, "foo()");
    EXPECT_EQ(start_of(expansion), Selection::caret(4));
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
    EXPECT_EQ(start_of(expansion), Selection::caret(1));

    const SnippetExpansion with_others = expand_snippet("a$0${1:b}c");
    EXPECT_EQ(with_others.text, "abc");
    EXPECT_EQ(selected(with_others), "b");
}

TEST(SnippetTest, AllPlacesOfATabStopShowItsDefault) {
    const SnippetExpansion expansion = expand_snippet("$1 = ${1:name};");
    EXPECT_EQ(expansion.text, "name = name;");
    EXPECT_EQ(start_of(expansion).start(), 0u);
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

TEST(SnippetTest, AVariableThatNothingResolvesWritesItsDefaultOrNothing) {
    EXPECT_EQ(expand_snippet("a $TM_FILENAME ${TM_LINE_INDEX} b").text, "a   b");
    EXPECT_EQ(expand_snippet("${name:Anon}").text, "Anon");
}

TEST(SnippetTest, ATransformationIsKeptAndNotApplied) {
    const SnippetExpansion expansion = expand_snippet("a${1/(.*)/-${1:/upcase}/g}b");
    EXPECT_EQ(expansion.text, "ab");
    ASSERT_EQ(expansion.placeholders.size(), 2u);
    const SnippetTransform expected{
        .pattern = "(.*)",
        .options = "g",
        .format = {"-", SnippetFormat{.group = 1, .shorthand = "upcase"}}};
    EXPECT_EQ(expansion.placeholders[0].transform, expected);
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

TEST(SnippetTest, EveryPlaceOfEveryTabStopIsReportedWithAFinalOneAtTheEnd) {
    const SnippetExpansion expansion = expand_snippet("${2:a ${1|x,y|}} $1.");
    EXPECT_EQ(expansion.text, "a x x.");
    ASSERT_EQ(expansion.placeholders.size(), 4u);
    const auto& [outer, inner, mirror, last] =
        std::tie(expansion.placeholders[0], expansion.placeholders[1], expansion.placeholders[2],
                 expansion.placeholders[3]);
    EXPECT_EQ(std::tie(outer.index, outer.begin, outer.end), std::tuple(2u, 0u, 3u));
    EXPECT_EQ(std::tie(inner.index, inner.begin, inner.end), std::tuple(1u, 2u, 3u));
    EXPECT_EQ(inner.enclosing, 0u);
    EXPECT_EQ(inner.choices, (std::vector<std::string>{"x", "y"}));
    EXPECT_EQ(std::tie(mirror.index, mirror.begin, mirror.end), std::tuple(1u, 4u, 5u));
    EXPECT_EQ(mirror.choices, inner.choices);
    EXPECT_EQ(std::tie(last.index, last.begin, last.end), std::tuple(0u, 6u, 6u));
}

TEST(SnippetTest, DefaultsThatMultiplyOrNestWithoutEndAreCutOff) {
    std::string doubling;
    for (int i = 1; i <= 40; ++i) {
        doubling += "${" + std::to_string(i) + ":$" + std::to_string(i + 1) + "$" +
                    std::to_string(i + 1) + "}";
    }
    doubling += "${41:xxxxxxxx}";
    EXPECT_LT(expand_snippet(doubling).text.size(), 4u << 20);

    std::string deep;
    for (int i = 0; i < 100'000; ++i) {
        deep += "${1:";
    }
    EXPECT_LT(expand_snippet(deep).text.size(), deep.size() + 1);
}

TEST(SnippetTest, ANumberTooLargeToUseIsStillATabStop) {
    EXPECT_EQ(expand_snippet("x$99999999999999999999y").text, "xy");
}

TEST(SnippetTest, EscapingTextMakesItWriteOutAsItself) {
    for (const char* text : {"plain", "a$1b", "${x}", "back\\slash", "}{", "$"}) {
        EXPECT_EQ(expand_snippet(escape_snippet(text)).text, text) << text;
    }
}

TEST(SnippetVariablesTest, MatchesVisualStudioCode) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/snippet_variable_cases.json");
    const auto recorded = nlohmann::json::parse(file);
    std::size_t failures = 0;
    for (const auto& expected : recorded["cases"]) {
        const Text text = *Text::from_utf8(expected["text"].get<std::string>());
        const auto& selection = expected["selection"];
        const auto offset = [&](std::size_t i) {
            return text.offset_at(
                {selection[i].get<std::size_t>() - 1, selection[i + 1].get<std::size_t>() - 1});
        };
        const SnippetSelection context{.text = text,
                                       .selection = {offset(0), offset(2)},
                                       .cursor_index = expected["cursor"],
                                       .cursor_count = 3};
        SnippetVariables variables;
        variables.file_path = expected["file"];
        if (variables.file_path.starts_with("/work/")) {
            variables.relative_file_path = variables.file_path.substr(6);
        }
        variables.clipboard = expected["clipboard"];
        variables.spread_clipboard = expected["spread"];
        if (!expected["workspace"].is_null()) {
            variables.workspace_folder = expected["workspace"];
            variables.workspace_name = "work";
        }
        if (expected["comments"].contains("lineCommentToken")) {
            variables.comments.line = expected["comments"]["lineCommentToken"];
            variables.comments.block = BlockComment{expected["comments"]["blockCommentStartToken"],
                                                    expected["comments"]["blockCommentEndToken"]};
        }
        variables.time = expected["environment"].get<decltype(variables.time)>();
        variables.random = [](std::string_view name) {
            return name == "RANDOM"       ? "123456"
                   : name == "RANDOM_HEX" ? "abcdef"
                                          : "01234567-89ab-4cde-8fab-0123456789ab";
        };
        const auto expansion = expand_snippet(
            expected["snippet"].get<std::string>(), {},
            [&](std::string_view name, std::optional<std::string_view> indentation) {
                return resolve_snippet_variable(name, variables, context, indentation);
            });
        auto places = nlohmann::json::array();
        for (const auto& place : expansion.placeholders) {
            places.push_back({place.index, place.begin, place.end});
        }
        if (nlohmann::json(expansion.text) != expected["result"] || places != expected["places"]) {
            ADD_FAILURE() << expected.dump() << "\ngot " << nlohmann::json(expansion.text) << " "
                          << places;
            if (++failures == 5) {
                break;
            }
        }
    }
    EXPECT_EQ(recorded["cases"].size(), 595u);
}

TEST(SnippetVariablesTest, ResolvedValuesAreLiteralAndReplaceNestedDefaults) {
    int calls = 0;
    const auto expansion = expand_snippet(
        "${known:${1:default}$unused} $known $0", {},
        [&](std::string_view name, std::optional<std::string_view>) -> std::optional<std::string> {
            EXPECT_EQ(name, "known");
            return ++calls == 1 ? "$2\\x" : "next";
        });
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(expansion.text, "$2\\x next ");
    ASSERT_EQ(expansion.placeholders.size(), 1u);
    EXPECT_EQ(expansion.placeholders[0].index, 0u);
}

TEST(SnippetVariablesTest, WindowsPathNamesAndUnknownVariablesHaveDeterministicValues) {
    SnippetVariables variables;
    variables.file_path = R"(C:\work\.config.test.cpp)";
    const SnippetSelection selection;
    EXPECT_FALSE(resolve_snippet_variable("TM_FILENAME", SnippetVariables{}, selection));
    EXPECT_EQ(resolve_snippet_variable("TM_FILENAME", variables, selection), ".config.test.cpp");
    EXPECT_EQ(resolve_snippet_variable("TM_FILENAME_BASE", variables, selection), ".config.test");
    EXPECT_EQ(resolve_snippet_variable("TM_DIRECTORY", variables, selection), R"(C:\work)");
    EXPECT_EQ(resolve_snippet_variable("TM_DIRECTORY_BASE", variables, selection), "work");
    variables.time["UNKNOWN"] = "ignored";
    EXPECT_FALSE(resolve_snippet_variable("UNKNOWN", variables, selection));
    EXPECT_FALSE(resolve_snippet_variable("RANDOM", variables, selection));
    variables.file_path = R"(C:\file)";
    EXPECT_EQ(resolve_snippet_variable("TM_DIRECTORY", variables, selection), "C:\\");
    EXPECT_EQ(resolve_snippet_variable("TM_DIRECTORY_BASE", variables, selection), "");
}

TEST(SnippetVariablesTest, BackslashesInPosixFileNamesAreLiteral) {
    SnippetVariables variables;
    variables.file_path = R"(/work/name\with\slashes.cpp)";
    EXPECT_EQ(resolve_snippet_variable("TM_FILENAME", variables, {}), R"(name\with\slashes.cpp)");
    EXPECT_EQ(resolve_snippet_variable("TM_DIRECTORY", variables, {}), "/work");
}
