#pragma once

#include "anvil/core/language_features.hpp"

#include <memory>
#include <vector>

namespace anvil::workbench {

using DefinitionProviders = std::vector<std::shared_ptr<core::DefinitionProvider>>;

// Asks every provider for the definitions at the position and answers once all of them have, as
// VS Code does for Go to Definition: the places of all providers together, sorted by resource and
// range and without repeats (`ReferencesModel`). See `ask_providers` for what a failing provider,
// no provider and the handle do.
core::RequestHandle find_definitions(DefinitionProviders providers,
                                     const core::DocumentPosition& at,
                                     core::RequestCallback<std::vector<core::LocationLink>> done);

} // namespace anvil::workbench
