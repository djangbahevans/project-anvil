#include "anvil/core/words.hpp"

#include <unordered_set>

namespace anvil::core {
namespace {

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

bool all_of(std::string_view text, bool (*accepts)(char)) {
    if (text.empty()) {
        return false;
    }
    for (const char c : text) {
        if (!accepts(c)) {
            return false;
        }
    }
    return true;
}

// Every non-ASCII character is a word character, so the bytes of a word need no decoding.
bool is_word_byte(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

constexpr std::size_t stop_check_interval = 1024;

} // namespace

bool is_numeric_word(std::string_view word) {
    if (word == "Infinity") {
        return true;
    }
    if (word.size() > 2 && word[0] == '0') {
        const char prefix = word[1];
        const std::string_view digits = word.substr(2);
        if (prefix == 'x' || prefix == 'X') {
            return all_of(digits, [](char c) {
                return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            });
        }
        if (prefix == 'b' || prefix == 'B') {
            return all_of(digits, [](char c) { return c == '0' || c == '1'; });
        }
        if (prefix == 'o' || prefix == 'O') {
            return all_of(digits, [](char c) { return c >= '0' && c <= '7'; });
        }
    }
    const std::size_t exponent = word.find_first_of("eE");
    if (exponent == std::string_view::npos) {
        return all_of(word, is_digit);
    }
    return all_of(word.substr(0, exponent), is_digit) &&
           all_of(word.substr(exponent + 1), is_digit);
}

std::vector<std::string> find_words(std::span<const Text> texts, std::string_view leading_word,
                                    std::size_t limit, std::stop_token stop) {
    std::vector<std::string> words;
    std::unordered_set<std::string> seen;
    std::string word;
    std::size_t since_check = 0;

    // Returns whether the search goes on.
    const auto finish_word = [&] {
        if (word.empty()) {
            return true;
        }
        if (word != leading_word && !is_numeric_word(word) && seen.insert(word).second) {
            words.push_back(word);
        }
        word.clear();
        if (words.size() >= limit) {
            return false;
        }
        return ++since_check % stop_check_interval != 0 || !stop.stop_requested();
    };

    for (const Text& text : texts) {
        std::size_t offset = 0;
        for (std::string_view chunk = text.chunk_at(0); !chunk.empty();
             chunk = text.chunk_at(offset)) {
            if (stop.stop_requested()) {
                return words;
            }
            offset += chunk.size();
            for (const char c : chunk) {
                if (is_word_byte(c)) {
                    word.push_back(c);
                } else if (!finish_word()) {
                    return words;
                }
            }
        }
        if (!finish_word()) {
            return words;
        }
    }
    return words;
}

} // namespace anvil::core
