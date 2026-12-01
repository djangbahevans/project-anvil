#pragma once

#include "anvil/core/language_features.hpp"

#include <memory>
#include <vector>

namespace anvil::workbench {

using DefinitionProviders = std::vector<std::shared_ptr<core::DefinitionProvider>>;

// Asks every provider for the definitions at the position and answers once all of them have, as
// VS Code does for Go to Definition: the places of all providers together, sorted by resource and
// range and without repeats (`ReferencesModel`). A provider that fails, or ends its request
// without an answer, adds nothing. With no provider, or none that finds a place, the answer is an
// empty list.
//
// The handle cancels the requests that are still open and ends this one at once with a cancelled
// error; what the providers answer after that is dropped. It does nothing once the callback has
// run.
core::RequestHandle find_definitions(DefinitionProviders providers,
                                     const core::DocumentPosition& at,
                                     core::RequestCallback<std::vector<core::LocationLink>> done);

} // namespace anvil::workbench
