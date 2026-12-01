#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/provider_link.hpp"

#include <memory>

namespace anvil::exthost {

// A document symbol provider that an extension registered: asks the extension host for the symbols
// of a document with `ExtHostLanguageFeatures.$provideDocumentSymbols`, as a cancellable request.
class ExtensionDocumentSymbolProvider final : public core::DocumentSymbolProvider {
public:
    ExtensionDocumentSymbolProvider(std::shared_ptr<ProviderLink> link, int handle)
        : link_(std::move(link)), handle_(handle) {}

    core::RequestHandle provide_document_symbols(
        const core::VersionedDocument& document,
        core::RequestCallback<std::vector<core::DocumentSymbol>> done) override;

private:
    std::shared_ptr<ProviderLink> link_;
    int handle_;
};

} // namespace anvil::exthost
