#include "anvil/exthost/language_features_service.hpp"
#include "anvil/exthost/vscode_types.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::DocumentPosition;
using anvil::core::LocationLink;
using anvil::core::Range;
using anvil::core::RequestError;
using anvil::core::Uri;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

const json resource = {{"$mid", 1}, {"scheme", "file"}, {"path", "/a.ts"}};
const json other = {{"$mid", 1}, {"scheme", "file"}, {"path", "/b.ts"}};

json range(int line, int from, int to) {
    return {{"startLineNumber", line},
            {"startColumn", from},
            {"endLineNumber", line},
            {"endColumn", to}};
}

struct Answer {
    bool done = false;
    int calls = 0;
    std::vector<LocationLink> links;
    std::optional<RequestError> error;
};

class ExtensionDefinitionProviderTest : public ::testing::Test {
protected:
    ExtensionDefinitionProviderTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          service_(std::make_unique<LanguageFeaturesService>(session_, router_, logger_)) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        EXPECT_TRUE(
            host_
                .send_rpc(Request{1, static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                                  "$registerDefinitionSupport",
                                  JsonArgs{json::array({7, json::array()}).dump()}})
                .has_value());
        host_.drain_rpc();
        provider_ = service_->find(7)->definition;
        EXPECT_NE(provider_, nullptr);
    }

    anvil::core::RequestHandle ask(Answer& answer) {
        return provider_->provide_definition(
            {.resource = Uri{"file", "", "/a.ts", "", ""}, .version = 3, .position = {4, 6}},
            [&answer](std::expected<std::vector<LocationLink>, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.links = std::move(*result);
                } else {
                    answer.error = result.error();
                }
            });
    }

    // The request that the provider sent, which the extension host answers with `reply`.
    Request sent() {
        const auto out = host_.drain_rpc();
        EXPECT_EQ(out.size(), 1u);
        return std::get<Request>(out.at(0));
    }

    void reply_json(std::uint32_t req, const json& value) {
        ASSERT_TRUE(host_.send_rpc(JsonReply{req, value.dump()}).has_value());
    }

    Session session_;
    FakeHost host_;
    RequestRouter router_;
    std::shared_ptr<anvil::core::RecordingLogger> logger_;
    std::unique_ptr<LanguageFeaturesService> service_;
    std::shared_ptr<anvil::core::DefinitionProvider> provider_;
};

} // namespace

TEST_F(ExtensionDefinitionProviderTest, AsksTheExtensionHostAsACancellableRequestForAPosition) {
    Answer answer;
    ask(answer);

    const Request request = sent();

    EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostLanguageFeatures));
    EXPECT_EQ(request.method, "$provideDefinition");
    EXPECT_TRUE(request.cancellable);
    EXPECT_EQ(json::parse(std::get<JsonArgs>(request.args).json),
              json::array({7, resource, {{"lineNumber", 5}, {"column", 7}}}));
    EXPECT_FALSE(answer.done);
}

TEST_F(ExtensionDefinitionProviderTest, TheLinksOfTheReplyAreTheDefinitions) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    reply_json(request.req, json::array({{{"uri", other}, {"range", range(2, 1, 20)}},
                                         {{"uri", resource},
                                          {"range", range(9, 1, 5)},
                                          {"originSelectionRange", range(5, 7, 10)},
                                          {"targetSelectionRange", range(9, 2, 4)}}}));

    ASSERT_TRUE(answer.done);
    EXPECT_EQ(answer.calls, 1);
    ASSERT_EQ(answer.links.size(), 2u);
    EXPECT_EQ(answer.links[0], (LocationLink{.resource = {"file", "", "/b.ts", "", ""},
                                             .range = {{1, 0}, {1, 19}}}));
    EXPECT_EQ(answer.links[1], (LocationLink{.resource = {"file", "", "/a.ts", "", ""},
                                             .range = {{8, 0}, {8, 4}},
                                             .selection = Range{{8, 1}, {8, 3}},
                                             .origin = Range{{4, 6}, {4, 9}}}));
}

TEST_F(ExtensionDefinitionProviderTest, NothingFoundIsNoDefinitionWhetherUndefinedNullOrEmpty) {
    for (const auto& reply : {std::optional<std::string>(), std::optional<std::string>("null"),
                              std::optional<std::string>("[]")}) {
        Answer answer;
        ask(answer);
        const Request request = sent();
        if (reply) {
            ASSERT_TRUE(host_.send_rpc(JsonReply{request.req, *reply}).has_value());
        } else {
            ASSERT_TRUE(host_.send_rpc(EmptyReply{request.req}).has_value());
        }

        EXPECT_TRUE(answer.done);
        EXPECT_FALSE(answer.error.has_value());
        EXPECT_TRUE(answer.links.empty());
    }
}

TEST_F(ExtensionDefinitionProviderTest, AnErrorOfTheProviderIsAFailureWithItsMessage) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    ASSERT_TRUE(host_.send_rpc(ErrorReply{request.req, R"({"$isError":true,"message":"it broke"})"})
                    .has_value());

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    EXPECT_EQ(answer.error->message, "it broke");
}

TEST_F(ExtensionDefinitionProviderTest, ALinkThatIsMalformedFailsTheRequest) {
    for (const json& reply : {json::array({{{"uri", resource}}}), json("text"),
                              json::array({{{"uri", resource}, {"range", "far"}}})}) {
        Answer answer;
        ask(answer);
        const Request request = sent();

        reply_json(request.req, reply);

        ASSERT_TRUE(answer.error.has_value()) << reply.dump();
        EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    }
}

TEST_F(ExtensionDefinitionProviderTest, CancellingTellsTheHostAndEndsTheRequestAtOnce) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    EXPECT_EQ(host_.drain_rpc(), (std::vector<RpcMessage>{Cancel{request.req}}));

    // The reply that the provider sends after it saw the token is dropped.
    reply_json(request.req, json::array());
    handle.cancel();
    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionDefinitionProviderTest, CancellingAnAnsweredRequestDoesNothing) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();
    reply_json(request.req, json::array());

    handle.cancel();

    EXPECT_EQ(answer.calls, 1);
    EXPECT_FALSE(answer.error.has_value());
    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionDefinitionProviderTest, ARequestFailsWhenTheSessionIsNotRunning) {
    Session idle("{}");
    ExtensionDefinitionProvider provider(std::make_shared<ProviderLink>(idle), 1);
    Answer answer;

    const anvil::core::RequestHandle handle = provider.provide_definition(
        {}, [&answer](std::expected<std::vector<LocationLink>, RequestError> result) {
            ++answer.calls;
            answer.error = result.error();
        });

    EXPECT_EQ(answer.calls, 1);
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    handle.cancel();
}

TEST_F(ExtensionDefinitionProviderTest, AProviderThatOutlivesTheServiceFailsAndCancelsNothing) {
    Answer pending;
    const anvil::core::RequestHandle handle = ask(pending);
    sent();

    service_.reset();
    handle.cancel();
    Answer later;
    ask(later);

    EXPECT_EQ(later.calls, 1);
    ASSERT_TRUE(later.error.has_value());
    EXPECT_EQ(later.error->kind, RequestError::Kind::failed);
    EXPECT_TRUE(host_.drain_rpc().empty());
    EXPECT_FALSE(pending.done);
}
