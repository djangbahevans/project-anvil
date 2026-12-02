#pragma once

#include <string_view>

namespace anvil::ui {

// The character of the Codicon font that VS Code draws for a kind of completion item, numbered as
// `CompletionItemKind` is (`CompletionItemKinds.toIcon`). A number that is not a kind draws as a
// property, as there.
char16_t completion_glyph(int kind);

// The key of the theme that colors the icon of the kind, such as `symbolIcon.classForeground`;
// empty for a kind whose icon has no color of its own, which is drawn in the color of the text.
std::string_view completion_color_key(int kind);

} // namespace anvil::ui
