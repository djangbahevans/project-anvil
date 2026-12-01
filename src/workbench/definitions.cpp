#include "anvil/workbench/definitions.hpp"

#include <algorithm>
#include <expected>
#include <iterator>
#include <tuple>

namespace anvil::workbench {
namespace {

using Links = std::vector<core::LocationLink>;

struct Search {
    explicit Search(core::RequestCallback<Links> callback) : done(std::move(callback)) {}

    core::RequestCallback<Links> done;
    std::vector<core::RequestHandle> requests;
    std::size_t waiting = 0;
    bool asking = true;
    bool finished = false;
    Links links;
};

bool same_place(const core::LocationLink& a, const core::LocationLink& b) {
    return a.resource == b.resource && a.range == b.range;
}

bool before(const core::LocationLink& a, const core::LocationLink& b) {
    if (a.resource != b.resource) {
        return a.resource < b.resource;
    }
    return std::tie(a.range.start, a.range.end) < std::tie(b.range.start, b.range.end);
}

void finish(Search& search) {
    search.finished = true;
    Links links = std::move(search.links);
    std::ranges::stable_sort(links, before);
    links.erase(std::ranges::unique(links, same_place).begin(), links.end());
    search.requests.clear();
    search.done(std::move(links));
}

} // namespace

core::RequestHandle find_definitions(DefinitionProviders providers,
                                     const core::DocumentPosition& at,
                                     core::RequestCallback<Links> done) {
    auto search = std::make_shared<Search>(std::move(done));
    search->waiting = providers.size();
    for (const auto& provider : providers) {
        search->requests.push_back(provider->provide_definition(
            at, [search](std::expected<Links, core::RequestError> result) {
                if (search->finished) {
                    return;
                }
                if (result) {
                    std::ranges::move(*result, std::back_inserter(search->links));
                }
                // The last answer ends the search, unless the providers are still being asked.
                if (--search->waiting == 0 && !search->asking) {
                    finish(*search);
                }
            }));
    }
    search->asking = false;
    if (search->waiting == 0 && !search->finished) {
        finish(*search);
    }
    return core::RequestHandle([search] {
        if (search->finished) {
            return;
        }
        search->finished = true;
        const std::vector<core::RequestHandle> open = std::move(search->requests);
        for (const core::RequestHandle& request : open) {
            request.cancel();
        }
        search->done(std::unexpected(core::RequestError::cancelled()));
    });
}

} // namespace anvil::workbench
