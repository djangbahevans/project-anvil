#include "anvil/workbench/completions.hpp"

#include <gtest/gtest.h>

using namespace anvil;
using core::CompletionContext;
using core::CompletionItem;
using core::CompletionList;
using core::RequestError;
using workbench::CompletionProviderGroups;
using workbench::ProviderCompletions;

namespace {

using Result = std::expected<CompletionList, RequestError>;
using Gave = std::vector<ProviderCompletions>;
using GaveResult = std::expected<Gave, RequestError>;

CompletionList list_of(std::vector<std::string> labels, bool incomplete = false) {
    CompletionList list;
    for (std::string& label : labels) {
        list.items.push_back({.label = std::move(label)});
    }
    list.incomplete = incomplete;
    return list;
}

// A provider that answers when the test says so, or at once when it was given the answer.
class FakeProvider final : public core::CompletionProvider {
public:
    explicit FakeProvider(std::vector<std::string> triggers = {},
                          std::optional<Result> immediate = std::nullopt)
        : triggers_(std::move(triggers)), immediate_(std::move(immediate)) {}
    // An answer that never came holds the search, which holds the provider.
    ~FakeProvider() override {
        pending_ = nullptr;
    }

    const std::vector<std::string>& trigger_characters() const override {
        return triggers_;
    }

    core::RequestHandle
    provide_completion_items(const core::DocumentPosition& at, const CompletionContext& context,
                             core::RequestCallback<CompletionList> done) override {
        asked.push_back({at, context});
        if (immediate_) {
            done(*immediate_);
            return {};
        }
        pending_ = std::move(done);
        return core::RequestHandle([this] {
            ++cancels;
            if (pending_) {
                std::exchange(pending_, nullptr)(std::unexpected(RequestError::cancelled()));
            }
        });
    }

    void answer(Result result) {
        std::exchange(pending_, nullptr)(std::move(result));
    }

    std::vector<std::pair<core::DocumentPosition, CompletionContext>> asked;
    int cancels = 0;

private:
    std::vector<std::string> triggers_;
    std::optional<Result> immediate_;
    core::RequestCallback<CompletionList> pending_;
};

using Provider = std::shared_ptr<FakeProvider>;

Provider waiting(std::vector<std::string> triggers = {}) {
    return std::make_shared<FakeProvider>(std::move(triggers));
}
Provider answering(Result result) {
    return std::make_shared<FakeProvider>(std::vector<std::string>{}, std::move(result));
}

CompletionProviderGroups groups_of(std::vector<std::vector<Provider>> groups) {
    CompletionProviderGroups result;
    for (auto& group : groups) {
        result.emplace_back(group.begin(), group.end());
    }
    return result;
}

struct Outcome {
    int calls = 0;
    std::optional<GaveResult> result;

    core::RequestCallback<Gave> callback() {
        return [this](GaveResult r) {
            ++calls;
            result = std::move(r);
        };
    }
    std::vector<std::vector<std::string>> labels() const {
        std::vector<std::vector<std::string>> all;
        for (const ProviderCompletions& entry : **result) {
            std::vector<std::string> labels;
            for (const CompletionItem& item : entry.list.items) {
                labels.push_back(item.label);
            }
            all.push_back(std::move(labels));
        }
        return all;
    }
};

using Labels = std::vector<std::vector<std::string>>;

} // namespace

TEST(ProvideCompletions, AsksTheProvidersOfTheBestGroupTogetherWithThePositionAndTheContext) {
    const auto a = waiting();
    const auto b = waiting();
    Outcome outcome;

    workbench::provide_completions(
        groups_of({{a, b}}), {.resource = core::Uri::file("/f"), .version = 4, .position = {1, 2}},
        {.trigger = CompletionContext::Trigger::trigger_character, .trigger_character = "."}, {},
        outcome.callback());

    ASSERT_EQ(a->asked.size(), 1u);
    ASSERT_EQ(b->asked.size(), 1u);
    EXPECT_EQ(a->asked[0].first.version, 4u);
    EXPECT_EQ(a->asked[0].first.position, (core::Position{1, 2}));
    EXPECT_EQ(a->asked[0].second.trigger_character, ".");
    EXPECT_EQ(outcome.calls, 0);
}

TEST(ProvideCompletions, AnswersOnceWhenAllOfTheGroupHaveInTheOrderOfTheGroup) {
    const auto a = waiting();
    const auto b = waiting();
    Outcome outcome;
    workbench::provide_completions(groups_of({{a, b}}), {}, {}, {}, outcome.callback());

    b->answer(list_of({"from b"}));
    EXPECT_EQ(outcome.calls, 0);
    a->answer(list_of({"from a"}));

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(outcome.labels(), (Labels{{"from a"}, {"from b"}}));
    EXPECT_EQ((**outcome.result)[0].provider, a);
}

TEST(ProvideCompletions, TheNextGroupIsAskedOnlyWhenTheGroupGaveNoItem) {
    const auto first = answering(list_of({}));
    const auto failing = answering(std::unexpected(RequestError::failed("broke")));
    const auto second = waiting();
    const auto third = waiting();
    Outcome outcome;

    workbench::provide_completions(groups_of({{first, failing}, {second}, {third}}), {}, {}, {},
                                   outcome.callback());

    EXPECT_EQ(second->asked.size(), 1u);
    EXPECT_TRUE(third->asked.empty());
    second->answer(list_of({"two"}));
    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(outcome.labels(), (Labels{{"two"}}));
    EXPECT_TRUE(third->asked.empty());
}

