#include "anvil/exthost/language_features_service.hpp"
#include "anvil/exthost/vscode_types.hpp"
#include "fake_host.hpp"

#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::DocumentFilter;
using anvil::core::LanguageSelector;
using anvil::core::RelativePattern;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

const json hover_selector = json::array({{{"$serialized", true}, {"language", "typescript"}}});

class LanguageFeaturesServiceTest : public ::testing::Test {
protected:
    LanguageFeaturesServiceTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          service_(session_, router_, logger_) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        service_.set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     registered_.push_back(registration);
                 },
             .unregistered = [this](int handle) { unregistered_.push_back(handle); }});
    }

    // Sends a request from the extension host and returns what the session wrote in response.
    std::vector<RpcMessage> request(std::string method, const json& args) {
        EXPECT_TRUE(
            host_
                .send_rpc(Request{++last_request_,
                                  static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                                  std::move(method), JsonArgs{args.dump()}})
                .has_value());
        return host_.drain_rpc();
    }

    // The reply to the request that `request` just sent, after its acknowledgement.
    static bool succeeded(const std::vector<RpcMessage>& out) {
        return out.size() == 2 && std::holds_alternative<EmptyReply>(out[1]);
    }

    Session session_;
    FakeHost host_;
    RequestRouter router_;
    std::shared_ptr<anvil::core::RecordingLogger> logger_;
    LanguageFeaturesService service_;
    std::vector<LanguageProviderRegistration> registered_;
    std::vector<int> unregistered_;
    std::uint32_t last_request_ = 0;
};

} // namespace

TEST_F(LanguageFeaturesServiceTest, AHoverProviderIsKeptWithItsSelector) {
    EXPECT_TRUE(succeeded(request("$registerHoverProvider", json::array({7, hover_selector}))));

    ASSERT_EQ(registered_.size(), 1u);
    EXPECT_EQ(registered_[0].handle, 7);
    EXPECT_EQ(registered_[0].feature, LanguageFeature::hover);
    EXPECT_EQ(registered_[0].selector, (LanguageSelector{{.language = "typescript"}}));
    ASSERT_NE(service_.find(7), nullptr);
    EXPECT_EQ(service_.find(7)->handle, 7);
    EXPECT_EQ(service_.registrations().size(), 1u);
    EXPECT_EQ(service_.find(8), nullptr);
}

TEST_F(LanguageFeaturesServiceTest, ASelectorKeepsEveryPropertyOfItsFilters) {
    const json selector = json::array(
        {{{"$serialized", true}, {"language", "python"}, {"scheme", "file"}},
         {{"$serialized", true}, {"pattern", "**/*.py"}, {"exclusive", true}, {"isBuiltin", true}},
         {{"$serialized", true},
          {"pattern", {{"pattern", "*.py"}, {"base", "/w"}, {"baseUri", {{"scheme", "file"}}}}}},
         {{"$serialized", true}, {"notebookType", "jupyter-notebook"}, {"scheme", nullptr}}});

    EXPECT_TRUE(succeeded(request("$registerDefinitionSupport", json::array({3, selector}))));

    ASSERT_EQ(registered_.size(), 1u);
    EXPECT_EQ(registered_[0].feature, LanguageFeature::definition);
    EXPECT_EQ(registered_[0].selector,
              (LanguageSelector{
                  {.language = "python", .scheme = "file"},
                  {.pattern = std::string("**/*.py"), .exclusive = true, .builtin = true},
                  {.pattern = RelativePattern{"/w", "*.py"}},
                  {.notebook_type = "jupyter-notebook"},
              }));
}

TEST_F(LanguageFeaturesServiceTest, ADocumentSymbolProviderKeepsItsLabel) {
    EXPECT_TRUE(succeeded(
        request("$registerDocumentSymbolProvider", json::array({4, hover_selector, "Outline"}))));

    ASSERT_EQ(registered_.size(), 1u);
    EXPECT_EQ(registered_[0].feature, LanguageFeature::document_symbols);
    EXPECT_EQ(registered_[0].label, "Outline");
}

TEST_F(LanguageFeaturesServiceTest,
       ACompletionProviderKeepsItsTriggerCharactersAndWhetherItResolves) {
    const json extension = {{"value", "pub.ext"}, {"_lower", "pub.ext"}};

    EXPECT_TRUE(succeeded(
        request("$registerCompletionsProvider",
                json::array({5, hover_selector, json::array({".", ":"}), true, extension}))));
    EXPECT_TRUE(
        succeeded(request("$registerCompletionsProvider",
                          json::array({6, hover_selector, json::array(), false, extension}))));

    ASSERT_EQ(registered_.size(), 2u);
    EXPECT_EQ(registered_[0].feature, LanguageFeature::completion);
    EXPECT_EQ(registered_[0].trigger_characters, (std::vector<std::string>{".", ":"}));
    EXPECT_TRUE(registered_[0].resolves);
    EXPECT_TRUE(registered_[1].trigger_characters.empty());
    EXPECT_FALSE(registered_[1].resolves);
}

