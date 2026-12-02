#include "anvil/core/language_features.hpp"

#include <gtest/gtest.h>

using namespace anvil::core;

TEST(RequestHandle, AHandleThatCancelsNothingCanBeCancelled) {
    const RequestHandle none;
    none.cancel();
}

TEST(RequestHandle, CancellingCallsWhatTheSourceGave) {
    int cancelled = 0;
    const RequestHandle handle([&] { ++cancelled; });

    handle.cancel();
    handle.cancel();

    EXPECT_EQ(cancelled, 2);
}

TEST(RequestError, SaysWhetherTheRequestWasCancelled) {
    EXPECT_EQ(RequestError::cancelled().kind, RequestError::Kind::cancelled);
    const RequestError failed = RequestError::failed("no");
    EXPECT_EQ(failed.kind, RequestError::Kind::failed);
    EXPECT_EQ(failed.message, "no");
}

TEST(LocationLink, TheCursorGoesToTheSelectionWhenThereIsOneAndToTheRangeOtherwise) {
    LocationLink link{.resource = {}, .range = {{1, 0}, {5, 1}}};
    EXPECT_EQ(link.target(), (Range{{1, 0}, {5, 1}}));

    link.selection = Range{{1, 9}, {1, 12}};
    EXPECT_EQ(link.target(), (Range{{1, 9}, {1, 12}}));
}

TEST(DocumentSymbol, IsAnAggregateOfEverythingItNames) {
    DocumentSymbol symbol{.name = "run",
                          .kind = SymbolKind::function,
                          .range = {{1, 0}, {5, 1}},
                          .selection_range = {{1, 9}, {1, 12}},
                          .children = {{.name = "inner", .kind = SymbolKind::variable}}};

    EXPECT_EQ(symbol, symbol);
    EXPECT_EQ(symbol.children.size(), 1u);
    EXPECT_FALSE(symbol.deprecated);
    EXPECT_EQ(DocumentSymbol{}.kind, SymbolKind::property);
}

TEST(SymbolKind, HasTheNumbersOfVsCode) {
    EXPECT_EQ(static_cast<int>(SymbolKind::file), 0);
    EXPECT_EQ(static_cast<int>(SymbolKind::class_), 4);
    EXPECT_EQ(static_cast<int>(SymbolKind::function), 11);
    EXPECT_EQ(static_cast<int>(SymbolKind::enum_member), 21);
    EXPECT_EQ(static_cast<int>(SymbolKind::type_parameter), 25);
}
