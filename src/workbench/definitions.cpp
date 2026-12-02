#include "anvil/workbench/definitions.hpp"

#include "anvil/workbench/provider_search.hpp"

#include <tuple>

namespace anvil::workbench {
namespace {

using Links = std::vector<core::LocationLink>;

bool same_place(const core::LocationLink& a, const core::LocationLink& b) {
    return a.resource == b.resource && a.range == b.range;
}

bool before(const core::LocationLink& a, const core::LocationLink& b) {
    if (a.resource != b.resource) {
        return a.resource < b.resource;
    }
    return std::tie(a.range.start, a.range.end) < std::tie(b.range.start, b.range.end);
}

} // namespace

core::RequestHandle find_definitions(DefinitionProviders providers,
                                     const core::DocumentPosition& at,
                                     core::RequestCallback<Links> done) {
    return ask_providers<core::DefinitionProvider, core::LocationLink>(
        std::move(providers),
        [at](core::DefinitionProvider& provider, core::RequestCallback<Links> answer) {
            return provider.provide_definition(at, std::move(answer));
        },
        [](Links& links) {
            std::ranges::stable_sort(links, before);
            links.erase(std::ranges::unique(links, same_place).begin(), links.end());
        },
        std::move(done));
}

} // namespace anvil::workbench
