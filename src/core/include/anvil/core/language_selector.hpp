#pragma once

#include "anvil/core/uri.hpp"

#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace anvil::core {

// A glob that is matched against the path relative to `base`, which the path has to be in.
struct RelativePattern {
    std::string base;
    std::string pattern;

    bool operator==(const RelativePattern&) const = default;
};

// One filter of the selector of a provider: the languages, schemes and paths of the documents it
// serves. A property that is not given is empty, and a filter that gives none matches nothing.
struct DocumentFilter {
    // A language id, or `*` for any.
    std::string language = {};
    // A URI scheme, or `*` for any.
    std::string scheme = {};
    // A glob matched against the whole path of the resource (see `glob_match_path`), or a
    // relative pattern.
    std::variant<std::monostate, std::string, RelativePattern> pattern = std::monostate{};
    // Only for notebook cells, which the editor does not have: a filter that names a notebook type
    // matches no document.
    std::string notebook_type = {};
    // The provider replaces every other one for the documents that it serves.
    bool exclusive = false;
    // The provider comes with the editor and is asked after those of extensions of equal score.
    bool builtin = false;

    bool operator==(const DocumentFilter&) const = default;
};

// The filters of a provider, of which the best score counts (VS Code's `LanguageSelector`).
using LanguageSelector = std::vector<DocumentFilter>;

// A document that a selector is scored against.
struct SelectorTarget {
    const Uri& resource;
    std::string_view language_id;
    // False for a document that is not shared with providers, such as one that is too large.
    // Only a document that is shared can be served.
    bool synchronized = true;
};

// How well the selector fits the document, as VS Code's `score` computes it: 0 for no match, 5
// for a `*` match, 10 for an exact one.
int score_selector(const LanguageSelector& selector, const SelectorTarget& target);

// Whether every filter is exclusive, and whether any is built in.
bool is_exclusive(const LanguageSelector& selector);
bool is_builtin(const LanguageSelector& selector);

} // namespace anvil::core
