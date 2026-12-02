#include "anvil/core/suggestion_filter.hpp"

#include "anvil/core/utf.hpp"

#include <algorithm>
#include <numeric>

namespace anvil::core {
namespace {

// Past this many suggestions a plain match replaces the one that tolerates typos, which costs
// several matches for each suggestion.
constexpr std::size_t graceful_limit = 2000;

bool equals_ignore_ascii_case(std::u16string_view a, std::u16string_view b) {
    return a.size() == b.size() && std::ranges::equal(a, b, [](char16_t x, char16_t y) {
               const auto fold = [](char16_t c) {
                   return c >= u'A' && c <= u'Z' ? static_cast<char16_t>(c + 32) : c;
               };
               return fold(x) == fold(y);
           });
}

// What `defaultComparator` of suggest.ts compares. Where snippets go among the others is decided
// when filtering, which orders them whatever their order here.
struct PreparedForOrder {
    std::u16string sort_text_low;
    std::u16string label;
    int kind = 0;
};

int compare_for_order(const PreparedForOrder& a, const PreparedForOrder& b) {
    if (!a.sort_text_low.empty() && !b.sort_text_low.empty()) {
        if (a.sort_text_low < b.sort_text_low) {
            return -1;
        }
        if (a.sort_text_low > b.sort_text_low) {
            return 1;
        }
    }
    if (a.label < b.label) {
        return -1;
    }
    if (a.label > b.label) {
        return 1;
    }
    return a.kind < b.kind ? -1 : (a.kind > b.kind ? 1 : 0);
}

} // namespace

SuggestionModel::SuggestionModel(std::vector<SuggestionItem> items, std::size_t request_cursor,
                                 SuggestionOptions options)
    : items_(std::move(items)), request_cursor_(request_cursor), options_(options) {
    std::vector<PreparedForOrder> for_order(items_.size());
    prepared_.resize(items_.size());
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const SuggestionItem& item = items_[i];
        Prepared& prepared = prepared_[i];
        prepared.item = i;
        prepared.label = to_utf16(item.label);
        prepared.label_low = fold_ascii_case(prepared.label);
        if (item.filter_text) {
            prepared.filter_text = to_utf16(*item.filter_text);
            prepared.filter_text_low = fold_ascii_case(*prepared.filter_text);
        }
        for_order[i].sort_text_low =
            fold_ascii_case(item.sort_text.empty() ? prepared.label : to_utf16(item.sort_text));
        for_order[i].label = prepared.label;
        for_order[i].kind = item.kind;
    }

    std::vector<std::size_t> order(items_.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
        return compare_for_order(for_order[a], for_order[b]) < 0;
    });
    std::vector<Prepared> sorted;
    sorted.reserve(prepared_.size());
    for (const std::size_t i : order) {
        sorted.push_back(std::move(prepared_[i]));
    }
    prepared_ = std::move(sorted);
}

