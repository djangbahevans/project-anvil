#include "anvil/ui/symbol_icons.hpp"

#include <QApplication>
#include <algorithm>
#include <gtest/gtest.h>

using namespace anvil;
using core::SymbolKind;
using ui::WorkbenchColors;

namespace {

// What VS Code draws for each kind, from `SymbolKinds.toIcon` and the code points of its Codicon
// library, in the order of the kinds.
constexpr char16_t vscode_glyphs[] = {0xeb60, 0xea8b, 0xea8b, 0xea8b, 0xeb5b, 0xea8c, 0xeb65,
                                      0xeb5f, 0xea8c, 0xea95, 0xeb61, 0xea8c, 0xea88, 0xeb5d,
                                      0xeb8d, 0xea90, 0xea8f, 0xea8a, 0xea8b, 0xea93, 0xea8f,
                                      0xeb5e, 0xea91, 0xea86, 0xeb64, 0xea92};

SymbolKind kind_numbered(std::size_t number) {
    return static_cast<SymbolKind>(number);
}

} // namespace

TEST(SymbolIcons, EveryKindDrawsTheGlyphThatVsCodeDrawsForIt) {
    for (std::size_t number = 0; number < std::size(vscode_glyphs); ++number) {
        EXPECT_EQ(ui::symbol_glyph(kind_numbered(number)), vscode_glyphs[number])
            << "kind " << number;
    }
}

TEST(SymbolIcons, EveryKindIsColoredByAKeyThatTheThemesKnow) {
    for (std::size_t number = 0; number < std::size(vscode_glyphs); ++number) {
        const std::string_view key = ui::symbol_color_key(kind_numbered(number));
        const auto keys = WorkbenchColors::known_keys();
        EXPECT_TRUE(std::ranges::any_of(keys, [&](const auto& known) { return known.key == key; }))
            << key;
    }
}

TEST(SymbolIcons, TheKeysOfTheKindsAreVsCodesAndDifferWhereVsCodesDo) {
    EXPECT_EQ(ui::symbol_color_key(SymbolKind::class_), "symbolIcon.classForeground");
    EXPECT_EQ(ui::symbol_color_key(SymbolKind::enum_), "symbolIcon.enumeratorForeground");
    EXPECT_EQ(ui::symbol_color_key(SymbolKind::enum_member),
              "symbolIcon.enumeratorMemberForeground");
    EXPECT_EQ(ui::symbol_color_key(SymbolKind::ns), "symbolIcon.namespaceForeground");
    EXPECT_EQ(ui::symbol_color_key(SymbolKind::type_parameter),
              "symbolIcon.typeParameterForeground");
}

TEST(SymbolIcons, TheIconOfAKindHasTheColorOfTheTheme) {
    WorkbenchColors colors(QApplication::palette());
    colors.set_colors({{"symbolIcon.classForeground", QColor(0x11, 0x22, 0x33)},
                       {"foreground", QColor(0x44, 0x55, 0x66)}});

    const auto icon = ui::symbol_pick_icon(SymbolKind::class_, colors);

    ASSERT_TRUE(icon.has_value());
    EXPECT_EQ(icon->dark.code, 0xeb5b);
    EXPECT_EQ(icon->dark.color, QColor(0x11, 0x22, 0x33));
    EXPECT_EQ(icon->light.color, QColor(0x11, 0x22, 0x33));
    EXPECT_FALSE(icon->font_family.isEmpty());
    // A kind with no color of its own follows the foreground.
    EXPECT_EQ(ui::symbol_pick_icon(SymbolKind::string, colors)->dark.color,
              QColor(0x44, 0x55, 0x66));
}
