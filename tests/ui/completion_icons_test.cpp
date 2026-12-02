#include "anvil/ui/completion_icons.hpp"
#include "anvil/ui/workbench_colors.hpp"

#include <algorithm>
#include <gtest/gtest.h>

using namespace anvil;

namespace {

// What VS Code draws for each kind of completion item, from `CompletionItemKinds.toIcon` and the
// code points of its Codicon library, in the order of the numbers of `CompletionItemKind`.
constexpr char16_t vscode_glyphs[] = {
    0xea8c, 0xea8c, 0xea8c, 0xeb5f, 0xea88, 0xeb5b, 0xea91, 0xeb61, 0xea8b, 0xeb65,
    0xea86, 0xeb64, 0xea96, 0xea95, 0xeb5d, 0xea95, 0xeb5e, 0xeb62, 0xea93, 0xeb5c,
    0xeb60, 0xea94, 0xeb5c, 0xea83, 0xea92, 0xeb99, 0xeb0c, 0xeb6d, 0xeb66};

} // namespace

TEST(CompletionIcons, EveryKindDrawsTheGlyphThatVsCodeDrawsForIt) {
    for (std::size_t kind = 0; kind < std::size(vscode_glyphs); ++kind) {
        EXPECT_EQ(ui::completion_glyph(static_cast<int>(kind)), vscode_glyphs[kind])
            << "kind " << kind;
    }
}

TEST(CompletionIcons, ANumberThatIsNoKindDrawsAsAProperty) {
    EXPECT_EQ(ui::completion_glyph(-1), ui::completion_glyph(9));
    EXPECT_EQ(ui::completion_glyph(29), ui::completion_glyph(9));
    EXPECT_EQ(ui::completion_color_key(100), "symbolIcon.propertyForeground");
}

TEST(CompletionIcons, EveryColoredKindHasAKeyThatTheThemesKnow) {
    const auto keys = ui::WorkbenchColors::known_keys();
    for (int kind = 0; kind <= 28; ++kind) {
        const std::string_view key = ui::completion_color_key(kind);
        if (key.empty()) {
            continue;
        }
        EXPECT_TRUE(std::ranges::any_of(keys, [&](const auto& known) { return known.key == key; }))
            << key;
    }
}

TEST(CompletionIcons, TheKeysAreVsCodesAndThoseWithNoColorAreTheCustomColorUserIssueAndTool) {
    EXPECT_EQ(ui::completion_color_key(5), "symbolIcon.classForeground");
    EXPECT_EQ(ui::completion_color_key(13), "symbolIcon.enumeratorForeground");
    EXPECT_EQ(ui::completion_color_key(17), "symbolIcon.keywordForeground");
    EXPECT_EQ(ui::completion_color_key(28), "symbolIcon.snippetForeground");
    for (const int kind : {22, 25, 26, 27}) {
        EXPECT_EQ(ui::completion_color_key(kind), "") << kind;
    }
}
