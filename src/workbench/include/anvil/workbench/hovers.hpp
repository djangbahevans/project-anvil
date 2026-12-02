#pragma once

#include "anvil/core/language_features.hpp"

#include <functional>
#include <memory>
#include <vector>

namespace anvil::workbench {

using HoverProviders = std::vector<std::shared_ptr<core::HoverProvider>>;

// Asks every provider for its hover at the position and answers once all of them have, as VS Code
// does for hovers: the hovers that have contents, in the order of the providers. See
// `ask_providers` for what no provider and the handle do. A provider that fails adds nothing, and
// `failed` is told why; a request that was cancelled is not a failure.
core::RequestHandle find_hovers(HoverProviders providers, const core::DocumentPosition& at,
                                std::function<void(const core::RequestError&)> failed,
                                core::RequestCallback<std::vector<core::Hover>> done);

} // namespace anvil::workbench
