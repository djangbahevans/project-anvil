#include "anvil/core/char_class.hpp"
#include "anvil/core/words.hpp"

#include <gtest/gtest.h>
#include <random>
#include <string>
#include <unordered_set>

using namespace anvil::core;

namespace {

Text text_of(std::string_view content) {
    return *Text::from_utf8(content);
}

std::vector<std::string> words_of(std::initializer_list<std::string_view> contents,
                                  std::string_view leading = {},
                                  std::size_t limit = max_suggested_words) {
    std::vector<Text> texts;
    for (const std::string_view content : contents) {
        texts.push_back(text_of(content));
    }
    return find_words(texts, leading, limit);
}

using Words = std::vector<std::string>;

// The words as the definition gives them: runs of the characters that classify calls word
// characters, read one code point at a time.
Words reference_words(const std::vector<std::string>& contents, const std::string& leading,
                      std::size_t limit) {
    Words words;
    std::unordered_set<std::string> seen;
    for (const std::string& content : contents) {
        std::string word;
        const auto finish = [&] {
            if (!word.empty() && word != leading && !is_numeric_word(word) &&
                seen.insert(word).second && words.size() < limit) {
                words.push_back(word);
            }
            word.clear();
        };
        for (std::size_t at = 0; at < content.size();) {
            const char32_t code_point = decode_code_point(content, at);
            const std::size_t length = code_point < 0x80      ? 1
                                       : code_point < 0x800   ? 2
                                       : code_point < 0x10000 ? 3
                                                              : 4;
            if (is_word_character(code_point)) {
                word += content.substr(at, length);
            } else {
                finish();
            }
            at += length;
        }
        finish();
    }
    return words;
}

} // namespace

TEST(WordsTest, TheWordsAreTheRunsOfWordCharactersInTheOrderTheyFirstOccur) {
    EXPECT_EQ(words_of({"foo bar.baz\nfoo_1 bar"}), (Words{"foo", "bar", "baz", "foo_1"}));
    EXPECT_EQ(words_of({"  \n\t"}), Words{});
    EXPECT_EQ(words_of({""}), Words{});
}

TEST(WordsTest, NonAsciiCharactersAreWordCharacters) {
    EXPECT_EQ(words_of({"caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC-x"}),
              (Words{"caf\xC3\xA9", "\xE6\x97\xA5\xE6\x9C\xAC", "x"}));
}

TEST(WordsTest, TheTextsAreReadOneAfterTheOtherAndAWordDoesNotRunIntoTheNext) {
    EXPECT_EQ(words_of({"alpha", "alpha beta", "gamma"}), (Words{"alpha", "beta", "gamma"}));
    EXPECT_EQ(words_of({"ab", "cd"}), (Words{"ab", "cd"}));
}

TEST(WordsTest, TheLeadingWordIsLeftOutWhole) {
    EXPECT_EQ(words_of({"foo foobar foo"}, "foo"), (Words{"foobar"}));
}

TEST(WordsTest, NumbersAreLeftOut) {
    EXPECT_EQ(words_of({"x 42 1e5 0x1F a1 1e 0b2 Infinity 3.5 y"}),
              (Words{"x", "a1", "1e", "0b2", "y"}));
}

TEST(WordsTest, WhatJavaScriptReadsAsANumberIsNumeric) {
    for (const char* number :
         {"42", "007", "1e5", "1E5", "1e05", "0x1F", "0X1f", "0b101", "0o17", "0e0", "Infinity"}) {
        EXPECT_TRUE(is_numeric_word(number)) << number;
    }
    for (const char* word : {"", "1e", "e5", "1e5e", "0x", "0xg", "0b2", "0o8", "infinity", "1_000",
                             "a1", "_1", "00x1", "NaN", "\xC3\xA9"}) {
        EXPECT_FALSE(is_numeric_word(word)) << word;
    }
}

TEST(WordsTest, TheSearchStopsAtTheLimit) {
    EXPECT_EQ(words_of({"a b c d e"}, {}, 3), (Words{"a", "b", "c"}));
    EXPECT_EQ(words_of({"a b", "c d"}, {}, 3), (Words{"a", "b", "c"}));
    EXPECT_EQ(words_of({"a b"}, {}, 2), (Words{"a", "b"}));
    EXPECT_EQ(words_of({"a a a b"}, {}, 2), (Words{"a", "b"}));
}

TEST(WordsTest, AStopRequestedBeforeTheSearchGivesNothing) {
    std::stop_source source;
    source.request_stop();
    const std::vector<Text> texts{text_of("one two three")};
    EXPECT_TRUE(find_words(texts, {}, max_suggested_words, source.get_token()).empty());
}

TEST(WordsTest, TextOfSeveralStorageChunksKeepsAWordThatSpansThem) {
    std::string big(200000, 'a');
    big += " tail";
    const std::vector<Text> texts{text_of(big)};
    const Words found = find_words(texts, {});
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].size(), 200000u);
    EXPECT_EQ(found[1], "tail");
}

TEST(WordsTest, ArbitraryTextGivesTheWordsOfTheDefinition) {
    std::mt19937 random(11);
    const std::vector<std::string> alphabet = {"a",
                                               "b",
                                               "_",
                                               "1",
                                               "0",
                                               "x",
                                               "e",
                                               " ",
                                               "\n",
                                               ".",
                                               "-",
                                               "\xC3\xA9",
                                               "\xE6\x97\xA5",
                                               "\xF0\x9F\x98\x80",
                                               "$",
                                               "\t"};
    for (int round = 0; round < 1500; ++round) {
        std::vector<std::string> contents(1 + random() % 3);
        for (std::string& content : contents) {
            const std::size_t length = random() % 40;
            for (std::size_t i = 0; i < length; ++i) {
                content += alphabet[random() % alphabet.size()];
            }
        }
        const std::string leading = random() % 3 == 0 ? "a" : "";
        const std::size_t limit = 1 + random() % 12;
        std::vector<Text> texts;
        for (const std::string& content : contents) {
            texts.push_back(text_of(content));
        }
        EXPECT_EQ(find_words(texts, leading, limit), reference_words(contents, leading, limit))
            << "round " << round;
    }
}