const std::vector<FilteredSuggestion>& SuggestionModel::filter(std::string_view leading_line) {
    std::u16string line = to_utf16(leading_line);
    const auto delta =
        static_cast<std::ptrdiff_t>(line.size()) - static_cast<std::ptrdiff_t>(request_cursor_);
    if (last_line_ && *last_line_ == line && last_delta_ == delta) {
        return result_;
    }
    const bool incremental = last_line_ && last_delta_ < delta;
    last_line_ = line;
    last_delta_ = delta;

    std::vector<Entry> source;
    if (incremental) {
        source = std::move(entries_);
    } else {
        source.resize(prepared_.size());
        for (std::size_t i = 0; i < source.size(); ++i) {
            source[i].prepared = i;
        }
    }

    const bool graceful = options_.filter_graceful && source.size() <= graceful_limit;
    const FuzzyScoreOptions score_options{
        .first_match_can_be_weak = !options_.match_on_word_start_only, .boost_full_match = true};
    const auto score_word = [&](std::u16string_view word, std::u16string_view word_low,
                                std::size_t word_pos, std::u16string_view target,
                                std::u16string_view target_low) {
        return graceful
                   ? fuzzy_score_graceful(word, word_low, word_pos, target, target_low, 0, true,
                                          score_options)
                   : fuzzy_score(word, word_low, word_pos, target, target_low, 0, score_options);
    };

    std::vector<Entry> target;
    target.reserve(source.size());

    std::u16string word;
    std::u16string word_low;
    std::optional<std::size_t> word_from;

    for (std::size_t i = 0; i < source.size(); ++i) {
        const Prepared& prepared = prepared_[source[i].prepared];
        if (prepared.label.empty()) {
            continue;
        }

        // The text matched is what lies between the start of the range and the cursor.
        const std::size_t range_start = items_[prepared.item].range_start;
        if (word_from != range_start) {
            word_from = range_start;
            word = range_start < line.size() ? line.substr(range_start) : std::u16string();
            word_low = fold_ascii_case(word);
        }

        Entry entry;
        entry.prepared = source[i].prepared;
        if (word.empty()) {
            entry.score = default_score();
        } else {
            // Of the text that was there when the suggestions were asked for, leading spaces and
            // tabs are not matched.
            const std::size_t overwrite_before =
                request_cursor_ > range_start ? request_cursor_ - range_start : 0;
            std::size_t word_pos = 0;
            while (word_pos < overwrite_before && word_pos < word.size() &&
                   (word[word_pos] == u' ' || word[word_pos] == u'\t')) {
                ++word_pos;
            }

            if (word_pos >= word.size()) {
                entry.score = default_score();
            } else if (prepared.filter_text) {
                auto match = score_word(word, word_low, word_pos, *prepared.filter_text,
                                        prepared.filter_text_low);
                if (!match) {
                    continue;
                }
                if (equals_ignore_ascii_case(*prepared.filter_text, prepared.label)) {
                    entry.score = *std::move(match);
                } else {
                    entry.score =
                        any_score(word, word_low, word_pos, prepared.label, prepared.label_low, 0);
                    entry.score.score = match->score;
                }
            } else {
                auto match =
                    score_word(word, word_low, word_pos, prepared.label, prepared.label_low);
                if (!match) {
                    continue;
                }
                entry.score = *std::move(match);
            }
        }
        entry.idx = i;
        target.push_back(std::move(entry));
    }

    const auto kind_of = [&](const Entry& entry) {
        return items_[prepared_[entry.prepared].item].kind;
    };
    std::ranges::sort(target, [&](const Entry& a, const Entry& b) {
        if (options_.snippets != SnippetOrder::mixed && kind_of(a) != kind_of(b)) {
            const bool snippets_first = options_.snippets == SnippetOrder::top;
            if (kind_of(a) == snippet_kind) {
                return snippets_first;
            }
            if (kind_of(b) == snippet_kind) {
                return !snippets_first;
            }
        }
        if (a.score.score != b.score.score) {
            return a.score.score > b.score.score;
        }
        return a.idx < b.idx;
    });

    entries_ = std::move(target);
    result_.clear();
    result_.reserve(entries_.size());
    for (const Entry& entry : entries_) {
        result_.push_back({.item = prepared_[entry.prepared].item, .score = entry.score});
    }
    return result_;
}

std::size_t SuggestionModel::preselected() const {
    if (result_.empty()) {
        return 0;
    }
    const int top = result_.front().score.score;
    for (std::size_t i = 0; i < result_.size() && result_[i].score.score == top; ++i) {
        if (items_[result_[i].item].preselect) {
            return i;
        }
    }
    return 0;
}

std::vector<FilteredSuggestion> filter_suggestions(std::vector<SuggestionItem> items,
                                                   std::size_t request_cursor,
                                                   std::string_view leading_line,
                                                   const SuggestionOptions& options) {
    SuggestionModel model(std::move(items), request_cursor, options);
    return model.filter(leading_line);
}

} // namespace anvil::core
