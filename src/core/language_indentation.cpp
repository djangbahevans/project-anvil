#include "anvil/core/language_indentation.hpp"

#include "anvil/core/jsonc.hpp"
#include "anvil/core/language_indentation_table.hpp"

#include <map>

namespace anvil::core {
namespace {

using json = nlohmann::json;

// The expression `object[key]`, or nothing, with a problem when something else is there.
std::optional<RegExpSource> read_expression(const json& object, const char* key,
                                            std::vector<std::string>& problems) {
    const auto found = object.find(key);
    if (found == object.end()) {
        return std::nullopt;
    }
    if (found->is_string()) {
        return RegExpSource{found->get<std::string>(), {}};
    }
    if (found->is_object()) {
        const auto pattern = found->find("pattern");
        const auto flags = found->find("flags");
        if (pattern != found->end() && pattern->is_string() &&
            (flags == found->end() || flags->is_string())) {
            return RegExpSource{pattern->get<std::string>(),
                                flags == found->end() ? std::string() : flags->get<std::string>()};
        }
    }
    problems.push_back(std::string(key) + " is not a regular expression");
    return std::nullopt;
}

void read_rules(const json& configuration, ReadIndentation& out) {
    const auto found = configuration.find("indentationRules");
    if (found == configuration.end()) {
        return;
    }
    if (!found->is_object()) {
        out.problems.emplace_back("indentationRules is not an object");
        return;
    }
    auto increase = read_expression(*found, "increaseIndentPattern", out.problems);
    auto decrease = read_expression(*found, "decreaseIndentPattern", out.problems);
    if (!increase || !decrease) {
        out.problems.emplace_back("indentationRules needs increaseIndentPattern and "
                                  "decreaseIndentPattern");
        return;
    }
    out.indentation.rules =
        IndentationRules{std::move(*increase), std::move(*decrease),
                         read_expression(*found, "indentNextLinePattern", out.problems),
                         read_expression(*found, "unIndentedLinePattern", out.problems)};
}

std::optional<IndentAction> indent_action(const json& action) {
    const auto indent = action.find("indent");
    if (indent == action.end() || !indent->is_string()) {
        return std::nullopt;
    }
    const std::string name = indent->get<std::string>();
    if (name == "none") {
        return IndentAction::none;
    }
    if (name == "indent") {
        return IndentAction::indent;
    }
    if (name == "indentOutdent") {
        return IndentAction::indent_outdent;
    }
    if (name == "outdent") {
        return IndentAction::outdent;
    }
    return std::nullopt;
}

std::optional<OnEnterRule> read_on_enter_rule(const json& entry,
                                              std::vector<std::string>& problems) {
    if (!entry.is_object() || !entry.contains("action") || !entry["action"].is_object()) {
        problems.emplace_back("an entry of onEnterRules has no action");
        return std::nullopt;
    }
    const json& action = entry["action"];
    const std::optional<IndentAction> indent = indent_action(action);
    if (!indent) {
        problems.emplace_back("an entry of onEnterRules has no action.indent that is known");
        return std::nullopt;
    }
    std::optional<RegExpSource> before = read_expression(entry, "beforeText", problems);
    if (!before) {
        problems.emplace_back("an entry of onEnterRules has no beforeText");
        return std::nullopt;
    }
    OnEnterRule rule{.before_text = std::move(*before),
                     .after_text = read_expression(entry, "afterText", problems),
                     .previous_line_text = read_expression(entry, "previousLineText", problems),
                     .action = *indent,
                     .append_text = {},
                     .remove_text = 0};
    if (const auto append = action.find("appendText"); append != action.end()) {
        if (append->is_string()) {
            rule.append_text = append->get<std::string>();
        } else {
            problems.emplace_back("action.appendText is not a string");
        }
    }
    if (const auto remove = action.find("removeText"); remove != action.end()) {
        if (remove->is_number_unsigned()) {
            rule.remove_text = remove->get<std::size_t>();
        } else {
            problems.emplace_back("action.removeText is not a number of characters");
        }
    }
    return rule;
}

void read_on_enter(const json& configuration, ReadIndentation& out) {
    const auto found = configuration.find("onEnterRules");
    if (found == configuration.end()) {
        return;
    }
    if (!found->is_array()) {
        out.problems.emplace_back("onEnterRules is not an array");
        return;
    }
    for (const json& entry : *found) {
        if (auto rule = read_on_enter_rule(entry, out.problems)) {
            if (!out.indentation.on_enter) {
                out.indentation.on_enter.emplace();
            }
            out.indentation.on_enter->push_back(std::move(*rule));
        }
    }
}

void read_off_side(const json& configuration, ReadIndentation& out) {
    const auto folding = configuration.find("folding");
    if (folding == configuration.end() || !folding->is_object()) {
        return;
    }
    if (const auto off_side = folding->find("offSide"); off_side != folding->end()) {
        if (off_side->is_boolean()) {
            out.indentation.off_side = off_side->get<bool>();
        } else {
            out.problems.emplace_back("folding.offSide is not true or false");
        }
    }
}

} // namespace

LanguageIndentation LanguageIndentation::overlaid_with(const LanguageIndentation& overlay) const {
    LanguageIndentation result = *this;
    if (overlay.rules) {
        result.rules = overlay.rules;
    }
    if (overlay.on_enter) {
        result.on_enter = overlay.on_enter;
    }
    if (overlay.off_side) {
        result.off_side = overlay.off_side;
    }
    return result;
}

ReadIndentation read_language_indentation(std::string_view text) {
    ReadIndentation out;
    const auto parsed = parse_jsonc(text);
    if (!parsed) {
        out.problems.push_back(parsed.error().message);
        return out;
    }
    if (!parsed->is_object()) {
        out.problems.emplace_back("the language configuration is not an object");
        return out;
    }
    read_rules(*parsed, out);
    read_on_enter(*parsed, out);
    read_off_side(*parsed, out);
    return out;
}

const LanguageIndentation* builtin_language_indentation(std::string_view language_id) {
    static const std::map<std::string, LanguageIndentation, std::less<>> table = [] {
        std::map<std::string, LanguageIndentation, std::less<>> built;
        for (const LanguageIndentationRow& row : language_indentation_table) {
            built.emplace(std::string(row.id),
                          read_language_indentation(row.configuration).indentation);
        }
        return built;
    }();
    const auto found = table.find(language_id);
    return found == table.end() ? nullptr : &found->second;
}

} // namespace anvil::core