TEST_F(LanguageFeaturesServiceTest, UnregisterRemovesTheRegistrationAndReportsIt) {
    request("$registerHoverProvider", json::array({7, hover_selector}));
    request("$registerHoverProvider", json::array({8, hover_selector}));

    EXPECT_TRUE(succeeded(request("$unregister", json::array({7}))));

    EXPECT_EQ(unregistered_, (std::vector<int>{7}));
    EXPECT_EQ(service_.find(7), nullptr);
    EXPECT_NE(service_.find(8), nullptr);

    // A handle that is not kept here, such as a code lens, is no registration to remove.
    EXPECT_TRUE(succeeded(request("$unregister", json::array({99}))));
    EXPECT_EQ(unregistered_, (std::vector<int>{7}));
}

TEST_F(LanguageFeaturesServiceTest, EveryUnregisterReachesTheListenersOfOtherServices) {
    std::vector<int> heard;
    service_.on_unregister([&](int handle) { heard.push_back(handle); });
    request("$registerHoverProvider", json::array({7, hover_selector}));

    request("$unregister", json::array({7}));
    request("$unregister", json::array({41}));

    EXPECT_EQ(heard, (std::vector<int>{7, 41}));
}

TEST_F(LanguageFeaturesServiceTest, RegisteringAHandleAgainReplacesItAndReportsTheOldOneGone) {
    request("$registerHoverProvider", json::array({7, hover_selector}));

    request("$registerDefinitionSupport", json::array({7, json::array()}));

    EXPECT_EQ(unregistered_, (std::vector<int>{7}));
    ASSERT_EQ(registered_.size(), 2u);
    EXPECT_EQ(service_.find(7)->feature, LanguageFeature::definition);
    EXPECT_EQ(service_.registrations().size(), 1u);
}

TEST_F(LanguageFeaturesServiceTest, ClearWithdrawsEveryRegistrationAndReportsEach) {
    request("$registerHoverProvider", json::array({9, hover_selector}));
    request("$registerDefinitionSupport", json::array({7, hover_selector}));

    service_.clear();

    EXPECT_TRUE(service_.registrations().empty());
    EXPECT_EQ(unregistered_, (std::vector<int>{7, 9}));
}

TEST_F(LanguageFeaturesServiceTest, AMalformedRegistrationIsAnErrorReplyAndKeepsNothing) {
    const auto failed = [&](const char* method, const json& args) {
        const auto out = request(method, args);
        return out.size() == 2 && std::holds_alternative<ErrorReply>(out[1]);
    };

    EXPECT_TRUE(failed("$registerHoverProvider", json::array({"seven", hover_selector})));
    EXPECT_TRUE(failed("$registerHoverProvider", json::array({7, "typescript"})));
    EXPECT_TRUE(failed("$registerHoverProvider", json::array({7, json::array({"typescript"})})));
    EXPECT_TRUE(
        failed("$registerHoverProvider", json::array({7, json::array({{{"language", 5}}})})));
    EXPECT_TRUE(
        failed("$registerHoverProvider", json::array({7, json::array({{{"pattern", 5}}})})));
    EXPECT_TRUE(failed("$registerDocumentSymbolProvider", json::array({7, hover_selector})));
    EXPECT_TRUE(failed("$registerCompletionsProvider",
                       json::array({7, hover_selector, json::array({1}), true})));
    EXPECT_TRUE(failed("$registerCompletionsProvider", json::array({7, hover_selector})));
    EXPECT_TRUE(failed("$unregister", json::array()));

    EXPECT_TRUE(service_.registrations().empty());
    EXPECT_TRUE(registered_.empty());
    EXPECT_EQ(logger_->entries().size(), 8u);
}

TEST_F(LanguageFeaturesServiceTest, TheOtherKindsOfProviderAreAcceptedAndNotKept) {
    EXPECT_TRUE(succeeded(request("$registerCodeLensSupport", json::array({7, hover_selector}))));
    EXPECT_TRUE(service_.registrations().empty());
}

TEST(LanguageSelectorFromJson, ScoresAsVsCodeScoresTheRecordedSelectors) {
    std::ifstream stream(ANVIL_CORE_TEST_DATA_DIR "/language_selector_cases.json");
    const auto recorded = json::parse(stream);
    const auto& cases = recorded.at("cases");
    ASSERT_GT(cases.size(), 1000u);

    for (const json& item : cases) {
        const auto selector = language_selector_from_json(item.at("selector"));
        ASSERT_TRUE(selector.has_value()) << item.dump();
        const anvil::core::Uri resource{item.at("scheme"), item.at("authority"), item.at("path"),
                                        "", ""};
        const std::string language = item.at("language");
        EXPECT_EQ(anvil::core::score_selector(
                      *selector, {resource, language, item.at("synchronized").get<bool>()}),
                  item.at("score").get<int>())
            << item.dump();
    }
}
