#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/session.hpp"

#include <memory>

namespace anvil::exthost {

// The connection that the providers of an extension host call through. A provider outlives the
// host that made it while a request to it is in flight, so the owner of the connection closes it
// before the session goes, and a closed link fails a request and cancels nothing.
class ProviderLink {
public:
    explicit ProviderLink(Session& session) : session_(&session) {}

    Session* session() const {
        return session_;
    }
    void close() {
        session_ = nullptr;
    }

private:
    Session* session_;
};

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
