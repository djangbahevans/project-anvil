#include "anvil/exthost/language_features_service.hpp"

#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

// `[handle, selector, ...]` as a registration of `feature`, without what is particular to it.
std::expected<LanguageProviderRegistration, Error> read_registration(LanguageFeature feature,
                                                                     const json& args) {
    if (!args.is_array() || args.size() < 2 || !args[0].is_number_integer()) {
        return std::unexpected(Error{ErrorCode::protocol_error, "malformed registration"});
    }
    auto selector = language_selector_from_json(args[1]);
    if (!selector) {
        return std::unexpected(selector.error());
    }
    LanguageProviderRegistration registration;
    registration.handle = args[0].get<int>();
    registration.feature = feature;
    registration.selector = std::move(*selector);
    return registration;
}

} // namespace

LanguageFeaturesService::LanguageFeaturesService(Session& session, RequestRouter& router,
                                                 std::shared_ptr<core::Logger> logger)
    : link_(std::make_shared<ProviderLink>(session)), logger_(std::move(logger)) {
    const auto serve = [this, &router](const char* method, LanguageFeature feature,
                                       auto&& particulars) {
        router.on(ProxyId::MainThreadLanguageFeatures, method,
                  [this, method, feature,
                   particulars](const Request&, const json& args) -> std::optional<HandlerResult> {
                      auto registration = read_registration(feature, args);
                      if (registration && !particulars(args, *registration)) {
                          registration = std::unexpected(
                              Error{ErrorCode::protocol_error, "malformed registration"});
                      }
                      if (!registration) {
                          logger_->log(core::LogLevel::warning, "extensions",
                                       std::string(method) + ": " + registration.error().message);
                          return Failed{error_json(registration.error().message)};
                      }
                      add(std::move(*registration));
                      return Ok{};
                  });
    };
    serve("$registerHoverProvider", LanguageFeature::hover,
          [this](const json&, LanguageProviderRegistration& registration) {
              registration.hover =
                  std::make_shared<ExtensionHoverProvider>(link_, registration.handle);
              return true;
          });
    serve("$registerDefinitionSupport", LanguageFeature::definition,
          [this](const json&, LanguageProviderRegistration& registration) {
              registration.definition =
                  std::make_shared<ExtensionDefinitionProvider>(link_, registration.handle);
              return true;
          });
    serve("$registerDocumentSymbolProvider", LanguageFeature::document_symbols,
          [this](const json& args, LanguageProviderRegistration& registration) {
              if (args.size() < 3 || !args[2].is_string()) {
                  return false;
              }
              registration.label = args[2].get<std::string>();
              registration.document_symbols =
                  std::make_shared<ExtensionDocumentSymbolProvider>(link_, registration.handle);
              return true;
          });
    serve("$registerCompletionsProvider", LanguageFeature::completion,
          [this](const json& args, LanguageProviderRegistration& registration) {
              if (args.size() < 4 || !args[2].is_array() || !args[3].is_boolean()) {
                  return false;
              }
              for (const json& character : args[2]) {
                  if (!character.is_string()) {
                      return false;
                  }
                  registration.trigger_characters.push_back(character.get<std::string>());
              }
              registration.resolves = args[3].get<bool>();
              registration.completion = std::make_shared<ExtensionCompletionProvider>(
                  link_, registration.handle, registration.trigger_characters);
              return true;
          });
    router.on(ProxyId::MainThreadLanguageFeatures, "$unregister",
              [this](const Request&, const json& args) -> std::optional<HandlerResult> {
                  if (!args.is_array() || args.empty() || !args[0].is_number_integer()) {
                      return Failed{error_json("malformed arguments")};
                  }
                  const int handle = args[0].get<int>();
                  remove(handle);
                  for (const auto& listener : unregister_listeners_) {
                      listener(handle);
                  }
                  return Ok{};
              });
}

LanguageFeaturesService::~LanguageFeaturesService() {
    link_->close();
}

const LanguageProviderRegistration* LanguageFeaturesService::find(int handle) const {
    const auto found = registrations_.find(handle);
    return found == registrations_.end() ? nullptr : &found->second;
}

void LanguageFeaturesService::add(LanguageProviderRegistration registration) {
    remove(registration.handle);
    const auto [placed, inserted] =
        registrations_.insert_or_assign(registration.handle, std::move(registration));
    if (observer_.registered) {
        observer_.registered(placed->second);
    }
}

void LanguageFeaturesService::remove(int handle) {
    if (registrations_.erase(handle) != 0 && observer_.unregistered) {
        observer_.unregistered(handle);
    }
}

void LanguageFeaturesService::clear() {
    std::map<int, LanguageProviderRegistration> withdrawn = std::move(registrations_);
    registrations_.clear();
    if (observer_.unregistered) {
        for (const auto& [handle, registration] : withdrawn) {
            observer_.unregistered(handle);
        }
    }
}

} // namespace anvil::exthost