TEST(ProvideCompletions, ABetterGroupThatGivesItemsKeepsTheWorseOnesFromBeingAsked) {
    const auto better = answering(list_of({"one"}));
    const auto worse = waiting();
    Outcome outcome;

    workbench::provide_completions(groups_of({{better}, {worse}}), {}, {}, {}, outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(outcome.labels(), (Labels{{"one"}}));
    EXPECT_TRUE(worse->asked.empty());
}

TEST(ProvideCompletions, ListsWithoutItemsAreLeftOutOfTheAnswer) {
    const auto empty = answering(list_of({}));
    const auto some = answering(list_of({"x"}, true));
    Outcome outcome;

    workbench::provide_completions(groups_of({{empty, some}}), {}, {}, {}, outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_EQ((**outcome.result).size(), 1u);
    EXPECT_EQ((**outcome.result)[0].provider, some);
    EXPECT_TRUE((**outcome.result)[0].list.incomplete);
}

TEST(ProvideCompletions, NothingFoundIsAnEmptyAnswer) {
    Outcome none;
    workbench::provide_completions({}, {}, {}, {}, none.callback());
    EXPECT_EQ(none.calls, 1);
    EXPECT_TRUE(none.result->has_value());
    EXPECT_TRUE((*none.result)->empty());

    Outcome failed;
    workbench::provide_completions(
        groups_of({{answering(std::unexpected(RequestError::failed("x")))}}), {}, {}, {},
        failed.callback());
    EXPECT_EQ(failed.calls, 1);
    EXPECT_TRUE((*failed.result)->empty());
}

TEST(ProvideCompletions, OnlyTheProvidersThatAreWantedAreAskedAndAGroupWithNoneIsPassedOver) {
    const auto dotted = waiting({"."});
    const auto other = waiting({":"});
    const auto lower = waiting({"."});
    Outcome outcome;

    workbench::provide_completions(
        groups_of({{other}, {dotted, other}, {lower}}), {}, {},
        [](const core::CompletionProvider& provider) {
            return provider.trigger_characters() == std::vector<std::string>{"."};
        },
        outcome.callback());

    EXPECT_TRUE(other->asked.empty());
    EXPECT_EQ(dotted->asked.size(), 1u);
    EXPECT_TRUE(lower->asked.empty());
    dotted->answer(list_of({"d"}));
    EXPECT_EQ(outcome.labels(), (Labels{{"d"}}));
}

TEST(ProvideCompletions, CancellingCancelsTheOpenRequestsAndEndsTheSearchAtOnce) {
    const auto a = waiting();
    const auto b = waiting();
    const auto later = waiting();
    Outcome outcome;
    const core::RequestHandle handle = workbench::provide_completions(
        groups_of({{a, b}, {later}}), {}, {}, {}, outcome.callback());
    a->answer(list_of({}));

    handle.cancel();

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_FALSE(outcome.result->has_value());
    EXPECT_EQ(outcome.result->error().kind, RequestError::Kind::cancelled);
    EXPECT_EQ(b->cancels, 1);
    EXPECT_TRUE(later->asked.empty());
    handle.cancel();
    EXPECT_EQ(outcome.calls, 1);
}

TEST(ProvideCompletions, CancellingBetweenGroupsCancelsTheGroupThatIsOpen) {
    const auto first = answering(list_of({}));
    const auto second = waiting();
    Outcome outcome;
    const core::RequestHandle handle = workbench::provide_completions(
        groups_of({{first}, {second}}), {}, {}, {}, outcome.callback());

    handle.cancel();

    EXPECT_EQ(second->cancels, 1);
    EXPECT_EQ(outcome.calls, 1);
}

TEST(ProvideCompletions, CancellingAfterTheAnswerDoesNothing) {
    const auto a = answering(list_of({"x"}));
    Outcome outcome;
    const core::RequestHandle handle =
        workbench::provide_completions(groups_of({{a}}), {}, {}, {}, outcome.callback());

    handle.cancel();

    EXPECT_EQ(outcome.calls, 1);
    EXPECT_TRUE(outcome.result->has_value());
}

TEST(ProvideCompletions, AListWithNoItemIsReleasedAtOnceAndOneThatIsKeptWhenTheAnswerIsGone) {
    const auto lease = std::make_shared<int>(0);
    const auto empty = waiting();
    const auto some = waiting();
    Outcome outcome;
    workbench::provide_completions(groups_of({{empty, some}}), {}, {}, {}, outcome.callback());
    CompletionList nothing = list_of({});
    nothing.lease = lease;
    empty->answer(std::move(nothing));
    EXPECT_EQ(lease.use_count(), 1) << "nobody holds the list that gave nothing";

    CompletionList items = list_of({"x"});
    items.lease = lease;
    some->answer(std::move(items));
    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(lease.use_count(), 2) << "the answer holds the list";

    outcome.result.reset();
    EXPECT_EQ(lease.use_count(), 1);
}
