#pragma once

#include "anvil/core/language_selector.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace anvil::workbench {

// The providers of one language feature (hover, definition, ...) with the selectors that say which
// documents they serve, which tells the providers of a document in the order that VS Code's
// `LanguageFeatureRegistry` does: the best score first; at equal score those of extensions before
// those built in, and the later registration first. A provider whose selector is exclusive
// replaces all the others for the documents that it serves.
//
// Providers are shared, so that one that is withdrawn while a request to it is in flight lives
// until the request is done.
template <class Provider> class ProviderRegistry {
public:
    using Id = std::uint64_t;
    using Providers = std::vector<std::shared_ptr<Provider>>;

    Id add(core::LanguageSelector selector, std::shared_ptr<Provider> provider) {
        const Id id = next_id_++;
        entries_.push_back({id, std::move(selector), std::move(provider), -1});
        return id;
    }

    // Whether the provider was there to remove.
    bool remove(Id id) {
        const auto found = std::ranges::find(entries_, id, &Entry::id);
        if (found == entries_.end()) {
            return false;
        }
        entries_.erase(found);
        return true;
    }

    std::size_t size() const {
        return entries_.size();
    }

    // The providers that serve the document, the best first.
    Providers ordered(const core::SelectorTarget& target) {
        Providers result;
        sort_for(target);
        for (const Entry& entry : entries_) {
            if (entry.score > 0) {
                result.push_back(entry.provider);
            }
        }
        return result;
    }

    // The same, in groups of equal score.
    std::vector<Providers> ordered_groups(const core::SelectorTarget& target) {
        std::vector<Providers> result;
        sort_for(target);
        int group_score = 0;
        for (const Entry& entry : entries_) {
            if (entry.score <= 0) {
                continue;
            }
            if (result.empty() || group_score != entry.score) {
                result.emplace_back();
                group_score = entry.score;
            }
            result.back().push_back(entry.provider);
        }
        return result;
    }

private:
    struct Entry {
        Id id;
        core::LanguageSelector selector;
        std::shared_ptr<Provider> provider;
        int score;
    };

    // Scores the entries for the document and sorts them. The entries stay in this order, which
    // decides between two exclusive ones: the first of them in the order of the last document
    // wins, as it does in VS Code.
    void sort_for(const core::SelectorTarget& target) {
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            Entry& entry = entries_[i];
            entry.score = core::score_selector(entry.selector, target);
            if (core::is_exclusive(entry.selector) && entry.score > 0) {
                for (Entry& other : entries_) {
                    other.score = 0;
                }
                entry.score = exclusive_score;
                break;
            }
        }
        std::ranges::stable_sort(entries_, [](const Entry& a, const Entry& b) {
            if (a.score != b.score) {
                return a.score > b.score;
            }
            const bool a_builtin = core::is_builtin(a.selector);
            if (a_builtin != core::is_builtin(b.selector)) {
                return !a_builtin;
            }
            return a.id > b.id;
        });
    }

    static constexpr int exclusive_score = 1000;

    std::vector<Entry> entries_;
    Id next_id_ = 0;
};

} // namespace anvil::workbench
