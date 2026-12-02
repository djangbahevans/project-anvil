#pragma once

#include "anvil/core/error.hpp"
#include "anvil/core/language_features.hpp"
#include "anvil/core/language_selector.hpp"
#include "anvil/core/selection.hpp"
#include "anvil/core/text.hpp"
#include "anvil/core/uri.hpp"

#include <expected>
#include <nlohmann/json.hpp>

// Conversions between the editor's types and the JSON shapes of the extension host protocol.
// VS Code numbers lines and columns from one where the editor counts from zero; columns are
// UTF-16 code units in both.
namespace anvil::exthost {

// UriComponents.
nlohmann::json uri_to_json(const core::Uri& uri);
std::expected<core::Uri, Error> uri_from_json(const nlohmann::json& json);

// IPosition.
nlohmann::json position_to_json(const core::Position& position);

// IRange.
nlohmann::json range_to_json(const core::Range& range);
std::expected<core::Range, Error> range_from_json(const nlohmann::json& json);

// ISelection: the anchor is the selection start and the position is the active end. The offsets
// are positions in `text`.
nlohmann::json selection_to_json(const core::Selection& selection, const core::Text& text);
std::expected<core::Selection, Error> selection_from_json(const nlohmann::json& json,
                                                          const core::Text& text);

// languages.LocationLink: `{uri, range, originSelectionRange?, targetSelectionRange?}`.
std::expected<core::LocationLink, Error> location_link_from_json(const nlohmann::json& json);

// languages.DocumentSymbol: `{name, detail, kind, tags, containerName?, range, selectionRange,
// children?}`, with its children. A kind that is not one of VS Code's is a property, as VS Code's
// icons treat it, and the tag 1 is deprecated.
std::expected<core::DocumentSymbol, Error> document_symbol_from_json(const nlohmann::json& json);

// The default ranges of a list of completions, `{insert, replace}`, as `ISuggestResultDto` has
// them.
struct CompletionRanges {
    core::Range insert;
    core::Range replace;
};
std::expected<CompletionRanges, Error> completion_ranges_from_json(const nlohmann::json& json);

// A completion as `ISuggestDataDto` has it, with the short names of its fields: the label (a
// string, or an object with a `label`), kind, detail, sort and filter text, preselect, insert text
// and its rules (4 is a snippet, 1 keeps the whitespace) and range. What it leaves out is filled
// in as `MainThreadLanguageFeatures` does: a property, the label as the text to insert, and the
// default ranges.
std::expected<core::CompletionItem, Error>
completion_item_from_json(const nlohmann::json& json, const CompletionRanges& ranges);

// A hover as `HoverWithId` has it: `{contents: [{value, ...}], range, id}`. Only the Markdown text
// of each part is read; whether the extension trusts it or allows HTML in it does not matter to
// an editor that runs no command and shows no HTML.
std::expected<core::Hover, Error> hover_from_json(const nlohmann::json& json);

// The selector of a provider as the extension host sends it, an array of `IDocumentFilterDto`.
// A property that is absent or null is not given.
std::expected<core::LanguageSelector, Error>
language_selector_from_json(const nlohmann::json& json);

} // namespace anvil::exthost
