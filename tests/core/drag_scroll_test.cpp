#include "anvil/core/drag_scroll.hpp"

#include <gtest/gtest.h>

using anvil::core::drag_scroll_speed;

// The values are those of `_getScrollSpeed` in VS Code's dragScrolling.ts.
TEST(DragScrollTest, ASmallEditorScrollsAtTheLeastSpeedOfTheDistance) {
    EXPECT_DOUBLE_EQ(drag_scroll_speed(0, 10), 30);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(1.5, 10), 30);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(1.6, 10), 60);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(3, 10), 60);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(3.1, 10), 200);
}

TEST(DragScrollTest, ATallEditorScrollsByWhatItShows) {
    EXPECT_DOUBLE_EQ(drag_scroll_speed(1, 40), 80);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(2, 40), 160);
    EXPECT_DOUBLE_EQ(drag_scroll_speed(5, 40), 480);
}
