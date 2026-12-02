#include "anvil/exthost/vscode_types.hpp"

#include <optional>
#include <string>

namespace anvil::exthost {
namespace {

using nlohmann::json;

Error malformed(const std::string& what) {
    return Error{ErrorCode::protocol_error, "malformed " + what};
}

// A one-based line or column from the extension host as a zero-based count.
std::expected<std::size_t, Error> to_zero_based(const json& value, const std::string& what) {
    if (!value.is_number_integer() || value.get<long long>() < 1) {
        return std::unexpected(malformed(what));
    }
    return static_cast<std::size_t>(value.get<long long>() - 1);
}

std::expected<core::Position, Error> position_from(const json& object, const char* line_key,
                                                   const char* column_key,
                                                   const std::string& what) {
    if (!object.is_object() || !object.contains(line_key) || !object.contains(column_key)) {
        return std::unexpected(malformed(what));
    }
    auto line = to_zero_based(object[line_key], what);
    auto column = to_zero_based(object[column_key], what);
    if (!line) {
        return std::unexpected(line.error());
    }
    if (!column) {
        return std::unexpected(column.error());
    }
    return core::Position{*line, *column};
}

void put_position(const core::Position& position, const char* line_key, const char* column_key,
                  json& target) {
    target[line_key] = position.line + 1;
    target[column_key] = position.column + 1;
}

// The string at `key`, empty when absent or null; std::nullopt when it is another type.
std::optional<std::string> text_of(const json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || found->is_null()) {
        return std::string();
    }
    if (!found->is_string()) {
        return std::nullopt;
    }
    return found->get<std::string>();
}

std::optional<bool> flag_of(const json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || found->is_null()) {
        return false;
    }
    if (!found->is_boolean()) {
        return std::nullopt;
    }
    return found->get<bool>();
}

std::expected<core::DocumentFilter, Error> document_filter_from(const json& object) {
    if (!object.is_object()) {
        return std::unexpected(malformed("document filter"));
    }
    const auto language = text_of(object, "language");
    const auto scheme = text_of(object, "scheme");
    const auto notebook_type = text_of(object, "notebookType");
    const auto exclusive = flag_of(object, "exclusive");
    const auto builtin = flag_of(object, "isBuiltin");
    if (!language || !scheme || !notebook_type || !exclusive || !builtin) {
        return std::unexpected(malformed("document filter"));
    }
    core::DocumentFilter filter{.language = *language,
                                .scheme = *scheme,
                                .notebook_type = *notebook_type,
                                .exclusive = *exclusive,
                                .builtin = *builtin};
    const auto pattern = object.find("pattern");
    if (pattern != object.end() && !pattern->is_null()) {
        if (pattern->is_string()) {
            filter.pattern = pattern->get<std::string>();
        } else {
            const auto glob = text_of(*pattern, "pattern");
            const auto base = text_of(*pattern, "base");
            if (!pattern->is_object() || !glob || !base) {
                return std::unexpected(malformed("document filter pattern"));
            }
            filter.pattern = core::RelativePattern{*base, *glob};
        }
    }
    return filter;
}

} // namespace

std::expected<core::LocationLink, Error> location_link_from_json(const json& json_link) {
    if (!json_link.is_object() || !json_link.contains("uri") || !json_link.contains("range")) {
        return std::unexpected(malformed("location link"));
    }
    auto resource = uri_from_json(json_link["uri"]);
    auto range = range_from_json(json_link["range"]);
    if (!resource) {
        return std::unexpected(resource.error());
    }
    if (!range) {
        return std::unexpected(range.error());
    }
    core::LocationLink link{.resource = std::move(*resource), .range = *range};
    for (const auto& [key, target] : {std::pair{"targetSelectionRange", &link.selection},
                                      std::pair{"originSelectionRange", &link.origin}}) {
        const auto found = json_link.find(key);
        if (found == json_link.end() || found->is_null()) {
            continue;
        }
        auto part = range_from_json(*found);
        if (!part) {
            return std::unexpected(part.error());
        }
        *target = *part;
    }
    return link;
}

