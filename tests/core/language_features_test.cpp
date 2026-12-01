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
