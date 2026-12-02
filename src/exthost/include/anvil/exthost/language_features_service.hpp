#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/core/language_selector.hpp"
#include "anvil/core/log.hpp"
#include "anvil/exthost/extension_completion_provider.hpp"
#include "anvil/exthost/extension_definition_provider.hpp"
#include "anvil/exthost/extension_document_symbol_provider.hpp"
#include "anvil/exthost/extension_hover_provider.hpp"
#include "anvil/exthost/request_router.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace anvil::exthost {

enum class LanguageFeature {
    hover,
    definition,
    document_symbols,
    completion,
};

// A provider that an extension registered with `vscode.languages`, as `MainThreadLanguageFeatures`
// receives it. The handle names it in later calls to the extension host.
struct LanguageProviderRegistration {
    int handle = 0;
    LanguageFeature feature = LanguageFeature::hover;
    core::LanguageSelector selector;
    // The name that the document symbols are listed under.
    std::string label;
    // The characters that start a completion, and whether the extension resolves an item that
    // was listed.
    std::vector<std::string> trigger_characters;
    bool resolves = false;
    // What asks the extension host: the hover provider of a hover registration, the definition
    // provider of a definition registration, and the document symbol provider of a document symbol
    // one.
    std::shared_ptr<core::HoverProvider> hover;
    std::shared_ptr<core::DefinitionProvider> definition;
    std::shared_ptr<core::DocumentSymbolProvider> document_symbols;
    // And the completion provider of a completion registration.
    std::shared_ptr<core::CompletionProvider> completion;
};

// The editor side of the registration of language feature providers by extensions: the
// `$register...` calls of hover, definition, document symbol and completion providers, and
// `$unregister`. It keeps the registrations by handle and reports each one. Calling a provider is
// left to the features that use them. The other kinds of provider are accepted and not kept.
//
// Handles come from one counter in the extension host, so `$unregister` is shared by every kind of
// registration: `on_unregister` lets another service, which keeps registrations of its own (such
// as the language configuration), follow it.
//
// The session and the router must outlive the service.
class LanguageFeaturesService {
public:
    struct Observer {
        std::function<void(const LanguageProviderRegistration&)> registered;
        std::function<void(int handle)> unregistered;
    };

    LanguageFeaturesService(Session& session, RequestRouter& router,
                            std::shared_ptr<core::Logger> logger);
    ~LanguageFeaturesService();

    void set_observer(Observer observer) {
        observer_ = std::move(observer);
    }

    // Runs for every `$unregister`, whatever kind of registration the handle names.
    void on_unregister(std::function<void(int handle)> listener) {
        unregister_listeners_.push_back(std::move(listener));
    }

    // The registration with this handle, or nullptr.
    const LanguageProviderRegistration* find(int handle) const;
    // The registrations by handle.
    const std::map<int, LanguageProviderRegistration>& registrations() const {
        return registrations_;
    }

    // Withdraws every registration, as when the extension host stops, and reports each.
    void clear();

private:
    void add(LanguageProviderRegistration registration);
    void remove(int handle);

    std::shared_ptr<ProviderLink> link_;
    std::shared_ptr<core::Logger> logger_;
    Observer observer_;
    std::map<int, LanguageProviderRegistration> registrations_;
    std::vector<std::function<void(int)>> unregister_listeners_;
};

} // namespace anvil::exthost
