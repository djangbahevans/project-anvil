#include "anvil/exthost/configuration_service.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::Settings;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

Settings settings(std::string_view text) {
    auto parsed = Settings::parse(text);
    EXPECT_TRUE(parsed.has_value());
    return parsed ? *parsed : Settings();
}

const json empty_model = json::parse(R"({"contents": {}, "keys": [], "overrides": []})");

class ConfigurationServiceTest : public ::testing::Test {
protected:
    ConfigurationServiceTest() : session_("{}"), host_(session_) {
        host_.complete_handshake();
    }

    static ConfigurationSources sources(std::string_view user = "{}") {
        return {.editor_defaults = settings(
                    R"({"editor.fontSize": 14, "editor.tabSize": 4, "files.associations": {}})"),
                .contributed = {{"acme.a", "acme.greeting", R"("hello")", SettingScope::resource},
                                {"acme.a", "acme.map", R"({"x": {"y": 1}})", SettingScope::window},
                                {"acme.a", "editor.tabSize", "99", SettingScope::application}},
                .user = settings(user)};
    }

    // The configuration data that a host starts with for these settings of the user.
    static json initial(std::string_view user) {
        Session session("{}");
        ConfigurationService service(session, sources(user));
        return json::parse(service.initialization_args()).at(0);
    }

    // The calls of `$acceptConfigurationChanged` that were written since the last time, each as
    // its arguments.
    std::vector<json> changes() {
        std::vector<json> result;
        for (const RpcMessage& message : host_.drain_rpc()) {
            const auto& request = std::get<Request>(message);
            EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostConfiguration));
            EXPECT_EQ(request.method, "$acceptConfigurationChanged");
            result.push_back(json::parse(std::get<JsonArgs>(request.args).json));
        }
        return result;
    }

    // What `$acceptConfigurationChanged` describes when the settings go from `before` to `after`;
    // null when nothing is sent.
    json change(std::string_view before, std::string_view after) {
        ConfigurationService service(session_, sources(before));
        service.initialization_args();
        host_.drain_rpc();
        service.settings_changed(settings(after));
        const auto sent = changes();
        EXPECT_LE(sent.size(), 1u);
        return sent.empty() ? json() : sent.front().at(1);
    }

    Session session_;
    FakeHost host_;
};

} // namespace

TEST_F(ConfigurationServiceTest, TheDefaultsAreTheEditorsAndTheContributedOnes) {
    const json data = initial("{}");

    EXPECT_EQ(data.at("defaults"), json::parse(R"j({
        "contents": {
            "acme": {"greeting": "hello", "map": {"x": {"y": 1}}},
            "editor": {"fontSize": 14, "tabSize": 4},
            "files": {"associations": {}}
        },
        "keys": ["acme.greeting", "acme.map", "editor.fontSize", "editor.tabSize",
                 "files.associations"],
        "overrides": []
    })j"));
    EXPECT_EQ(data.at("configurationScopes"),
              json::parse(R"([["acme.greeting", 5], ["acme.map", 4], ["editor.tabSize", 1]])"));
    for (const char* layer : {"policy", "application", "userLocal", "userRemote", "workspace"}) {
        EXPECT_EQ(data.at(layer), empty_model) << layer;
    }
    EXPECT_EQ(data.at("folders"), json::array());
}

TEST_F(ConfigurationServiceTest, FlatAndNestedSpellingsHaveTheSameModel) {
    const json flat = initial(R"j({"editor.fontSize": 20, "editor.tabSize": 2,
                                   "acme.greeting": "hi"})j");
    const json nested = initial(R"j({"editor": {"fontSize": 20, "tabSize": 2},
                                     "acme": {"greeting": "hi"}})j");

    EXPECT_EQ(flat.at("userLocal"), json::parse(R"j({
        "contents": {"acme": {"greeting": "hi"}, "editor": {"fontSize": 20, "tabSize": 2}},
        "keys": ["acme.greeting", "editor.fontSize", "editor.tabSize"],
        "overrides": []
    })j"));
    EXPECT_EQ(nested.at("userLocal"), flat.at("userLocal"));
}

TEST_F(ConfigurationServiceTest, TheValueOfAnObjectSettingStaysWhole) {
    const json user = initial(R"j({
        "files": {"associations": {"*.a.b": "cpp"}, "exclude": {"**/*.o": true}},
        "acme.map": {"x": {"z": 2}},
        "unknown": {"a": {"b": 1}}
    })j")
                          .at("userLocal");

    EXPECT_EQ(user.at("keys"), json::parse(R"j(["acme.map", "files.associations",
                                                "files.exclude", "unknown"])j"));
    EXPECT_EQ(user.at("contents"), json::parse(R"j({
        "acme": {"map": {"x": {"z": 2}}},
        "files": {"associations": {"*.a.b": "cpp"}, "exclude": {"**/*.o": true}},
        "unknown": {"a": {"b": 1}}
    })j"));
}

