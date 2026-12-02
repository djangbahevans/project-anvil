#include "anvil/workbench/document_symbols.hpp"

#include <gtest/gtest.h>

using namespace anvil;
using core::DocumentSymbol;
using core::RequestError;
using core::SymbolKind;
using workbench::DocumentSymbolProviders;

namespace {

using Symbols = std::vector<DocumentSymbol>;
using Result = std::expected<Symbols, RequestError>;

DocumentSymbol symbol(std::string name, std::size_t from, std::size_t to, Symbols children = {},
                      SymbolKind kind = SymbolKind::function) {
    return {.name = std::move(name),
            .kind = kind,
            .range = {{from, 0}, {to, 1}},
            .selection_range = {{from, 2}, {from, 5}},
            .children = std::move(children)};
}

std::vector<std::string> names(const Symbols& symbols) {
    std::vector<std::string> result;
    for (const DocumentSymbol& item : symbols) {
        result.push_back(item.name);
    }
    return result;
}

using Names = std::vector<std::string>;

// A provider that answers when the test says so, or at once when it was given the answer.
class FakeProvider final : public core::DocumentSymbolProvider {
public:
    explicit FakeProvider(std::optional<Result> immediate = std::nullopt)
        : immediate_(std::move(immediate)) {}

    core::RequestHandle provide_document_symbols(const core::VersionedDocument& document,
                                                 core::RequestCallback<Symbols> done) override {
        asked.push_back(document);
        if (immediate_) {
            done(*immediate_);
            return {};
        }
        pending_ = std::move(done);
        return core::RequestHandle([this] {
            ++cancels;
            if (pending_ && obeys_cancel) {
                std::exchange(pending_, nullptr)(std::unexpected(RequestError::cancelled()));
            }
        });
    }

    void answer(Result result) {
        std::exchange(pending_, nullptr)(std::move(result));
    }

    std::vector<core::VersionedDocument> asked;
    int cancels = 0;
    bool obeys_cancel = true;

private:
    std::optional<Result> immediate_;
    core::RequestCallback<Symbols> pending_;
};

struct Outcome {
    int calls = 0;
    std::optional<Result> result;

    core::RequestCallback<Symbols> callback() {
        return [this](Result r) {
            ++calls;
            result = std::move(r);
        };
    }
};

DocumentSymbolProviders providers(std::initializer_list<std::shared_ptr<FakeProvider>> list) {
    return {list.begin(), list.end()};
}

const core::VersionedDocument document{{"file", "", "/a.ts", "", ""}, 4};

} // namespace

TEST(FindDocumentSymbols, WithNoProviderTheAnswerIsNoSymbolAtOnce) {
    Outcome outcome;

    workbench::find_document_symbols({}, document, outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_TRUE(outcome.result->has_value());
    EXPECT_TRUE((*outcome.result)->empty());
}

TEST(FindDocumentSymbols, EveryProviderIsAskedForTheDocumentAndTheRootsAreSortedByRange) {
    const auto first = std::make_shared<FakeProvider>();
    const auto second = std::make_shared<FakeProvider>();
    Outcome outcome;

    workbench::find_document_symbols(providers({first, second}), document, outcome.callback());
    ASSERT_EQ(first->asked.size(), 1u);
    EXPECT_EQ(first->asked[0].version, 4u);
    EXPECT_EQ(second->asked[0].resource, document.resource);
    first->answer(Symbols{symbol("late", 9, 10), symbol("early", 1, 3)});
    EXPECT_EQ(outcome.calls, 0);
    second->answer(Symbols{symbol("middle", 5, 6)});

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(names(**outcome.result), (Names{"early", "middle", "late"}));
}

TEST(FindDocumentSymbols, RootsThatStartTogetherGoByWhereTheyEndAndEqualOnesKeepTheirOrder) {
    const auto only = std::make_shared<FakeProvider>(
        Result(Symbols{symbol("long", 1, 9), symbol("short", 1, 2), symbol("first", 1, 2)}));
    Outcome outcome;

    workbench::find_document_symbols(providers({only}), document, outcome.callback());

    EXPECT_EQ(names(**outcome.result), (Names{"short", "first", "long"}));
}

TEST(FindDocumentSymbols, AProviderThatFailsOrIsCancelledAddsNothing) {
    const auto good = std::make_shared<FakeProvider>(Result(Symbols{symbol("a", 1, 2)}));
    const auto failing =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::failed("no"))));
    const auto cancelled =
        std::make_shared<FakeProvider>(Result(std::unexpected(RequestError::cancelled())));
    Outcome outcome;

    workbench::find_document_symbols(providers({failing, good, cancelled}), document,
                                     outcome.callback());

    ASSERT_EQ(outcome.calls, 1);
    EXPECT_EQ(names(**outcome.result), (Names{"a"}));
}

