#include "anvil/workbench/hovers.hpp"

#include "anvil/workbench/provider_search.hpp"

#include <algorithm>

namespace anvil::workbench {
namespace {

struct Indexed {
    std::size_t index = 0;
    core::Hover hover;
};

using Found = std::vector<Indexed>;

} // namespace

core::RequestHandle find_hovers(HoverProviders providers, const core::DocumentPosition& at,
                                std::function<void(const core::RequestError&)> failed,
                                core::RequestCallback<std::vector<core::Hover>> done) {
    std::vector<const core::HoverProvider*> order;
    for (const auto& provider : providers) {
        order.push_back(provider.get());
    }
    return ask_providers<core::HoverProvider, Indexed>(
        std::move(providers),
        [at, order = std::move(order), failed = std::move(failed)](
            core::HoverProvider& provider, core::RequestCallback<Found> answer) {
            const auto index =
                static_cast<std::size_t>(std::ranges::find(order, &provider) - order.begin());
            return provider.provide_hover(
                at, [index, failed, answer = std::move(answer)](
                        std::expected<core::Hover, core::RequestError> result) {
                    Found found;
                    if (!result) {
                        if (result.error().kind == core::RequestError::Kind::failed && failed) {
                            failed(result.error());
                        }
                    } else if (!result->contents.empty()) {
                        found.push_back({index, std::move(*result)});
                    }
                    answer(std::move(found));
                });
        },
        [](Found& found) {
            std::ranges::stable_sort(
                found, [](const Indexed& a, const Indexed& b) { return a.index < b.index; });
        },
        [done = std::move(done)](std::expected<Found, core::RequestError> result) {
            if (!result) {
                done(std::unexpected(result.error()));
                return;
            }
            std::vector<core::Hover> hovers;
            for (Indexed& entry : *result) {
                hovers.push_back(std::move(entry.hover));
            }
            done(std::move(hovers));
        });
}

} // namespace anvil::workbench
