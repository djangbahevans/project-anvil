#include "anvil/exthost/language_features_service.hpp"
#include "anvil/exthost/vscode_types.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::Hover;
using anvil::core::Range;
using anvil::core::RequestError;
using anvil::core::Uri;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

const json resource = {{"$mid", 1}, {"scheme", "file"}, {"path", "/a.ts"}};

json range(int line, int from, int to) {
    return {{"startLineNumber", line},
            {"startColumn", from},
            {"endLineNumber", line},
            {"endColumn", to}};
}

// What `$provideHover` answers: Markdown strings with the properties that an extension host gives
// them, the range of the word, and the id that frees the hover.
json reply_with(json contents, int id = 11) {
    return {{"contents", std::move(contents)}, {"range", range(3, 5, 7)}, {"id", id}};
}

struct Answer {
    bool done = false;
    int calls = 0;
    Hover hover;
    std::optional<RequestError> error;
};

class ExtensionHoverProviderTest : public ::testing::Test {
protected:
    ExtensionHoverProviderTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          service_(std::make_unique<LanguageFeaturesService>(session_, router_, logger_)) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        EXPECT_TRUE(
            host_
                .send_rpc(Request{1, static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                                  "$registerHoverProvider",
                                  JsonArgs{json::array({7, json::array()}).dump()}})
                .has_value());
        host_.drain_rpc();
        provider_ = service_->find(7)->hover;
        EXPECT_NE(provider_, nullptr);
    }

    anvil::core::RequestHandle ask(Answer& answer) {
        return provider_->provide_hover(
            {.resource = Uri{"file", "", "/a.ts", "", ""}, .version = 3, .position = {2, 6}},
            [&answer](std::expected<Hover, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.hover = std::move(*result);
                } else {
                    answer.error = result.error();
                }
            });
    }

    Request sent() {
        const auto out = host_.drain_rpc();
        EXPECT_EQ(out.size(), 1u);
        return std::get<Request>(out.at(0));
    }

    void reply_json(std::uint32_t req, const json& value) {
        ASSERT_TRUE(host_.send_rpc(JsonReply{req, value.dump()}).has_value());
    }

    // The `$releaseHover` calls that were sent.
    std::vector<json> releases() {
        std::vector<json> result;
        for (const RpcMessage& message : host_.drain_rpc()) {
            if (const auto* request = std::get_if<Request>(&message)) {
                EXPECT_EQ(request->method, "$releaseHover");
                result.push_back(json::parse(std::get<JsonArgs>(request->args).json));
            }
        }
        return result;
    }

    Session session_;
    FakeHost host_;
    RequestRouter router_;
    std::shared_ptr<anvil::core::RecordingLogger> logger_;
    std::unique_ptr<LanguageFeaturesService> service_;
    std::shared_ptr<anvil::core::HoverProvider> provider_;
};

} // namespace

TEST_F(ExtensionHoverProviderTest,
       AsksTheExtensionHostAsACancellableRequestWithTheOneBasedPosition) {
    Answer answer;
    ask(answer);

    const Request request = sent();

    EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostLanguageFeatures));
    EXPECT_EQ(request.method, "$provideHover");
    EXPECT_TRUE(request.cancellable);
    EXPECT_EQ(json::parse(std::get<JsonArgs>(request.args).json),
              json::array({7, resource, {{"lineNumber", 3}, {"column", 7}}, nullptr}));
    EXPECT_FALSE(answer.done);
}

TEST_F(ExtensionHoverProviderTest, TheReplyIsTheMarkdownOfEachPartAndTheRangeInEditorPositions) {
    Answer answer;
    ask(answer);

    reply_json(sent().req, reply_with(json::array({{{"value", "**a**"}, {"isTrusted", true}},
                                                   {{"value", "```ts\nlet b\n```\n"}}})));

    ASSERT_TRUE(answer.done);
    EXPECT_FALSE(answer.error.has_value());
    EXPECT_EQ(answer.hover.contents, (std::vector<std::string>{"**a**", "```ts\nlet b\n```\n"}));
    EXPECT_EQ(answer.hover.range, (Range{{2, 4}, {2, 6}}));
}