TEST(FindDocumentSymbols, CancellingCancelsTheOpenRequestsAndEndsTheSearchAtOnce) {
    const auto first = std::make_shared<FakeProvider>();
    const auto second = std::make_shared<FakeProvider>();
    second->obeys_cancel = false;
    Outcome outcome;
    const core::RequestHandle handle =
        workbench::find_document_symbols(providers({first, second}), document, outcome.callback());
    first->answer(Symbols{symbol("a", 1, 2)});

    handle.cancel();

    ASSERT_EQ(outcome.calls, 1);
    ASSERT_FALSE(outcome.result->has_value());
    EXPECT_EQ(outcome.result->error().kind, RequestError::Kind::cancelled);
    EXPECT_EQ(second->cancels, 1);

    second->answer(Symbols{symbol("late", 1, 2)});
    handle.cancel();
    EXPECT_EQ(outcome.calls, 1);
}

TEST(FlattenDocumentSymbols, TheTreeIsAListInDocumentOrderWithoutChildren) {
    const Symbols roots = {
        symbol("Outer", 0, 9,
               {symbol("first", 1, 2), symbol("Inner", 3, 8, {symbol("deep", 4, 5)})}),
        symbol("main", 10, 12)};

    const Symbols list = workbench::flatten_document_symbols(roots);

    EXPECT_EQ(names(list), (Names{"Outer", "first", "Inner", "deep", "main"}));
    for (const DocumentSymbol& item : list) {
        EXPECT_TRUE(item.children.empty()) << item.name;
    }
}

TEST(FlattenDocumentSymbols, AChildTakesTheNameOfItsParentAsItsContainerUnlessItHasOne) {
    DocumentSymbol named = symbol("owned", 2, 3);
    named.container_name = "Elsewhere";
    const Symbols roots = {symbol("Outer", 0, 9, {symbol("child", 1, 2), named}),
                           symbol("top", 10, 11)};
    Symbols with_container = roots;
    with_container[1].container_name = "Box";

    const Symbols list = workbench::flatten_document_symbols(roots);
    const Symbols boxed = workbench::flatten_document_symbols(with_container);

    ASSERT_EQ(list.size(), 4u);
    EXPECT_EQ(list[0].container_name, "");
    EXPECT_EQ(list[1].container_name, "Outer");
    EXPECT_EQ(list[2].container_name, "Elsewhere");
    EXPECT_EQ(list[3].container_name, "");
    EXPECT_EQ(boxed[3].container_name, "Box");
}

TEST(FlattenDocumentSymbols, ASymbolThatHoldsAnotherAndStartsWhereItDoesComesFirst) {
    const Symbols roots = {symbol("Outer", 1, 9, {symbol("inner", 1, 3)})};
    Symbols reversed = roots;
    reversed[0].children = {symbol("inner", 1, 3)};

    EXPECT_EQ(names(workbench::flatten_document_symbols(roots)), (Names{"Outer", "inner"}));
    // The tree lists a child after its parent; the sort alone puts the larger first.
    const Symbols swapped = {symbol("inner", 1, 3), symbol("Outer", 1, 9)};
    EXPECT_EQ(names(workbench::flatten_document_symbols(swapped)), (Names{"Outer", "inner"}));
}

TEST(FlattenDocumentSymbols, KindsDetailsAndTagsAreKept) {
    DocumentSymbol item = symbol("old", 1, 2, {}, SymbolKind::class_);
    item.detail = "(x)";
    item.deprecated = true;

    const Symbols list = workbench::flatten_document_symbols({item});

    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].kind, SymbolKind::class_);
    EXPECT_EQ(list[0].detail, "(x)");
    EXPECT_TRUE(list[0].deprecated);
    EXPECT_EQ(list[0].selection_range, item.selection_range);
}

TEST(FlattenDocumentSymbols, NoSymbolsIsNoList) {
    EXPECT_TRUE(workbench::flatten_document_symbols({}).empty());
}
