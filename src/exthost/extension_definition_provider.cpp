#include "anvil/exthost/extension_definition_provider.hpp"

#include "anvil/exthost/request_router.hpp"
#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

// The message of an error that the extension host serialized, or the text as it came.
std::string message_of(const std::string& error) {
    const json parsed = json::parse(error, nullptr, false);
    if (parsed.is_object() && parsed.contains("message") && parsed["message"].is_string()) {
        return parsed["message"].get<std::string>();
    }
    return error;
}

std::expected<std::vector<core::LocationLink>, core::RequestError>
links_from(const CallResult& result) {
    if (!result) {
        if (result.error() == call_cancelled) {
            return std::unexpected(core::RequestError::cancelled());
        }
        return std::unexpected(core::RequestError::failed(message_of(result.error())));
    }
    if (!*result) {
        return std::vector<core::LocationLink>{};
    }
    const json parsed = json::parse(**result, nullptr, false);
    if (parsed.is_null()) {
        return std::vector<core::LocationLink>{};
    }
    if (!parsed.is_array()) {
        return std::unexpected(core::RequestError::failed("malformed definitions"));
    }
    std::vector<core::LocationLink> links;
    for (const json& entry : parsed) {
        auto link = location_link_from_json(entry);
        if (!link) {
            return std::unexpected(core::RequestError::failed(link.error().message));
        }
        links.push_back(std::move(*link));
    }
    return links;
}

} // namespace

core::RequestHandle ExtensionDefinitionProvider::provide_definition(
    const core::DocumentPosition& at, core::RequestCallback<std::vector<core::LocationLink>> done) {
    Session* session = link_->session();
    if (!session) {
        done(std::unexpected(core::RequestError::failed("the extension host is not running")));
        return {};
    }
    const json args =
        json::array({handle_, uri_to_json(at.resource), position_to_json(at.position)});
    const Session::CallId call = session->call_cancellable(
        ProxyId::ExtHostLanguageFeatures, "$provideDefinition", args.dump(),
        [done = std::move(done)](CallResult result) { done(links_from(result)); });
    return core::RequestHandle([link = link_, call] {
        if (Session* session = link->session()) {
            session->cancel(call);
        }
    });
}

} // namespace anvil::exthost
