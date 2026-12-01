#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/ui/quick_pick.hpp"
#include "anvil/ui/workbench_colors.hpp"

#include <optional>
#include <string_view>

namespace anvil::ui {

// The character of the Codicon font that VS Code draws for a kind of symbol (`SymbolKinds.toIcon`).
// Several kinds share one: a module, a package and an object draw as a namespace, a constructor and
// a function as a method.
char16_t symbol_glyph(core::SymbolKind kind);

// The key of the theme that colors the icon of the kind, such as `symbolIcon.classForeground`.
std::string_view symbol_color_key(core::SymbolKind kind);

// The icon of the kind for a row of the quick pick, in the color that the theme gives it; nothing
// when the icon font cannot be loaded.
std::optional<QuickPickIcon> symbol_pick_icon(core::SymbolKind kind, const WorkbenchColors& colors);

} // namespace anvil::ui
