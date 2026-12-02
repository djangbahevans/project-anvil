#pragma once

#include "anvil/core/language_features.hpp"

#include <memory>
#include <vector>

namespace anvil::workbench {

using DocumentSymbolProviders = std::vector<std::shared_ptr<core::DocumentSymbolProvider>>;

// Asks every provider for the symbols of the document and answers once all of them have, as VS
// Code's outline does: the trees of all providers together, their roots sorted by range
// (`OutlineModel.getTopLevelSymbols`). See `ask_providers` for what a failing provider, no provider
// and the handle do.
core::RequestHandle
find_document_symbols(DocumentSymbolProviders providers, const core::VersionedDocument& document,
                      core::RequestCallback<std::vector<core::DocumentSymbol>> done);

// The symbols of the trees as one list in document order, as Go to Symbol lists them
// (`OutlineModel.asListOfDocumentSymbols`): a symbol that has no container name takes the name of
// the symbol it is a child of, and the children are left out of each. They go by where they start,
// and a symbol that holds another and starts where it does comes first.
std::vector<core::DocumentSymbol>
flatten_document_symbols(const std::vector<core::DocumentSymbol>& roots);

} // namespace anvil::workbench
