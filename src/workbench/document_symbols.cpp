#include "anvil/workbench/document_symbols.hpp"

#include "anvil/workbench/provider_search.hpp"

#include <tuple>

namespace anvil::workbench {
namespace {

using Symbols = std::vector<core::DocumentSymbol>;

void flatten_into(Symbols& list, const Symbols& entries, const std::string& parent_name) {
    for (const core::DocumentSymbol& entry : entries) {
        core::DocumentSymbol flat = entry;
        flat.children.clear();
        if (flat.container_name.empty()) {
            flat.container_name = parent_name;
        }
        list.push_back(std::move(flat));
        flatten_into(list, entry.children, entry.name);
    }
}

} // namespace

core::RequestHandle find_document_symbols(DocumentSymbolProviders providers,
                                          const core::VersionedDocument& document,
                                          core::RequestCallback<Symbols> done) {
    return ask_providers<core::DocumentSymbolProvider, core::DocumentSymbol>(
        std::move(providers),
        [document](core::DocumentSymbolProvider& provider, core::RequestCallback<Symbols> answer) {
            return provider.provide_document_symbols(document, std::move(answer));
        },
        [](Symbols& roots) {
            std::ranges::stable_sort(roots, [](const auto& a, const auto& b) {
                return std::tie(a.range.start, a.range.end) < std::tie(b.range.start, b.range.end);
            });
        },
        std::move(done));
}

Symbols flatten_document_symbols(const Symbols& roots) {
    Symbols list;
    flatten_into(list, roots, {});
    std::ranges::stable_sort(list, [](const auto& a, const auto& b) {
        if (a.range.start != b.range.start) {
            return a.range.start < b.range.start;
        }
        return b.range.end < a.range.end;
    });
    return list;
}

} // namespace anvil::workbench
