#include "anvil/workbench/definitions.hpp"

#include <gtest/gtest.h>

using namespace anvil;
using core::LocationLink;
using core::RequestError;
using workbench::DefinitionProviders;

namespace {

using Links = std::vector<LocationLink>;
using Result = std::expected<Links, RequestError>;

LocationLink link(std::string path, std::size_t line, std::size_t from = 0, std::size_t to = 1) {
    return {.resource = {"file", "", std::move(path), "", ""}, .range = {{line, from}, {line, to}}};
}

// A provider that answers when the test says so, or at once when it was given the answer.
class FakeProvider final : public core::DefinitionProvider {
public:
    explicit FakeProvider(std::optional<Result> immediate = std::nullopt)
        : immediate_(std::move(immediate)) {}

    core::RequestHandle provide_definition(const core::DocumentPosition& at,
                                           core::RequestCallback<Links> done) override {
        positions.push_back(at);
        if (immediate_) {
            done(*immediate_);
            return {};
        }
        pending_ = std::move(done);
        ++open;
        return core::RequestHandle([this] {
            ++cancels;
            if (pending_ && obeys_cancel) {
                --open;
                std::exchange(pending_, nullptr)(std::unexpected(RequestError::cancelled()));
            }
        });
    }

    void answer(Result result) {
        --open;
        std::exchange(pending_, nullptr)(std::move(result));
    }

    std::vector<core::DocumentPosition> positions;
    int open = 0;
    int cancels = 0;
    // A provider that does not is one whose answer is on its way when the request is cancelled.
    bool obeys_cancel = true;

private:
    std::optional<Result> immediate_;
    core::RequestCallback<Links> pending_;
};

struct Outcome {
    int calls = 0;
    std::optional<Result> result;

    core::RequestCallback<Links> callback() {
        return [this](Result r) {
            ++calls;
            result = std::move(r);
        };
    }
};

DefinitionProviders providers(std::initializer_list<std::shared_ptr<FakeProvider>> list) {
    return {list.begin(), list.end()};
}

const core::DocumentPosition at{{"file", "", "/a.ts", "", ""}, 4, {2, 3}};

} // namespace

TEST(FindDefinitions, WithNoProviderTheAnswerIsNoPlaceAtOnce) {
    Outcome outcome;

    workbench::find_definitions({}, at, outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_TRUE(outcome.result->has_value());
    EXPECT_TRUE((*outcome.result)->empty());
}

TEST(FindDefinitions, EveryProviderIsAskedForThePositionAndTheAnswerWaitsForAll) {
    const auto first = std::make_shared<FakeProvider>();
    const auto second = std::make_shared<FakeProvider>();
    Outcome outcome;

    workbench::find_definitions(providers({first, second}), at, outcome.callback());
    ASSERT_EQ(first->positions.size(), 1u);
    EXPECT_EQ(first->positions[0].position, (core::Position{2, 3}));
    EXPECT_EQ(second->positions[0].version, 4u);
    first->answer(Links{link("/x.ts", 1)});
    EXPECT_EQ(outcome.calls, 0);
    second->answer(Links{link("/y.ts", 2)});

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(**outcome.result, (Links{link("/x.ts", 1), link("/y.ts", 2)}));
}

TEST(FindDefinitions,
     PlacesAreSortedByResourceAndRangeAndRepeatsAreDroppedWhateverTheOrderOfAnswers) {
    const auto first = std::make_shared<FakeProvider>();
    const auto second = std::make_shared<FakeProvider>();
    Outcome outcome;

    workbench::find_definitions(providers({first, second}), at, outcome.callback());
    second->answer(Links{link("/b.ts", 9), link("/a.ts", 5, 2, 4), link("/a.ts", 5)});
    first->answer(Links{link("/a.ts", 5), link("/b.ts", 9), link("/a.ts", 1)});

    EXPECT_EQ(**outcome.result, (Links{link("/a.ts", 1), link("/a.ts", 5), link("/a.ts", 5, 2, 4),
                                       link("/b.ts", 9)}));
}

TEST(FindDefinitions, TheFirstOfTwoLinksToOnePlaceIsKept) {
    LocationLink named = link("/a.ts", 1);
    named.selection = core::Range{{1, 0}, {1, 1}};
    const auto only = std::make_shared<FakeProvider>(Result(Links{named, link("/a.ts", 1)}));
    Outcome outcome;

    workbench::find_definitions(providers({only}), at, outcome.callback());

    EXPECT_EQ(**outcome.result, (Links{named}));
}

TEST(FindDefinitions, AProviderThatFailsOrIsCancelledAddsNothing) {
    const auto good = std::make_shared<FakeProvider>(Result(Links{link("/a.ts", 1)}));
    const auto failing =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::failed("no"))));
    const auto cancelled =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::cancelled())));
    Outcome outcome;

    workbench::find_definitions(providers({failing, good, cancelled}), at, outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(**outcome.result, (Links{link("/a.ts", 1)}));
}

