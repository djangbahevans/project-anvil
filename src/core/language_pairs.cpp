#include "anvil/core/language_pairs.hpp"

#include "anvil/core/jsonc.hpp"
#include "anvil/core/language_pairs_table.hpp"

#include <map>

namespace anvil::core {
namespace {

using json = nlohmann::json;

bool is_character_pair(const json& value) {
    return value.is_array() && value.size() == 2 && value[0].is_string() && value[1].is_string();
}

// The entries of the array `configuration[key]`, or null with a problem when it is not an array.
const json* entries_of(const json& configuration, const char* key, ReadPairs& out) {
    const auto found = configuration.find(key);
    if (found == configuration.end()) {
        return nullptr;
    }
    if (!found->is_array()) {
        out.problems.push_back(std::string(key) + " is not an array");
        return nullptr;
    }
    return &*found;
}

bool has_open_and_close(const json& value) {
    if (!value.is_object()) {
        return false;
    }
    const auto open = value.find("open");
    const auto close = value.find("close");
    return open != value.end() && open->is_string() && close != value.end() && close->is_string();
}

void read_brackets(const json& configuration, ReadPairs& out) {
    const json* entries = entries_of(configuration, "brackets", out);
    if (!entries) {
        return;
    }
    for (const json& entry : *entries) {
        if (!is_character_pair(entry)) {
            out.problems.emplace_back("an entry of brackets is not an array of two strings");
            continue;
        }
        if (!out.pairs.brackets) {
            out.pairs.brackets.emplace();
        }
        out.pairs.brackets->push_back({entry[0].get<std::string>(), entry[1].get<std::string>()});
    }
}

std::optional<AutoClosingPair> read_auto_closing_entry(const json& entry) {
    if (is_character_pair(entry)) {
        return AutoClosingPair{entry[0].get<std::string>(), entry[1].get<std::string>()};
    }
    if (!has_open_and_close(entry)) {
        return std::nullopt;
    }
    AutoClosingPair pair{entry["open"].get<std::string>(), entry["close"].get<std::string>()};
    const auto not_in = entry.find("notIn");
    if (not_in == entry.end()) {
        return pair;
    }
    if (!not_in->is_array()) {
        return std::nullopt;
    }
    for (const json& token : *not_in) {
        if (!token.is_string()) {
            return std::nullopt;
        }
        const std::string name = token.get<std::string>();
        pair.in_string = pair.in_string && name != "string";
        pair.in_comment = pair.in_comment && name != "comment";
        pair.in_regex = pair.in_regex && name != "regex";
    }
    return pair;
}

void read_auto_closing(const json& configuration, ReadPairs& out) {
    const json* entries = entries_of(configuration, "autoClosingPairs", out);
    if (!entries) {
        return;
    }
    for (const json& entry : *entries) {
        std::optional<AutoClosingPair> pair = read_auto_closing_entry(entry);
        if (!pair) {
            out.problems.emplace_back("an entry of autoClosingPairs is not a pair");
            continue;
        }
        if (!out.pairs.auto_closing) {
            out.pairs.auto_closing.emplace();
        }
        out.pairs.auto_closing->push_back(std::move(*pair));
    }
}

void read_surrounding(const json& configuration, ReadPairs& out) {
    const json* entries = entries_of(configuration, "surroundingPairs", out);
    if (!entries) {
        return;
    }
    for (const json& entry : *entries) {
        CharacterPair pair;
        if (is_character_pair(entry)) {
            pair = {entry[0].get<std::string>(), entry[1].get<std::string>()};
        } else if (has_open_and_close(entry)) {
            pair = {entry["open"].get<std::string>(), entry["close"].get<std::string>()};
        } else {
            out.problems.emplace_back("an entry of surroundingPairs is not a pair");
            continue;
        }
        if (!out.pairs.surrounding) {
            out.pairs.surrounding.emplace();
        }
        out.pairs.surrounding->push_back(std::move(pair));
    }
}

} // namespace

LanguagePairs LanguagePairs::overlaid_with(const LanguagePairs& overlay) const {
    LanguagePairs result = *this;
    if (overlay.brackets) {
        result.brackets = overlay.brackets;
    }
    if (overlay.auto_closing) {
        result.auto_closing = overlay.auto_closing;
    }
    if (overlay.surrounding) {
        result.surrounding = overlay.surrounding;
    }
    if (overlay.auto_close_before) {
        result.auto_close_before = overlay.auto_close_before;
    }
    return result;
}

ReadPairs read_language_pairs(std::string_view text) {
    ReadPairs out;
    const auto parsed = parse_jsonc(text);
    if (!parsed) {
        out.problems.push_back(parsed.error().message);
        return out;
    }
    if (!parsed->is_object()) {
        out.problems.emplace_back("the language configuration is not an object");
        return out;
    }
    read_brackets(*parsed, out);
    read_auto_closing(*parsed, out);
    read_surrounding(*parsed, out);
    if (const auto before = parsed->find("autoCloseBefore"); before != parsed->end()) {
        if (before->is_string()) {
            out.pairs.auto_close_before = before->get<std::string>();
        } else {
            out.problems.emplace_back("autoCloseBefore is not a string");
        }
    }
    return out;
}

const LanguagePairs* builtin_language_pairs(std::string_view language_id) {
    static const std::map<std::string, LanguagePairs, std::less<>> table = [] {
        std::map<std::string, LanguagePairs, std::less<>> built;
        for (const LanguagePairsRow& row : language_pairs_table) {
            built.emplace(std::string(row.id), read_language_pairs(row.configuration).pairs);
        }
        return built;
    }();
    const auto found = table.find(language_id);
    return found == table.end() ? nullptr : &found->second;
}

PairRules pair_rules(const LanguagePairs& pairs, const LanguageComments& comments) {
    PairRules rules;
    rules.brackets = pairs.brackets.value_or(std::vector<CharacterPair>{});
    if (pairs.auto_closing) {
        rules.closing = *pairs.auto_closing;
    } else {
        for (const CharacterPair& bracket : rules.brackets) {
            rules.closing.push_back({bracket.open, bracket.close});
        }
    }
    if (pairs.surrounding) {
        rules.surrounding = *pairs.surrounding;
    } else {
        for (const AutoClosingPair& pair : rules.closing) {
            rules.surrounding.push_back({pair.open, pair.close});
        }
    }
    rules.auto_close_before = pairs.auto_close_before;
    if (comments.block) {
        rules.block_comment_open = comments.block->open;
    }
    return rules;
}

} // namespace anvil::core
