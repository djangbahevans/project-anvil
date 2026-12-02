#pragma once

#include "anvil/core/language_features.hpp"

#include <functional>
#include <memory>
#include <vector>

namespace anvil::workbench {

// The providers of a document in groups of equal score, the best group first
// (`ProviderRegistry::ordered_groups`).
using CompletionProviderGroups =
    std::vector<std::vector<std::shared_ptr<core::CompletionProvider>>>;

// What one provider gave, and who gave it, so that the provider can be asked again.
struct ProviderCompletions {
    std::shared_ptr<core::CompletionProvider> provider;
    core::CompletionList list;
};

// Asks for completions as VS Code's `provideSuggestionItems` does: the providers of the best group
// are asked together, and the next group only when none of them gave an item. `wanted` says which
// providers are asked at all, such as those that name the character that was typed; an empty one
// wants them all. The answer has the providers that gave items, in the order of the group, with
// their lists, which release what they hold as they are destroyed. A provider that fails gives
// nothing, and with no provider that gives an item the answer is empty.
//
// The handle cancels the requests that are open and ends the search at once with a cancelled
// error; what providers answer after that is dropped. It does nothing once the answer is given.
core::RequestHandle
provide_completions(CompletionProviderGroups groups, const core::DocumentPosition& at,
                    const core::CompletionContext& context,
                    std::function<bool(const core::CompletionProvider&)> wanted,
                    core::RequestCallback<std::vector<ProviderCompletions>> done);

} // namespace anvil::workbench
