#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/provider_link.hpp"

#include <memory>
#include <string>
#include <vector>

namespace anvil::exthost {

// A completion provider that an extension registered: asks the extension host for the items at a
// position with `ExtHostLanguageFeatures.$provideCompletionItems`, as a cancellable request. The
// extension host keeps what it gave until `$releaseCompletionItems`, which the list does when
// its last copy is destroyed, and for a reply that arrives after the request was cancelled.
class ExtensionCompletionProvider final : public core::CompletionProvider {
public:
    ExtensionCompletionProvider(std::shared_ptr<ProviderLink> link, int handle,
                                std::vector<std::string> trigger_characters)
        : link_(std::move(link)), handle_(handle),
          trigger_characters_(std::move(trigger_characters)) {}

    const std::vector<std::string>& trigger_characters() const override {
        return trigger_characters_;
    }

    core::RequestHandle
    provide_completion_items(const core::DocumentPosition& at,
                             const core::CompletionContext& context,
                             core::RequestCallback<core::CompletionList> done) override;

private:
    std::shared_ptr<ProviderLink> link_;
    int handle_;
    std::vector<std::string> trigger_characters_;
};

} // namespace anvil::exthost
