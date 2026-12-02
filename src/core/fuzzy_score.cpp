#include "anvil/core/fuzzy_score.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace anvil::core {
namespace {

constexpr int max_length = 128;
constexpr int no_score = std::numeric_limits<int>::min();

enum Arrow : unsigned char { diag = 1, left = 2, left_left = 3 };

// The dynamic programming tables are large and a match fills only the part it needs, so they are
// reused between calls without being cleared: a cell is read only after the match has written it.
struct Tables {
    std::array<int, 2 * max_length + 1> min_word_match_pos{};
    std::array<int, 2 * max_length + 1> max_word_match_pos{};
    std::array<std::array<int, max_length + 1>, max_length + 1> diag_length{};
    std::array<std::array<int, max_length + 1>, max_length + 1> table{};
    std::array<std::array<unsigned char, max_length + 1>, max_length + 1> arrows{};
};

Tables& tables() {
    thread_local Tables instance;
    return instance;
}

char16_t fold(char16_t c) {
    return c >= u'A' && c <= u'Z' ? static_cast<char16_t>(c + 32) : c;
}

// JavaScript's `word[pos] !== wordLow[pos]`, which is false outside the word.
bool is_upper_case_at(int pos, std::u16string_view word, std::u16string_view word_low) {
    if (pos < 0 || static_cast<std::size_t>(pos) >= word.size() ||
        static_cast<std::size_t>(pos) >= word_low.size()) {
        return false;
    }
    return word[static_cast<std::size_t>(pos)] != word_low[static_cast<std::size_t>(pos)];
}

// `strings.isEmojiImprecise`.
bool is_emoji_imprecise(char32_t x) {
    return (x >= 0x1F1E6 && x <= 0x1F1FF) || x == 8986 || x == 8987 || x == 9200 || x == 9203 ||
           (x >= 9728 && x <= 10175) || x == 11088 || x == 11093 || (x >= 127744 && x <= 128591) ||
           (x >= 128640 && x <= 128764) || (x >= 128992 && x <= 129008) ||
           (x >= 129280 && x <= 129535) || (x >= 129648 && x <= 129782);
}

// JavaScript's `codePointAt`: a lone surrogate reads as itself.
char32_t code_point_at(std::u16string_view value, std::size_t index) {
    const char16_t first = value[index];
    if (first >= 0xD800 && first <= 0xDBFF && index + 1 < value.size()) {
        const char16_t second = value[index + 1];
        if (second >= 0xDC00 && second <= 0xDFFF) {
            return 0x10000 + ((static_cast<char32_t>(first) - 0xD800) << 10) +
                   (static_cast<char32_t>(second) - 0xDC00);
        }
    }
    return first;
}

bool is_separator_at(std::u16string_view value, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= value.size()) {
        return false;
    }
    const char32_t code = code_point_at(value, static_cast<std::size_t>(index));
    switch (code) {
    case u'_':
    case u'-':
    case u'.':
    case u' ':
    case u'/':
    case u'\\':
    case u'\'':
    case u'"':
    case u':':
    case u'$':
    case u'<':
    case u'>':
    case u'(':
    case u')':
    case u'[':
    case u']':
    case u'{':
    case u'}':
        return true;
    default:
        return is_emoji_imprecise(code);
    }
}

bool is_whitespace_at(std::u16string_view value, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= value.size()) {
        return false;
    }
    const char16_t code = value[static_cast<std::size_t>(index)];
    return code == u' ' || code == u'\t';
}

// Whether the pattern, from `pattern_pos`, occurs in order in the word, from `word_pos`. Records
// where each pattern character was found first.
bool is_pattern_in_word(std::u16string_view pattern_low, int pattern_pos, int pattern_len,
                        std::u16string_view word_low, int word_pos, int word_len, Tables& state) {
    while (pattern_pos < pattern_len && word_pos < word_len) {
        if (pattern_low[static_cast<std::size_t>(pattern_pos)] ==
            word_low[static_cast<std::size_t>(word_pos)]) {
            state.min_word_match_pos[static_cast<std::size_t>(pattern_pos)] = word_pos;
            pattern_pos += 1;
        }
        word_pos += 1;
    }
    return pattern_pos == pattern_len;
}

void fill_in_max_word_match_pos(int pattern_len, int word_len, int pattern_start, int word_start,
                                std::u16string_view pattern_low, std::u16string_view word_low,
                                Tables& state) {
    int pattern_pos = pattern_len - 1;
    int word_pos = word_len - 1;
    while (pattern_pos >= pattern_start && word_pos >= word_start) {
        if (pattern_low[static_cast<std::size_t>(pattern_pos)] ==
            word_low[static_cast<std::size_t>(word_pos)]) {
            state.max_word_match_pos[static_cast<std::size_t>(pattern_pos)] = word_pos;
            pattern_pos--;
        }
        word_pos--;
    }
}

