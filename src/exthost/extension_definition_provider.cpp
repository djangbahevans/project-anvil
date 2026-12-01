#include "anvil/exthost/extension_definition_provider.hpp"

#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

std::expected<std::vector<core::LocationLink>, std::string> links_from(const json& reply) {
    if (!reply.is_array()) {
        return std::unexpected("malformed definitions");
    }
    std::vector<core::LocationLink> links;
    for (const json& entry : reply) {
        auto link = location_link_from_json(entry);
        if (!link) {
            return std::unexpected(link.error().message);
        }
        links.push_back(std::move(*link));
    }
    return links;
}

} // namespace

core::RequestHandle ExtensionDefinitionProvider::provide_definition(
    const core::DocumentPosition& at, core::RequestCallback<std::vector<core::LocationLink>> done) {
    const json args =
        json::array({handle_, uri_to_json(at.resource), position_to_json(at.position)});
    return call_provider<std::vector<core::LocationLink>>(link_, "$provideDefinition", args.dump(),
                                                          links_from, std::move(done));
}

} // namespace anvil::exthost
