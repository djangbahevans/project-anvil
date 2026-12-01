#pragma once

#include "anvil/core/settings.hpp"
#include "anvil/exthost/contributions.hpp"
#include "anvil/exthost/session.hpp"

#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace anvil::exthost {

// What the settings that extensions see are made of.
struct ConfigurationSources {
    // The defaults of the settings the editor reads, with a flat key for each
    // (`core::default_settings`).
    core::Settings editor_defaults{};
    std::vector<ContributedSetting> contributed{};
    // The user's settings.
    core::Settings user{};
};

// The editor side of `workspace.getConfiguration()`: the configuration data that the extension
// host starts with, and the changes of the user's settings after that.
//
// A settings file may spell a key flat or nested ("editor": {"fontSize": 14}), and the extension
// host is given the dotted keys. A nested object is taken apart while its path leads to a setting
// that has a default, so that the value of an object setting stays whole. A section such as
// `[python]` is a key of the model and also the override for the language.
//
// The session must outlive the service.
class ConfigurationService {
public:
    ConfigurationService(Session& session, ConfigurationSources sources);

    // The arguments of `ExtHostConfiguration.$initializeConfiguration`, as JSON text. Changes are
    // sent from this call on; the ones before it are part of what it returns.
    std::string initialization_args();

    // Takes the new settings of the user and, when a value differs from before, sends
    // `$acceptConfigurationChanged` with the keys and the language overrides that differ.
    void settings_changed(const core::Settings& user);

private:
    using Values = std::map<std::string, nlohmann::json>;
    struct Override {
        std::vector<std::string> identifiers;
        Values values;
    };
    struct Layer {
        Values values;
        std::vector<Override> overrides;
    };

    Layer read_user(const core::Settings& user) const;
    nlohmann::json data() const;
    static nlohmann::json model(const Layer& layer);
    static Values effective_override(const Layer& layer, const std::string& identifier);
    static std::set<std::string> differing_keys(const Values& before, const Values& after);

    Session& session_;
    Layer defaults_;
    nlohmann::json scopes_ = nlohmann::json::array();
    Layer user_;
    bool initialized_ = false;
};

} // namespace anvil::exthost
