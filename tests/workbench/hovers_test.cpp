#include "anvil/workbench/hovers.hpp"

#include <gtest/gtest.h>

using namespace anvil;
using core::Hover;
using core::RequestError;
using workbench::HoverProviders;

namespace {

using Result = std::expected<Hover, RequestError>;

Hover hover(std::string text) {
    return {.contents = {std::move(text)}};
}

// A provider that answers when the test says so, or at once when it was given the answer.
class FakeProvider final : public core::HoverProvider {
public:
    explicit FakeProvider(std::optional<Result> immediate = std::nullopt)
        : immediate_(std::move(immediate)) {}

    core::RequestHandle provide_hover(const core::DocumentPosition& at,
                                      core::RequestCallback<Hover> done) override {
        positions.push_back(at);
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

    std::vector<core::DocumentPosition> positions;
    int cancels = 0;

private:
    std::optional<Result> immediate_;
    core::RequestCallback<Hover> pending_;
};

struct Outcome {
    int calls = 0;
    std::vector<std::string> texts;
    std::optional<RequestError> error;
    std::vector<RequestError> failures;
};

core::RequestHandle find(HoverProviders providers, Outcome& outcome) {
    return workbench::find_hovers(
        std::move(providers),
        {.resource = {"file", "", "/a", "", ""}, .version = 4, .position = {1, 2}},
        [&outcome](const RequestError& error) { outcome.failures.push_back(error); },
        [&outcome](std::expected<std::vector<Hover>, RequestError> result) {
            ++outcome.calls;
            if (!result) {
                outcome.error = result.error();
                return;
            }
            for (const Hover& found : *result) {
                outcome.texts.push_back(found.contents.front());
            }
        });
}

} // namespace

TEST(Hovers, EveryProviderIsAskedAtThePosition) {
    auto first = std::make_shared<FakeProvider>(Result(hover("a")));
    auto second = std::make_shared<FakeProvider>(Result(hover("b")));
    Outcome outcome;

    find({first, second}, outcome);

    EXPECT_EQ(first->positions.size(), 1u);
    EXPECT_EQ(first->positions.front().position, (core::Position{1, 2}));
    EXPECT_EQ(first->positions.front().version, 4u);
    EXPECT_EQ(second->positions.size(), 1u);
}

TEST(Hovers, TheHoversComeInTheOrderOfTheProvidersWhateverOrderTheyAnswerIn) {
    auto first = std::make_shared<FakeProvider>();
    auto second = std::make_shared<FakeProvider>();
    auto third = std::make_shared<FakeProvider>();
    Outcome outcome;
    find({first, second, third}, outcome);

    third->answer(hover("c"));
    first->answer(hover("a"));
    EXPECT_EQ(outcome.calls, 0);
    second->answer(hover("b"));

    EXPECT_EQ(outcome.calls, 1);
    EXPECT_EQ(outcome.texts, (std::vector<std::string>{"a", "b", "c"}));
}

TEST(Hovers, AHoverWithoutContentsIsLeftOut) {
    auto empty = std::make_shared<FakeProvider>(Result(Hover{}));
    auto full = std::make_shared<FakeProvider>(Result(hover("a")));
    Outcome outcome;

    find({empty, full}, outcome);

    EXPECT_EQ(outcome.texts, (std::vector<std::string>{"a"}));
}

TEST(Hovers, NoProviderIsNoHovers) {
    Outcome outcome;

    find({}, outcome);

    EXPECT_EQ(outcome.calls, 1);
    EXPECT_FALSE(outcome.error.has_value());
    EXPECT_TRUE(outcome.texts.empty());
}

TEST(Hovers, AProviderThatFailsIsReportedAndLeavesTheOthers) {
    auto broken =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::failed("it broke"))));
    auto fine = std::make_shared<FakeProvider>(Result(hover("a")));
    Outcome outcome;

    find({broken, fine}, outcome);

    EXPECT_EQ(outcome.texts, (std::vector<std::string>{"a"}));
    ASSERT_EQ(outcome.failures.size(), 1u);
    EXPECT_EQ(outcome.failures.front().message, "it broke");
}

TEST(Hovers, AProviderThatWasCancelledIsNotAFailure) {
    auto cancelled =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::cancelled())));
    Outcome outcome;

    find({cancelled}, outcome);

    EXPECT_TRUE(outcome.failures.empty());
    EXPECT_EQ(outcome.calls, 1);
}

TEST(Hovers, CancellingCancelsTheRequestsThatAreOpenAndEndsTheSearchAtOnce) {
    auto first = std::make_shared<FakeProvider>();
    auto second = std::make_shared<FakeProvider>();
    Outcome outcome;
    const core::RequestHandle handle = find({first, second}, outcome);
    first->answer(hover("a"));

    handle.cancel();

    EXPECT_EQ(outcome.calls, 1);
    ASSERT_TRUE(outcome.error.has_value());
    EXPECT_EQ(outcome.error->kind, RequestError::Kind::cancelled);
    EXPECT_EQ(second->cancels, 1);
    EXPECT_TRUE(outcome.failures.empty());
    handle.cancel();
    EXPECT_EQ(outcome.calls, 1);
}
