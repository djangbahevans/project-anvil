#pragma once

#include "anvil/core/document.hpp"
#include "anvil/core/editor_settings.hpp"

#include <functional>

// VS Code's save participants for whitespace and final line breaks (`saveParticipants.ts`).
namespace anvil::core {

// Changes `document` as `participants` ask before it is saved: trailing spaces and tabs go, then a
// line break is added after a last line with text, then the empty lines after the last other line
// go. The changes are one undo step, apart from any step before them; there are none when the text
// is already as asked. Each is given to `changed` as soon as it is made, while the document holds
// the text it led to, which is what views and other followers of the document need. Selections stay
// on their lines and columns, as far as those still exist.
//
// With `spare_carets`, which is for a save after a delay of a document that an editor shows,
// nothing before a caret on its line is trimmed, and the lines up to the last caret are not
// removed.
void prepare_for_save(Document& document, const SaveParticipants& participants, bool spare_carets,
                      const std::function<void(const DocumentChange&)>& changed);

} // namespace anvil::core
