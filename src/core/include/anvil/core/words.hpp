#pragma once

#include "anvil/core/text.hpp"

#include <cstddef>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// The most words that the words of a list of suggestions are taken from texts for.
inline constexpr std::size_t max_suggested_words = 10'000;

// Whether JavaScript's `Number` reads `word` as a number: decimal digits with an exponent
// (`42`, `1e5`), the prefixed `0x1F`, `0b101` and `0o17`, and `Infinity`. VS Code leaves such words
// out of the words that it suggests.
bool is_numeric_word(std::string_view word);

// The distinct words of `texts`, in the order in which they first occur, the texts one after the
// other. A word is a run of word characters (see classify), without `leading_word` and the words
// that are numbers. Stops at `limit` words, and when `stop` is requested, which returns the words
// found so far. Only reads the texts, and so can run on a thread of its own on copies of them.
std::vector<std::string> find_words(std::span<const Text> texts, std::string_view leading_word,
                                    std::size_t limit = max_suggested_words,
                                    std::stop_token stop = {});

} // namespace anvil::core