TEST_F(ConfigurationServiceTest, TheFlatSpellingWinsAsItDoesForTheEditor) {
    const json user =
        initial(R"j({"editor": {"fontSize": 10}, "editor.fontSize": 20})j").at("userLocal");

    EXPECT_EQ(user.at("keys"), json::parse(R"(["editor.fontSize"])"));
    EXPECT_EQ(user.at("contents"), json::parse(R"({"editor": {"fontSize": 20}})"));
}

TEST_F(ConfigurationServiceTest, AKeyThatRunsIntoAPlainValueIsLeftOutOfTheContents) {
    const json user = initial(R"j({"a": 1, "a.b": 2, "c": null, "c.d": 3})j").at("userLocal");

    EXPECT_EQ(user.at("keys"), json::parse(R"(["a", "a.b", "c", "c.d"])"));
    EXPECT_EQ(user.at("contents"), json::parse(R"({"a": 1, "c": null})"));
}

TEST_F(ConfigurationServiceTest, LanguageSectionsAreOverrides) {
    const json user = initial(R"j({
        "[python]": {"editor.tabSize": 8, "editor": {"fontSize": 11}},
        "[ javascript ][typescript]": {"editor.tabSize": 2},
        "[broken]": 5
    })j")
                          .at("userLocal");

    EXPECT_EQ(user.at("overrides"), json::parse(R"j([
        {"identifiers": ["javascript", "typescript"], "keys": ["editor.tabSize"],
         "contents": {"editor": {"tabSize": 2}}},
        {"identifiers": ["python"], "keys": ["editor.fontSize", "editor.tabSize"],
         "contents": {"editor": {"fontSize": 11, "tabSize": 8}}}
    ])j"));
    EXPECT_EQ(user.at("keys"),
              json::parse(R"(["[ javascript ][typescript]", "[broken]", "[python]"])"));
    EXPECT_EQ(user.at("contents").at("[broken]"), 5);
}

TEST_F(ConfigurationServiceTest, ChangesBeforeTheHostIsInitializedArePartOfWhatItStartsWith) {
    ConfigurationService service(session_, sources(R"({"editor.tabSize": 2})"));
    service.settings_changed(settings(R"({"editor.tabSize": 8})"));
    EXPECT_TRUE(changes().empty());

    const json data = json::parse(service.initialization_args()).at(0);
    EXPECT_EQ(data.at("userLocal").at("contents").at("editor").at("tabSize"), 8);
}

TEST_F(ConfigurationServiceTest, AChangeCarriesTheNewDataAndWhatDiffers) {
    ConfigurationService service(
        session_, sources(R"({"editor.tabSize": 2, "editor.fontSize": 20, "acme.map": {}})"));
    service.initialization_args();
    EXPECT_TRUE(changes().empty());

    const std::string_view after =
        R"({"editor.tabSize": 8, "acme.map": {}, "acme.greeting": "hi"})";
    service.settings_changed(settings(after));

    const auto sent = changes();
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].at(0), initial(after));
    EXPECT_EQ(sent[0].at(1), json::parse(R"j({
        "keys": ["acme.greeting", "editor.fontSize", "editor.tabSize"],
        "overrides": []
    })j"));
}

TEST_F(ConfigurationServiceTest, NothingIsSentWhenNoValueDiffers) {
    EXPECT_EQ(change(R"({"editor.tabSize": 2, "[go]": {"editor.tabSize": 4}})",
                     R"({"editor": {"tabSize": 2.0}, "[go]": {"editor.tabSize": 4}})"),
              json());
}

TEST_F(ConfigurationServiceTest, AChangedLanguageSectionNamesTheLanguageAndItsKeys) {
    EXPECT_EQ(change(R"j({"[go]": {"editor.tabSize": 4, "editor.fontSize": 9},
                          "[c]": {"editor.tabSize": 2}})j",
                     R"j({"[go]": {"editor.tabSize": 8, "editor.fontSize": 9},
                          "[c]": {"editor.tabSize": 2}})j"),
              json::parse(R"j({"keys": ["[go]"],
                               "overrides": [["go", ["editor.tabSize"]]]})j"));
}

TEST_F(ConfigurationServiceTest, AddedAndRemovedLanguageSectionsNameAllTheirKeys) {
    EXPECT_EQ(change(R"j({"[go]": {"editor.tabSize": 4}})j",
                     R"j({"[c][cpp]": {"editor.tabSize": 2, "editor.fontSize": 9}})j"),
              json::parse(R"j({"keys": ["[c][cpp]", "[go]"], "overrides": [
                  ["c", ["editor.fontSize", "editor.tabSize"]],
                  ["cpp", ["editor.fontSize", "editor.tabSize"]],
                  ["go", ["editor.tabSize"]]]})j"));
}

TEST_F(ConfigurationServiceTest, ASectionForOneLanguageOutweighsASharedOne) {
    // The value that applies to `c` stays 2 whatever the shared section says.
    EXPECT_EQ(change(R"j({"[c]": {"editor.tabSize": 2}, "[c][cpp]": {"editor.tabSize": 4}})j",
                     R"j({"[c]": {"editor.tabSize": 2}, "[c][cpp]": {"editor.tabSize": 8}})j"),
              json::parse(R"j({"keys": ["[c][cpp]"],
                               "overrides": [["cpp", ["editor.tabSize"]]]})j"));
}
