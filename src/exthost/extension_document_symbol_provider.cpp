#include "anvil/exthost/extension_document_symbol_provider.hpp"

#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

std::expected<std::vector<core::DocumentSymbol>, std::string> symbols_from(const json& reply) {
    if (!reply.is_array()) {
        return std::unexpected("malformed document symbols");
    }
    std::vector<core::DocumentSymbol> symbols;
    for (const json& entry : reply) {
        auto symbol = document_symbol_from_json(entry);
        if (!symbol) {
            return std::unexpected(symbol.error().message);
        }
        symbols.push_back(std::move(*symbol));
    }
    return symbols;
}

} // namespace

core::RequestHandle ExtensionDocumentSymbolProvider::provide_document_symbols(
    const core::VersionedDocument& document,
    core::RequestCallback<std::vector<core::DocumentSymbol>> done) {
    const json args = json::array({handle_, uri_to_json(document.resource)});
    return call_provider<std::vector<core::DocumentSymbol>>(
        link_, "$provideDocumentSymbols", args.dump(), symbols_from, std::move(done));
}

} // namespace anvil::exthost