int do_score(std::u16string_view pattern, std::u16string_view pattern_low, int pattern_pos,
             int pattern_start, std::u16string_view word, std::u16string_view word_low,
             int word_pos, int word_len, int word_start, bool new_match_start,
             bool& first_match_strong) {
    const auto p = static_cast<std::size_t>(pattern_pos);
    const auto w = static_cast<std::size_t>(word_pos);
    if (pattern_low[p] != word_low[w]) {
        return no_score;
    }

    int score = 1;
    bool is_gap_location = false;
    if (word_pos == pattern_pos - pattern_start) {
        score = pattern[p] == word[w] ? 7 : 5;
    } else if (is_upper_case_at(word_pos, word, word_low) &&
               (word_pos == 0 || !is_upper_case_at(word_pos - 1, word, word_low))) {
        score = pattern[p] == word[w] ? 7 : 5;
        is_gap_location = true;
    } else if (is_separator_at(word_low, word_pos) &&
               (word_pos == 0 || !is_separator_at(word_low, word_pos - 1))) {
        score = 5;
    } else if (is_separator_at(word_low, word_pos - 1) ||
               is_whitespace_at(word_low, word_pos - 1)) {
        score = 5;
        is_gap_location = true;
    }

    if (score > 1 && pattern_pos == pattern_start) {
        first_match_strong = true;
    }

    if (!is_gap_location) {
        is_gap_location = is_upper_case_at(word_pos, word, word_low) ||
                          is_separator_at(word_low, word_pos - 1) ||
                          is_whitespace_at(word_low, word_pos - 1);
    }

    if (pattern_pos == pattern_start) {
        if (word_pos > word_start) {
            score -= is_gap_location ? 3 : 5;
        }
    } else if (new_match_start) {
        score += is_gap_location ? 2 : 0;
    } else {
        score += is_gap_location ? 0 : 1;
    }

    if (word_pos + 1 == word_len) {
        score -= is_gap_location ? 3 : 5;
    }
    return score;
}

// The pattern with the characters at `pattern_pos` and the next swapped, unless they are the same
// or there is no next.
std::optional<std::u16string> next_typo_permutation(std::u16string_view pattern,
                                                    std::size_t pattern_pos) {
    if (pattern_pos + 1 >= pattern.size() || pattern[pattern_pos] == pattern[pattern_pos + 1]) {
        return std::nullopt;
    }
    std::u16string swapped(pattern);
    std::swap(swapped[pattern_pos], swapped[pattern_pos + 1]);
    return swapped;
}

} // namespace

FuzzyScore default_score() {
    return {.score = -100, .word_start = 0, .positions = {}};
}

std::u16string fold_ascii_case(std::u16string_view text) {
    std::u16string out(text);
    std::ranges::transform(out, out.begin(), fold);
    return out;
}

