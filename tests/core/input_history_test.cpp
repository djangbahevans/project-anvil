#include "anvil/core/input_history.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <random>

using namespace anvil::core;

namespace {

using Entries = std::vector<std::string>;

InputHistory history_of(const Entries& entries) {
    InputHistory history;
    for (const std::string& entry : entries) {
        history.add(entry);
    }
    return history;
}

} // namespace

TEST(InputHistoryTest, KeepsTheEntriesInTheOrderTheyWereAdded) {
    EXPECT_EQ(history_of({"a", "b", "c"}).entries(), (Entries{"a", "b", "c"}));
}

TEST(InputHistoryTest, AnEntryAddedAgainBecomesTheNewestOne) {
    InputHistory history = history_of({"a", "b", "c"});
    history.add("a");
    EXPECT_EQ(history.entries(), (Entries{"b", "c", "a"}));
    history.add(history.entries().front());
    EXPECT_EQ(history.entries(), (Entries{"c", "a", "b"}));
}

TEST(InputHistoryTest, AnEmptyEntryIsNotKept) {
    EXPECT_TRUE(history_of({""}).entries().empty());
}

TEST(InputHistoryTest, OnlyTheMostRecentHundredAreKept) {
    InputHistory history;
    for (int i = 0; i < 105; ++i) {
        history.add(std::to_string(i));
    }
    ASSERT_EQ(history.entries().size(), 100u);
    EXPECT_EQ(history.entries().front(), "5");
    EXPECT_EQ(history.entries().back(), "104");
}

TEST(InputHistoryTest, AgreesWithAListThatForgetsRepeatsAndTheOldest) {
    std::mt19937 random(31);
    InputHistory history;
    Entries reference;
    for (int step = 0; step < 5000; ++step) {
        const std::string entry = std::to_string(random() % 150);
        history.add(entry);
        std::erase(reference, entry);
        reference.push_back(entry);
        if (reference.size() > 100) {
            reference.erase(reference.begin());
        }
        ASSERT_EQ(history.entries(), reference) << "step " << step;
    }
}

TEST(HistoryCursorTest, StepsBackToTheOldestAndForwardToWhatWasShownBefore) {
    const InputHistory history = history_of({"a", "b", "c"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, "typed"), "c");
    EXPECT_EQ(cursor.previous(history, "c"), "b");
    EXPECT_EQ(cursor.previous(history, "b"), "a");
    EXPECT_EQ(cursor.previous(history, "a"), std::nullopt);
    EXPECT_EQ(cursor.next(history, "a"), "b");
    EXPECT_EQ(cursor.next(history, "b"), "c");
    EXPECT_EQ(cursor.next(history, "c"), "typed");
    EXPECT_EQ(cursor.next(history, "typed"), std::nullopt);
}

TEST(HistoryCursorTest, AnEmptyFieldIsWhatForwardGivesBack) {
    const InputHistory history = history_of({"a"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, ""), "a");
    EXPECT_EQ(cursor.next(history, "a"), "");
}

TEST(HistoryCursorTest, TheEntryThatTheFieldShowsIsSteppedOver) {
    const InputHistory history = history_of({"a", "b"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, "b"), "a");
    EXPECT_EQ(cursor.next(history, "a"), "b");
    EXPECT_EQ(HistoryCursor().previous(history_of({"a"}), "a"), std::nullopt);
}

TEST(HistoryCursorTest, ForwardDoesNothingBeforeAStepBack) {
    HistoryCursor cursor;
    EXPECT_EQ(cursor.next(history_of({"a", "b"}), "a"), std::nullopt);
    EXPECT_EQ(cursor.previous(InputHistory(), "x"), std::nullopt);
}

TEST(HistoryCursorTest, AnEditedEntryIsWhatTheFieldShowedBefore) {
    const InputHistory history = history_of({"a", "b"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, "typed"), "b");
    EXPECT_EQ(cursor.next(history, "bx"), std::nullopt);
    EXPECT_EQ(cursor.previous(history, "bx"), "b");
    EXPECT_EQ(cursor.next(history, "b"), "bx");
}

TEST(HistoryCursorTest, FollowsItsEntryWhenAnotherFieldAdds) {
    InputHistory history = history_of({"a", "b", "c"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, "typed"), "c");
    EXPECT_EQ(cursor.previous(history, "c"), "b");
    history.add("d");
    EXPECT_EQ(cursor.next(history, "b"), "c");
    history.add("c");
    EXPECT_EQ(cursor.previous(history, "c"), "d");
}

TEST(HistoryCursorTest, AResetCursorStartsAgainFromTheNewest) {
    const InputHistory history = history_of({"a", "b", "c"});
    HistoryCursor cursor;
    EXPECT_EQ(cursor.previous(history, "typed"), "c");
    EXPECT_EQ(cursor.previous(history, "c"), "b");
    cursor.reset();
    EXPECT_EQ(cursor.next(history, "b"), std::nullopt);
    EXPECT_EQ(cursor.previous(history, "b"), "c");
}