TEST(FindDefinitions, WhenEveryProviderFailsThereIsNoPlace) {
    const auto failing =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::failed("no"))));
    Outcome outcome;

    workbench::find_definitions(providers({failing, failing}), at, outcome.callback());

    ASSERT_TRUE(outcome.result->has_value());
    EXPECT_TRUE((*outcome.result)->empty());
}

TEST(FindDefinitions, ProvidersThatAnswerWhileTheyAreAskedGiveOneAnswerWhenTheLastIsAsked) {
    const auto early = std::make_shared<FakeProvider>(Result(Links{link("/a.ts", 1)}));
    const auto late = std::make_shared<FakeProvider>();
    Outcome outcome;

    workbench::find_definitions(providers({early, late}), at, outcome.callback());
    EXPECT_EQ(outcome.calls, 0);
    late->answer(Links{});

    EXPECT_EQ(outcome.calls, 1);
}

TEST(FindDefinitions, CancellingCancelsTheOpenRequestsAndEndsTheSearchAtOnce) {
    const auto first = std::make_shared<FakeProvider>();
    const auto second = std::make_shared<FakeProvider>();
    const auto done = std::make_shared<FakeProvider>(Result(Links{link("/a.ts", 1)}));
    Outcome outcome;
    const core::RequestHandle handle =
        workbench::find_definitions(providers({first, done, second}), at, outcome.callback());
    first->answer(Links{link("/z.ts", 3)});

    handle.cancel();

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_FALSE(outcome.result->has_value());
    EXPECT_EQ(outcome.result->error().kind, RequestError::Kind::cancelled);
    EXPECT_EQ(second->cancels, 1);
    EXPECT_EQ(second->open, 0);
    EXPECT_EQ(done->cancels, 0);

    handle.cancel();
    EXPECT_EQ(outcome.calls, 1);
    EXPECT_EQ(second->cancels, 1);
}

TEST(FindDefinitions, AnAnswerAfterTheCancellationIsDropped) {
    const auto slow = std::make_shared<FakeProvider>();
    slow->obeys_cancel = false;
    Outcome outcome;
    const core::RequestHandle handle =
        workbench::find_definitions(providers({slow}), at, outcome.callback());
    handle.cancel();
    ASSERT_EQ(outcome.calls, 1);

    slow->answer(Links{link("/a.ts", 1)});

    EXPECT_EQ(outcome.calls, 1);
    EXPECT_FALSE(outcome.result->has_value());
}

TEST(FindDefinitions, CancellingAfterTheAnswerDoesNothing) {
    const auto only = std::make_shared<FakeProvider>();
    Outcome outcome;
    const core::RequestHandle handle =
        workbench::find_definitions(providers({only}), at, outcome.callback());
    only->answer(Links{link("/a.ts", 1)});

    handle.cancel();

    EXPECT_EQ(outcome.calls, 1);
    EXPECT_TRUE(outcome.result->has_value());
    EXPECT_EQ(only->cancels, 0);
}
