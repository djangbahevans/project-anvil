// Tests of the changes made as a document is saved: the cases recorded from VS Code's save
// participants (tests/core/data/save_participant_cases.json,
// `node scripts/generate-save-participant-cases.mjs`) and cases written out for what they do not
// show.
#include "anvil/core/save_participants.hpp"

#include <array>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace anvil::core;
using json = nlohmann::json;

namespace {

using Cursor = std::array<std::size_t, 4>;

std::string join(const json& lines) {
    std::string text;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        text += (i ? "\n" : "") + lines[i].get<std::string>();
    }
    return text;
}

Cursor cursor_of(const Text& text, const Selection& selection) {
    const Position anchor = text.position_at(selection.anchor);
    const Position active = text.position_at(selection.active);
    return {anchor.line + 1, anchor.column + 1, active.line + 1, active.column + 1};
}

// The cursor with its anchor first in the text.
Cursor forward(Cursor cursor) {
    if (std::pair{cursor[2], cursor[3]} < std::pair{cursor[0], cursor[1]}) {
        return {cursor[2], cursor[3], cursor[0], cursor[1]};
    }
    return cursor;
}

Document make(const std::string& text) {
    return Document(*Text::from_utf8(text));
}

void select(Document& document, std::vector<Selection> selections) {
    ASSERT_TRUE(document.set_selections(SelectionSet::from(std::move(selections))).has_value());
}

constexpr SaveParticipants everything{true, true, true};

// The changes, each checked to be reported while the document holds what it led to.
std::vector<DocumentChange> prepare(Document& document, const SaveParticipants& participants,
                                    bool spare_carets) {
    std::vector<DocumentChange> changes;
    prepare_for_save(document, participants, spare_carets, [&](const DocumentChange& change) {
        EXPECT_EQ(change.version, document.version());
        changes.push_back(change);
    });
    return changes;
}

} // namespace

TEST(SaveParticipantsTest, TheRecordedCasesGiveVsCodesTextAndSelections) {
    std::ifstream file(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/save_participant_cases.json");
    const json data = json::parse(file);
    const json& cases = data["cases"];
    ASSERT_GT(cases.size(), 3000u);
    int failures = 0;
    std::size_t changed = 0;
    std::size_t spared = 0;
    for (std::size_t i = 0; i < cases.size() && failures < 5; ++i) {
        const json& entry = cases[i];
        Document document = make(join(entry["lines"]));
        const bool shown = entry.contains("selections");
        if (shown) {
            std::vector<Selection> selections;
            for (const json& cursor : entry["selections"]) {
                const auto c = cursor.get<Cursor>();
                selections.push_back({document.text().offset_at(Position{c[0] - 1, c[1] - 1}),
                                      document.text().offset_at(Position{c[2] - 1, c[3] - 1})});
            }
            select(document, std::move(selections));
        }
        const SaveParticipants participants{entry["trimTrailingWhitespace"].get<bool>(),
                                            entry["insertFinalNewline"].get<bool>(),
                                            entry["trimFinalNewlines"].get<bool>()};
        const bool spare = shown && entry["afterDelay"].get<bool>();
        const std::string original = document.text().to_string();
        const auto changes = prepare(document, participants, spare);
        const std::string expected = join(entry["expectedLines"]);
        const bool same_text = document.text().to_string() == expected;
        EXPECT_EQ(document.text().to_string(), expected) << "case " << i << ": " << entry.dump();
        EXPECT_EQ(changes.empty(), expected == original) << "case " << i;
        failures += !same_text;
        changed += expected != original;
        spared += spare && expected != original;
        if (shown && same_text) {
            std::vector<Cursor> wanted;
            for (const json& cursor : entry["expectedSelections"]) {
                wanted.push_back(cursor.get<Cursor>());
            }
            std::vector<Cursor> got;
            for (const Selection& selection : document.selections().all()) {
                got.push_back(cursor_of(document.text(), selection));
            }
            // Which end of a selection merged from two has the caret depends on the order the
            // cursors were added in, which a selection set does not keep.
            if (wanted.size() < entry["selections"].size()) {
                std::ranges::transform(wanted, wanted.begin(), forward);
                std::ranges::transform(got, got.begin(), forward);
            }
            std::ranges::sort(wanted);
            std::ranges::sort(got);
            EXPECT_EQ(got, wanted) << "case " << i << ": " << entry.dump();
            failures += got != wanted;
        }
    }
    EXPECT_GT(changed, 1500u);
    EXPECT_GT(spared, 300u);
}

TEST(SaveParticipantsTest, TheChangesAreOneUndoStepApartFromTheTypingBefore) {
    Document document = make("a  \n\n\n");
    const std::vector<Edit> typed{{0, 0, "x"}};
    ASSERT_TRUE(document.apply_edits(typed).has_value());
    select(document, {Selection::caret(4)});
    const auto changes = prepare(document, everything, false);
    ASSERT_EQ(changes.size(), 2u);
    EXPECT_EQ(document.text().to_string(), "xa\n");
    EXPECT_EQ(changes.back().version, document.version());
    ASSERT_TRUE(document.undo().has_value());
    EXPECT_EQ(document.text().to_string(), "xa  \n\n\n");
    EXPECT_EQ(document.selections().primary(), Selection::caret(4));
    ASSERT_TRUE(document.redo().has_value());
    EXPECT_EQ(document.text().to_string(), "xa\n");
    ASSERT_TRUE(document.undo().has_value());
    ASSERT_TRUE(document.undo().has_value());
    EXPECT_EQ(document.text().to_string(), "a  \n\n\n");
}

TEST(SaveParticipantsTest, ADocumentThatNeedsNothingIsNotTouched) {
    Document document = make("a\n b\n");
    document.mark_saved();
    EXPECT_TRUE(prepare(document, everything, false).empty());
    EXPECT_FALSE(document.is_dirty());
    EXPECT_FALSE(*document.undo());
    EXPECT_TRUE(prepare(document, {}, false).empty());
}

TEST(SaveParticipantsTest, ALongTextIsTrimmedOnEveryLine) {
    std::string text;
    std::string trimmed;
    for (int i = 0; i < 20'000; ++i) {
        text += "line " + std::to_string(i) + " \t \n";
        trimmed += "line " + std::to_string(i) + "\n";
    }
    Document document = make(text);
    EXPECT_EQ(prepare(document, everything, false).size(), 1u);
    EXPECT_EQ(document.text().to_string(), trimmed);
}
