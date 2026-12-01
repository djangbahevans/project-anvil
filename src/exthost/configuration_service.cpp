#include "anvil/exthost/configuration_service.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace anvil::exthost {
namespace {

using nlohmann::json;

// The languages of a key such as `[python]` or `[javascript][typescript]`; nothing for any other
// key.
std::optional<std::vector<std::string>> override_identifiers(std::string_view key) {
    std::vector<std::string> identifiers;
    std::size_t at = 0;
    while (at < key.size()) {
        const std::size_t close = key.find(']', at);
        if (key[at] != '[' || close == std::string_view::npos || close == at + 1) {
            return std::nullopt;
        }
        std::string_view name = key.substr(at + 1, close - at - 1);
        const std::size_t first = name.find_first_not_of(" \t");
        if (first != std::string_view::npos) {
            name = name.substr(first, name.find_last_not_of(" \t") - first + 1);
            if (std::ranges::find(identifiers, name) == identifiers.end()) {
                identifiers.emplace_back(name);
            }
        }
        at = close + 1;
    }
    if (identifiers.empty()) {
        return std::nullopt;
    }
    return identifiers;
}

void collect_keys(const json& object, const std::string& prefix, const std::set<std::string>& known,
                  std::set<std::string>& keys) {
    for (const auto& [name, value] : object.items()) {
        const std::string key = prefix.empty() ? name : prefix + "." + name;
        const std::string below = key + ".";
        const auto next = known.lower_bound(below);
        if (value.is_object() && !value.empty() && !known.contains(key) && next != known.end() &&
            next->starts_with(below)) {
            collect_keys(value, key, known, keys);
        } else {
            keys.insert(key);
        }
    }
}

// The values of the keys that `object` spells, flat or nested, each as `core::Settings` finds it,
// so that extensions read what the editor reads.
std::map<std::string, json> read_values(const json& object, const std::set<std::string>& known) {
    std::set<std::string> keys;
    collect_keys(object, {}, known, keys);
    std::map<std::string, json> values;
    if (const auto settings = core::Settings::from_json(object)) {
        for (const std::string& key : keys) {
            if (const json* value = settings->find(key)) {
                values.emplace(key, *value);
            }
        }
    }
    return values;
}

// Puts `value` at the dotted `key` of `tree`. As in VS Code, a key that runs into a value that is
// not an object is left out.
void add_to_tree(json& tree, std::string_view key, const json& value) {
    json* node = &tree;
    std::size_t start = 0;
    for (std::size_t dot = key.find('.'); dot != std::string_view::npos;
         dot = key.find('.', start)) {
        const std::string segment(key.substr(start, dot - start));
        if (!node->contains(segment)) {
            (*node)[segment] = json::object();
        }
        json& child = (*node)[segment];
        if (!child.is_object()) {
            return;
        }
        node = &child;
        start = dot + 1;
    }
    (*node)[std::string(key.substr(start))] = value;
}

json tree_of(const std::map<std::string, json>& values) {
    json tree = json::object();
    for (const auto& [key, value] : values) {
        add_to_tree(tree, key, value);
    }
    return tree;
}

json keys_of(const std::map<std::string, json>& values) {
    json keys = json::array();
    for (const auto& entry : values) {
        keys.push_back(entry.first);
    }
    return keys;
}

// Objects merge key by key, and anything else replaces what was there.
void merge(json& into, const json& from) {
    if (!into.is_object() || !from.is_object()) {
        into = from;
        return;
    }
    for (const auto& [key, value] : from.items()) {
        merge(into[key], value);
    }
}

} // namespace

ConfigurationService::ConfigurationService(Session& session, ConfigurationSources sources)
    : session_(session) {
    for (const auto& [key, value] : sources.editor_defaults.root().items()) {
        defaults_.values.emplace(key, value);
    }
    for (const ContributedSetting& setting : sources.contributed) {
        json value = json::parse(setting.default_json, nullptr, false);
        if (!value.is_discarded()) {
            defaults_.values.emplace(setting.key, std::move(value));
        }
        scopes_.push_back(json::array({setting.key, static_cast<int>(setting.scope)}));
    }
    user_ = read_user(sources.user);
}

