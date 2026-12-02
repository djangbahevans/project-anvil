#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/provider_link.hpp"

#include <memory>

namespace anvil::exthost {

// A hover provider that an extension registered: asks the extension host for the hover at a
// position with `ExtHostLanguageFeatures.$provideHover`, as a cancellable request. The extension
// host keeps each hover it gave until `$releaseHover`, which the hover does when its last copy is
// destroyed, and for a reply that arrives after the request was cancelled.
class ExtensionHoverProvider final : public core::HoverProvider {
public:
    ExtensionHoverProvider(std::shared_ptr<ProviderLink> link, int handle)
        : link_(std::move(link)), handle_(handle) {}

    core::RequestHandle provide_hover(const core::DocumentPosition& at,
                                      core::RequestCallback<core::Hover> done) override;

private:
    std::shared_ptr<ProviderLink> link_;
    int handle_;
};

} // namespace anvil::exthost
