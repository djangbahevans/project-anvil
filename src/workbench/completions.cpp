#include "anvil/workbench/completions.hpp"

#include "anvil/workbench/provider_search.hpp"

#include <algorithm>

namespace anvil::workbench {
namespace {

using Gave = std::vector<ProviderCompletions>;

// The groups are asked one after the other, and this is what is shared by the answers to each.
struct Search {
    CompletionProviderGroups groups;
    core::DocumentPosition at;
    core::CompletionContext context;
    std::function<bool(const core::CompletionProvider&)> wanted;
    core::RequestCallback<Gave> done;
    // Where the handle of the group that is open goes, which is the handle that was given to the
    // caller and goes with it. The search does not own the group, or the group and the search would
    // keep each other alive when no provider answers.
    std::weak_ptr<core::RequestHandle> open_group;
    std::size_t next = 0;
    bool finished = false;
    // Set while a group is being asked, so that groups answered at once are asked in a loop and not
    // by recursion.
    bool asking = false;
    bool group_answered = false;
    std::optional<std::expected<Gave, core::RequestError>> group_result;
};

void ask_next(const std::shared_ptr<Search>& search);

void finish(const std::shared_ptr<Search>& search, std::expected<Gave, core::RequestError> result) {
    search->finished = true;
    search->done(std::move(result));
}

void ask_group(const std::shared_ptr<Search>& search,
               std::vector<std::shared_ptr<core::CompletionProvider>> providers) {
    // What the answers wait on keeps none of the providers alive: a provider that holds the
    // callback of a request that was never answered would keep itself alive through it.
    const auto asked = providers;
    std::vector<const core::CompletionProvider*> order;
    for (const auto& provider : providers) {
        order.push_back(provider.get());
    }
    search->group_answered = false;
    search->group_result.reset();
    core::RequestHandle group = ask_providers<core::CompletionProvider, ProviderCompletions>(
        std::move(providers),
        [at = search->at, context = search->context, asked](core::CompletionProvider& provider,
                                                            core::RequestCallback<Gave> answer) {
            const auto self = std::ranges::find_if(
                asked, [&](const auto& candidate) { return candidate.get() == &provider; });
            return provider.provide_completion_items(
                at, context,
                [weak = std::weak_ptr<core::CompletionProvider>(*self), answer = std::move(answer)](
                    std::expected<core::CompletionList, core::RequestError> result) {
                    Gave gave;
                    if (const auto provider = weak.lock();
                        provider && result && !result->items.empty()) {
                        gave.push_back({provider, std::move(*result)});
                    }
                    answer(std::move(gave));
                });
        },
        [order](Gave& gave) {
            const auto position = [&](const ProviderCompletions& entry) {
                return std::ranges::find(order, entry.provider.get()) - order.begin();
            };
            std::ranges::stable_sort(
                gave, [&](const auto& a, const auto& b) { return position(a) < position(b); });
        },
        [search](std::expected<Gave, core::RequestError> result) {
            if (search->finished) {
                return;
            }
            search->group_answered = true;
            search->group_result = std::move(result);
            if (!search->asking) {
                ask_next(search);
            }
        });
    if (const auto slot = search->open_group.lock()) {
        *slot = std::move(group);
    }
}

// Goes on with the groups until one gives items or none is left.
void ask_next(const std::shared_ptr<Search>& search) {
    while (!search->finished) {
        if (search->group_answered) {
            auto result = std::move(*search->group_result);
            search->group_answered = false;
            search->group_result.reset();
            if (!result) {
                finish(search, std::unexpected(result.error()));
                return;
            }
            if (!result->empty()) {
                finish(search, std::move(*result));
                return;
            }
        }
        if (search->next >= search->groups.size()) {
            finish(search, Gave{});
            return;
        }
        std::vector<std::shared_ptr<core::CompletionProvider>> providers;
        const auto group = std::move(search->groups[search->next++]);
        for (const auto& provider : group) {
            if (!search->wanted || search->wanted(*provider)) {
                providers.push_back(provider);
            }
        }
        if (providers.empty()) {
            continue;
        }
        search->asking = true;
        ask_group(search, std::move(providers));
        search->asking = false;
        if (!search->group_answered) {
            return;
        }
    }
}

} // namespace

core::RequestHandle
provide_completions(CompletionProviderGroups groups, const core::DocumentPosition& at,
                    const core::CompletionContext& context,
                    std::function<bool(const core::CompletionProvider&)> wanted,
                    core::RequestCallback<std::vector<ProviderCompletions>> done) {
    auto search = std::make_shared<Search>();
    search->groups = std::move(groups);
    search->at = at;
    search->context = context;
    search->wanted = std::move(wanted);
    search->done = std::move(done);
    const auto slot = std::make_shared<core::RequestHandle>();
    search->open_group = slot;
    ask_next(search);
    return core::RequestHandle([search, slot] {
        if (search->finished) {
            return;
        }
        const core::RequestHandle open = std::move(*slot);
        search->finished = true;
        search->done(std::unexpected(core::RequestError::cancelled()));
        open.cancel();
    });
}

} // namespace anvil::workbench