ConfigurationService::Layer ConfigurationService::read_user(const core::Settings& user) const {
    std::set<std::string> known;
    for (const auto& entry : defaults_.values) {
        known.insert(entry.first);
    }

    Layer layer;
    json plain = json::object();
    for (const auto& [key, value] : user.root().items()) {
        const auto identifiers = override_identifiers(key);
        if (!identifiers) {
            plain[key] = value;
            continue;
        }
        layer.values.emplace(key, value);
        if (value.is_object()) {
            layer.overrides.push_back({*identifiers, read_values(value, known)});
        }
    }
    layer.values.merge(read_values(plain, known));
    return layer;
}

json ConfigurationService::model(const Layer& layer) {
    json overrides = json::array();
    for (const Override& section : layer.overrides) {
        overrides.push_back({{"identifiers", section.identifiers},
                             {"keys", keys_of(section.values)},
                             {"contents", tree_of(section.values)}});
    }
    return {{"contents", tree_of(layer.values)},
            {"keys", keys_of(layer.values)},
            {"overrides", std::move(overrides)}};
}

json ConfigurationService::data() const {
    const json empty = model({});
    return {{"defaults", model(defaults_)}, {"policy", empty},
            {"application", empty},         {"userLocal", model(user_)},
            {"userRemote", empty},          {"workspace", empty},
            {"folders", json::array()},     {"configurationScopes", scopes_}};
}

std::string ConfigurationService::initialization_args() {
    initialized_ = true;
    return json::array({data()}).dump();
}

// A section for the language alone takes precedence over the ones it shares with other languages.
ConfigurationService::Values
ConfigurationService::effective_override(const Layer& layer, const std::string& identifier) {
    Values values;
    for (const bool alone : {false, true}) {
        for (const Override& section : layer.overrides) {
            if ((section.identifiers.size() == 1) != alone ||
                std::ranges::find(section.identifiers, identifier) == section.identifiers.end()) {
                continue;
            }
            for (const auto& [key, value] : section.values) {
                merge(values[key], value);
            }
        }
    }
    return values;
}

std::set<std::string> ConfigurationService::differing_keys(const Values& before,
                                                           const Values& after) {
    std::set<std::string> keys;
    for (const auto& [key, value] : before) {
        const auto found = after.find(key);
        if (found == after.end() || found->second != value) {
            keys.insert(key);
        }
    }
    for (const auto& entry : after) {
        if (!before.contains(entry.first)) {
            keys.insert(entry.first);
        }
    }
    return keys;
}

void ConfigurationService::settings_changed(const core::Settings& user) {
    const Layer before = std::exchange(user_, read_user(user));
    if (!initialized_) {
        return;
    }

    std::set<std::string> identifiers;
    for (const Layer* layer : {&before, &std::as_const(user_)}) {
        for (const Override& section : layer->overrides) {
            identifiers.insert(section.identifiers.begin(), section.identifiers.end());
        }
    }
    json overrides = json::array();
    for (const std::string& identifier : identifiers) {
        const auto keys = differing_keys(effective_override(before, identifier),
                                         effective_override(user_, identifier));
        if (!keys.empty()) {
            overrides.push_back(json::array({identifier, keys}));
        }
    }
    const auto keys = differing_keys(before.values, user_.values);
    if (keys.empty() && overrides.empty()) {
        return;
    }

    const json change = {{"keys", keys}, {"overrides", std::move(overrides)}};
    session_.call(ProxyId::ExtHostConfiguration, "$acceptConfigurationChanged",
                  json::array({data(), change}).dump(), [](CallResult) {});
}

} // namespace anvil::exthost