namespace {

// A tree that nests deeper than this is not one that an editor was meant to show.
constexpr std::size_t max_symbol_depth = 256;

std::expected<core::DocumentSymbol, Error> symbol_from(const json& json_symbol, std::size_t depth) {
    if (!json_symbol.is_object() || depth > max_symbol_depth) {
        return std::unexpected(malformed("document symbol"));
    }
    const auto name = text_of(json_symbol, "name");
    const auto detail = text_of(json_symbol, "detail");
    const auto container = text_of(json_symbol, "containerName");
    if (!name || !detail || !container || !json_symbol.contains("range") ||
        !json_symbol.contains("selectionRange")) {
        return std::unexpected(malformed("document symbol"));
    }
    auto range = range_from_json(json_symbol["range"]);
    auto selection = range_from_json(json_symbol["selectionRange"]);
    if (!range) {
        return std::unexpected(range.error());
    }
    if (!selection) {
        return std::unexpected(selection.error());
    }
    core::DocumentSymbol symbol{.name = *name,
                                .detail = *detail,
                                .container_name = *container,
                                .range = *range,
                                .selection_range = *selection};
    if (const auto kind = json_symbol.find("kind");
        kind != json_symbol.end() && kind->is_number_integer() && kind->get<long long>() >= 0 &&
        kind->get<long long>() <= static_cast<long long>(core::SymbolKind::type_parameter)) {
        symbol.kind = static_cast<core::SymbolKind>(kind->get<long long>());
    }
    if (const auto tags = json_symbol.find("tags"); tags != json_symbol.end() && tags->is_array()) {
        for (const json& tag : *tags) {
            symbol.deprecated = symbol.deprecated || (tag.is_number_integer() && tag == 1);
        }
    }
    if (const auto children = json_symbol.find("children");
        children != json_symbol.end() && children->is_array()) {
        for (const json& child : *children) {
            auto found = symbol_from(child, depth + 1);
            if (!found) {
                return std::unexpected(found.error());
            }
            symbol.children.push_back(std::move(*found));
        }
    }
    return symbol;
}

} // namespace

std::expected<core::DocumentSymbol, Error> document_symbol_from_json(const json& json_symbol) {
    return symbol_from(json_symbol, 0);
}

std::expected<CompletionRanges, Error> completion_ranges_from_json(const json& json_ranges) {
    if (!json_ranges.is_object() || !json_ranges.contains("insert") ||
        !json_ranges.contains("replace")) {
        return std::unexpected(malformed("completion ranges"));
    }
    auto insert = range_from_json(json_ranges["insert"]);
    auto replace = range_from_json(json_ranges["replace"]);
    if (!insert) {
        return std::unexpected(insert.error());
    }
    if (!replace) {
        return std::unexpected(replace.error());
    }
    return CompletionRanges{*insert, *replace};
}

std::expected<core::CompletionItem, Error>
completion_item_from_json(const json& json_item, const CompletionRanges& ranges) {
    if (!json_item.is_object() || !json_item.contains("a")) {
        return std::unexpected(malformed("completion"));
    }
    core::CompletionItem item;
    const json& label = json_item["a"];
    if (label.is_string()) {
        item.label = label.get<std::string>();
    } else if (label.is_object() && label.contains("label") && label["label"].is_string()) {
        item.label = label["label"].get<std::string>();
    } else {
        return std::unexpected(malformed("completion label"));
    }
    if (json_item.contains("b") && json_item["b"].is_number_integer()) {
        item.kind = json_item["b"].get<int>();
    }
    if (json_item.contains("c") && json_item["c"].is_string()) {
        item.detail = json_item["c"].get<std::string>();
    }
    if (json_item.contains("e") && json_item["e"].is_string()) {
        item.sort_text = json_item["e"].get<std::string>();
    }
    if (json_item.contains("f") && json_item["f"].is_string()) {
        item.filter_text = json_item["f"].get<std::string>();
    }
    item.preselect = json_item.contains("g") && json_item["g"] == true;
    item.insert_text = item.label;
    if (json_item.contains("h") && json_item["h"].is_string()) {
        item.insert_text = json_item["h"].get<std::string>();
    }
    if (json_item.contains("i") && json_item["i"].is_number_integer()) {
        const int rules = json_item["i"].get<int>();
        item.keep_whitespace = (rules & 1) != 0;
        item.snippet = (rules & 4) != 0;
    }
    item.insert = ranges.insert;
    item.replace = ranges.replace;
    if (json_item.contains("j")) {
        const json& range = json_item["j"];
        if (range.is_object() && range.contains("insert")) {
            auto both = completion_ranges_from_json(range);
            if (!both) {
                return std::unexpected(both.error());
            }
            item.insert = both->insert;
            item.replace = both->replace;
        } else {
            auto single = range_from_json(range);
            if (!single) {
                return std::unexpected(single.error());
            }
            item.insert = item.replace = *single;
        }
    }
    return item;
}

