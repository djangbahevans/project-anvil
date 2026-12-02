#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/provider_link.hpp"

#include <memory>

namespace anvil::exthost {

// A definition provider that an extension registered: asks the extension host for the definitions
// at a position with `ExtHostLanguageFeatures.$provideDefinition`, as a cancellable request.
class ExtensionDefinitionProvider final : public core::DefinitionProvider {
public:
    ExtensionDefinitionProvider(std::shared_ptr<ProviderLink> link, int handle)
        : link_(std::move(link)), handle_(handle) {}

    core::RequestHandle
    provide_definition(const core::DocumentPosition& at,
                       core::RequestCallback<std::vector<core::LocationLink>> done) override;

private:
    std::shared_ptr<ProviderLink> link_;
    int handle_;
};

} // namespace anvil::exthost