std::optional<FuzzyScore> fuzzy_score(std::u16string_view pattern, std::u16string_view pattern_low,
                                      std::size_t pattern_start_in, std::u16string_view word,
                                      std::u16string_view word_low, std::size_t word_start_in,
                                      const FuzzyScoreOptions& options) {
    const int pattern_len = static_cast<int>(std::min<std::size_t>(pattern.size(), max_length));
    const int word_len = static_cast<int>(std::min<std::size_t>(word.size(), max_length));
    if (pattern_start_in >= static_cast<std::size_t>(pattern_len) ||
        word_start_in >= static_cast<std::size_t>(word_len)) {
        return std::nullopt;
    }
    const int pattern_start = static_cast<int>(pattern_start_in);
    const int word_start = static_cast<int>(word_start_in);
    if (pattern_len - pattern_start > word_len - word_start) {
        return std::nullopt;
    }

    Tables& state = tables();
    if (!is_pattern_in_word(pattern_low, pattern_start, pattern_len, word_low, word_start, word_len,
                            state)) {
        return std::nullopt;
    }
    fill_in_max_word_match_pos(pattern_len, word_len, pattern_start, word_start, pattern_low,
                               word_low, state);

    int row = 1;
    int column = 1;
    bool has_strong_first_match = false;

    auto& table = state.table;
    auto& arrows = state.arrows;
    auto& diag_length = state.diag_length;

    for (row = 1; pattern_start + row - 1 < pattern_len; row++) {
        const int pattern_pos = pattern_start + row - 1;
        const int min_word_match_pos =
            state.min_word_match_pos[static_cast<std::size_t>(pattern_pos)];
        const int max_word_match_pos =
            state.max_word_match_pos[static_cast<std::size_t>(pattern_pos)];
        const int next_max_word_match_pos =
            pattern_pos + 1 < pattern_len
                ? state.max_word_match_pos[static_cast<std::size_t>(pattern_pos + 1)]
                : word_len;
        const auto r = static_cast<std::size_t>(row);

        column = min_word_match_pos - word_start + 1;
        for (int word_pos = min_word_match_pos; word_pos < next_max_word_match_pos;
             column++, word_pos++) {
            const auto c = static_cast<std::size_t>(column);
            int score = no_score;
            bool can_come_diag = false;

            if (word_pos <= max_word_match_pos) {
                score = do_score(pattern, pattern_low, pattern_pos, pattern_start, word, word_low,
                                 word_pos, word_len, word_start, diag_length[r - 1][c - 1] == 0,
                                 has_strong_first_match);
            }

            int diag_score = 0;
            if (score != no_score) {
                can_come_diag = true;
                diag_score = score + table[r - 1][c - 1];
            }

            const bool can_come_left = word_pos > min_word_match_pos;
            const int left_score =
                can_come_left ? table[r][c - 1] + (diag_length[r][c - 1] > 0 ? -5 : 0) : 0;

            const bool can_come_left_left =
                word_pos > min_word_match_pos + 1 && diag_length[r][c - 1] > 0;
            const int left_left_score =
                can_come_left_left ? table[r][c - 2] + (diag_length[r][c - 2] > 0 ? -5 : 0) : 0;

            if (can_come_left_left && (!can_come_left || left_left_score >= left_score) &&
                (!can_come_diag || left_left_score >= diag_score)) {
                table[r][c] = left_left_score;
                arrows[r][c] = left_left;
                diag_length[r][c] = 0;
            } else if (can_come_left && (!can_come_diag || left_score >= diag_score)) {
                table[r][c] = left_score;
                arrows[r][c] = left;
                diag_length[r][c] = 0;
            } else {
                table[r][c] = diag_score;
                arrows[r][c] = diag;
                diag_length[r][c] = diag_length[r - 1][c - 1] + 1;
            }
        }
    }

    if (!has_strong_first_match && !options.first_match_can_be_weak) {
        return std::nullopt;
    }

    row--;
    column--;

    FuzzyScore result;
    result.score = table[static_cast<std::size_t>(row)][static_cast<std::size_t>(column)];
    result.word_start = word_start_in;
    std::vector<std::size_t> descending;

    int backwards_diag_length = 0;
    int max_match_column = 0;

    while (row >= 1) {
        const auto r = static_cast<std::size_t>(row);
        int diag_column = column;
        do {
            const unsigned char arrow = arrows[r][static_cast<std::size_t>(diag_column)];
            if (arrow == left_left) {
                diag_column -= 2;
            } else if (arrow == left) {
                diag_column -= 1;
            } else {
                break;
            }
        } while (diag_column >= 1);

        if (backwards_diag_length > 1 &&
            pattern_low[static_cast<std::size_t>(pattern_start + row - 1)] ==
                word_low[static_cast<std::size_t>(word_start + column - 1)] &&
            !is_upper_case_at(diag_column + word_start - 1, word, word_low) &&
            backwards_diag_length + 1 > diag_length[r][static_cast<std::size_t>(diag_column)]) {
            diag_column = column;
        }

        if (diag_column == column) {
            backwards_diag_length++;
        } else {
            backwards_diag_length = 1;
        }

        if (max_match_column == 0) {
            max_match_column = diag_column;
        }

        row--;
        column = diag_column - 1;
        descending.push_back(static_cast<std::size_t>(column) + word_start_in);
    }

    if (word_len - word_start == pattern_len && options.boost_full_match) {
        result.score += 2;
    }

    result.score -= max_match_column - pattern_len;
    result.positions.assign(descending.rbegin(), descending.rend());
    return result;
}

std::optional<FuzzyScore> fuzzy_score_graceful(std::u16string_view pattern,
                                               std::u16string_view pattern_low,
                                               std::size_t pattern_start, std::u16string_view word,
                                               std::u16string_view word_low, std::size_t word_start,
                                               bool aggressive, const FuzzyScoreOptions& options) {
    std::optional<FuzzyScore> top =
        fuzzy_score(pattern, pattern_low, pattern_start, word, word_low, word_start, options);
    if (top && !aggressive) {
        return top;
    }

    if (pattern.size() >= 3) {
        const std::size_t tries = std::min<std::size_t>(7, pattern.size() - 1);
        for (std::size_t moving = pattern_start + 1; moving < tries; ++moving) {
            const auto permuted = next_typo_permutation(pattern, moving);
            if (!permuted) {
                continue;
            }
            auto candidate = fuzzy_score(*permuted, fold_ascii_case(*permuted), pattern_start, word,
                                         word_low, word_start, options);
            if (candidate) {
                candidate->score -= 3;
                if (!top || candidate->score > top->score) {
                    top = std::move(candidate);
                }
            }
        }
    }
    return top;
}

FuzzyScore any_score(std::u16string_view pattern, std::u16string_view pattern_low,
                     std::size_t pattern_start, std::u16string_view word,
                     std::u16string_view word_low, std::size_t word_start) {
    const std::size_t max = std::min<std::size_t>(13, pattern.size());
    for (; pattern_start < max; ++pattern_start) {
        auto result = fuzzy_score(pattern, pattern_low, pattern_start, word, word_low, word_start,
                                  {.first_match_can_be_weak = true, .boost_full_match = true});
        if (result) {
            return *std::move(result);
        }
    }
    return {.score = 0, .word_start = word_start, .positions = {}};
}

} // namespace anvil::core