std::expected<core::Hover, Error> hover_from_json(const json& json_hover) {
    if (!json_hover.is_object() || !json_hover.contains("contents") ||
        !json_hover["contents"].is_array()) {
        return std::unexpected(malformed("hover"));
    }
    core::Hover hover;
    for (const json& part : json_hover["contents"]) {
        if (!part.is_object() || !part.contains("value") || !part["value"].is_string()) {
            return std::unexpected(malformed("hover"));
        }
        hover.contents.push_back(part["value"].get<std::string>());
    }
    if (json_hover.contains("range") && !json_hover["range"].is_null()) {
        auto range = range_from_json(json_hover["range"]);
        if (!range) {
            return std::unexpected(range.error());
        }
        hover.range = *range;
    }
    return hover;
}

std::expected<core::LanguageSelector, Error> language_selector_from_json(const json& json_filters) {
    if (!json_filters.is_array()) {
        return std::unexpected(malformed("document selector"));
    }
    core::LanguageSelector selector;
    for (const json& entry : json_filters) {
        auto filter = document_filter_from(entry);
        if (!filter) {
            return std::unexpected(filter.error());
        }
        selector.push_back(std::move(*filter));
    }
    return selector;
}

json uri_to_json(const core::Uri& uri) {
    json result = {{"$mid", 1}, {"scheme", uri.scheme}, {"path", uri.path}};
    if (!uri.authority.empty()) {
        result["authority"] = uri.authority;
    }
    if (!uri.query.empty()) {
        result["query"] = uri.query;
    }
    if (!uri.fragment.empty()) {
        result["fragment"] = uri.fragment;
    }
    return result;
}

std::expected<core::Uri, Error> uri_from_json(const json& json_uri) {
    if (!json_uri.is_object() || !json_uri.contains("scheme") || !json_uri["scheme"].is_string()) {
        return std::unexpected(malformed("resource identifier"));
    }
    core::Uri uri;
    uri.scheme = json_uri["scheme"].get<std::string>();
    uri.authority = json_uri.value("authority", "");
    uri.path = json_uri.value("path", "");
    uri.query = json_uri.value("query", "");
    uri.fragment = json_uri.value("fragment", "");
    return uri;
}

json position_to_json(const core::Position& position) {
    json result = json::object();
    put_position(position, "lineNumber", "column", result);
    return result;
}

json range_to_json(const core::Range& range) {
    json result = json::object();
    put_position(range.start, "startLineNumber", "startColumn", result);
    put_position(range.end, "endLineNumber", "endColumn", result);
    return result;
}

std::expected<core::Range, Error> range_from_json(const json& json_range) {
    auto start = position_from(json_range, "startLineNumber", "startColumn", "range");
    auto end = position_from(json_range, "endLineNumber", "endColumn", "range");
    if (!start) {
        return std::unexpected(start.error());
    }
    if (!end) {
        return std::unexpected(end.error());
    }
    return core::Range{*start, *end};
}

json selection_to_json(const core::Selection& selection, const core::Text& text) {
    json result = json::object();
    put_position(text.position_at(selection.anchor), "selectionStartLineNumber",
                 "selectionStartColumn", result);
    put_position(text.position_at(selection.active), "positionLineNumber", "positionColumn",
                 result);
    return result;
}

std::expected<core::Selection, Error> selection_from_json(const json& json_selection,
                                                          const core::Text& text) {
    auto anchor = position_from(json_selection, "selectionStartLineNumber", "selectionStartColumn",
                                "selection");
    auto active =
        position_from(json_selection, "positionLineNumber", "positionColumn", "selection");
    if (!anchor) {
        return std::unexpected(anchor.error());
    }
    if (!active) {
        return std::unexpected(active.error());
    }
    return core::Selection{text.offset_at(*anchor), text.offset_at(*active)};
}

} // namespace anvil::exthost
