#pragma once

#include "anvil/core/language_features.hpp"

#include <algorithm>
#include <expected>
#include <functional>
#include <iterator>
#include <memory>
#include <vector>

namespace anvil::workbench {

// Asks every provider the same question and answers once, when the last of them has, with what
// they found together, as VS Code does for the features that use all the providers of a document.
// `ask` sends the question to one provider; `arrange` orders what was found, in place, and may drop
// the repeats. A provider that fails, or ends its request without an answer, adds nothing, and with
// no provider, or none that finds anything, the answer is an empty list.
//
// The handle cancels the requests that are still open and ends the search at once with a cancelled
// error; what the providers answer after that is dropped. It does nothing once the answer has been
// given.
template <class Provider, class Item>
core::RequestHandle ask_providers(
    std::vector<std::shared_ptr<Provider>> providers,
    std::function<core::RequestHandle(Provider&, core::RequestCallback<std::vector<Item>>)> ask,
    std::function<void(std::vector<Item>&)> arrange,
    core::RequestCallback<std::vector<Item>> done) {
    struct Search {
        core::RequestCallback<std::vector<Item>> done;
        std::function<void(std::vector<Item>&)> arrange;
        std::vector<core::RequestHandle> requests;
        std::size_t waiting = 0;
        bool asking = true;
        bool finished = false;
        std::vector<Item> found;

        void finish() {
            finished = true;
            arrange(found);
            requests.clear();
            done(std::move(found));
        }
    };

    auto search = std::make_shared<Search>();
    search->done = std::move(done);
    search->arrange = std::move(arrange);
    search->waiting = providers.size();
    for (const auto& provider : providers) {
        search->requests.push_back(
            ask(*provider, [search](std::expected<std::vector<Item>, core::RequestError> result) {
                if (search->finished) {
                    return;
                }
                if (result) {
                    std::ranges::move(*result, std::back_inserter(search->found));
                }
                // The last answer ends the search, unless the providers are still being asked.
                if (--search->waiting == 0 && !search->asking) {
                    search->finish();
                }
            }));
    }
    search->asking = false;
    if (search->waiting == 0 && !search->finished) {
        search->finish();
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