TEST_F(ExtensionHoverProviderTest, NothingToSayIsAHoverWithoutContentsWhetherUndefinedNullOrEmpty) {
    for (const auto& reply : {std::optional<std::string>(), std::optional<std::string>("null")}) {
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
        EXPECT_TRUE(answer.hover.contents.empty());
        EXPECT_FALSE(answer.hover.range.has_value());
    }
}

TEST_F(ExtensionHoverProviderTest, AnErrorOfTheProviderIsAFailureWithItsMessage) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    ASSERT_TRUE(host_.send_rpc(ErrorReply{request.req, R"({"$isError":true,"message":"it broke"})"})
                    .has_value());

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    EXPECT_EQ(answer.error->message, "it broke");
}

TEST_F(ExtensionHoverProviderTest, AReplyThatIsMalformedFailsTheRequestAndFreesWhatItHolds) {
    for (const json& reply :
         {json("text"), json{{"contents", "plain"}, {"id", 5}},
          reply_with(json::array({{{"value", 4}}}), 5), reply_with(json::array({"text"}), 5),
          json{{"contents", json::array()}, {"range", "far"}, {"id", 5}}}) {
        Answer answer;
        ask(answer);
        const Request request = sent();

        reply_json(request.req, reply);

        ASSERT_TRUE(answer.error.has_value()) << reply.dump();
        EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
        const bool holds = reply.is_object() && reply.contains("id");
        EXPECT_EQ(releases().size(), holds ? 1u : 0u) << reply.dump();
    }
}

TEST_F(ExtensionHoverProviderTest, TheExtensionHostIsToldWhenTheLastCopyOfTheHoverIsGone) {
    Answer answer;
    ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"value", "x"}}}), 42));
    ASSERT_TRUE(answer.done);
    EXPECT_TRUE(host_.drain_rpc().empty());

    Hover copy = answer.hover;
    answer.hover = {};
    EXPECT_TRUE(host_.drain_rpc().empty()) << "a copy keeps it";

    copy = {};
    EXPECT_EQ(releases(), (std::vector<json>{json::array({7, 42})}));
}

TEST_F(ExtensionHoverProviderTest, CancellingTellsTheHostAndEndsTheRequestAtOnce) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    EXPECT_EQ(host_.drain_rpc(), (std::vector<RpcMessage>{Cancel{request.req}}));
    handle.cancel();
    EXPECT_EQ(answer.calls, 1);
}

TEST_F(ExtensionHoverProviderTest, AReplyThatComesAfterCancellingIsNotUsedAndIsFreed) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();
    handle.cancel();
    host_.drain_rpc();

    reply_json(request.req, reply_with(json::array({{{"value", "x"}}}), 77));

    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(answer.hover.contents.empty());
    EXPECT_EQ(releases(), (std::vector<json>{json::array({7, 77})}));
}

TEST_F(ExtensionHoverProviderTest, CancellingAnAnsweredRequestDoesNothing) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"value", "x"}}}), 3));

    handle.cancel();

    EXPECT_EQ(answer.calls, 1);
    EXPECT_FALSE(answer.error.has_value());
    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionHoverProviderTest, ARequestFailsWhenTheSessionIsNotRunning) {
    Session idle("{}");
    ExtensionHoverProvider provider(std::make_shared<ProviderLink>(idle), 1);
    Answer answer;

    provider.provide_hover({}, [&answer](std::expected<Hover, RequestError> result) {
        ++answer.calls;
        answer.error = result.error();
    });

    EXPECT_EQ(answer.calls, 1);
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
}

TEST_F(ExtensionHoverProviderTest, AHoverThatOutlivesTheServiceFreesNothing) {
    Answer answer;
    ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"value", "x"}}}), 9));
    ASSERT_TRUE(answer.done);

    service_.reset();
    answer.hover = {};

    EXPECT_TRUE(host_.drain_rpc().empty());
}
