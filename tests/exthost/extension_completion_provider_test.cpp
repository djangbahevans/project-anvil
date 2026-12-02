#include "anvil/exthost/language_features_service.hpp"
#include "anvil/exthost/vscode_types.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::CompletionContext;
using anvil::core::CompletionItem;
using anvil::core::CompletionList;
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

// The reply of an extension host that asked for the word at columns 5 to 7 of line 3, with the
// cursor at column 7.
json reply_with(json items, bool incomplete = false, int cache = 11) {
    json reply = {{"a", {{"insert", range(3, 5, 7)}, {"replace", range(3, 5, 9)}}},
                  {"b", std::move(items)},
                  {"x", cache}};
    if (incomplete) {
        reply["c"] = true;
    }
    return reply;
}

struct Answer {
    bool done = false;
    int calls = 0;
    CompletionList list;
    std::optional<RequestError> error;
};

class ExtensionCompletionProviderTest : public ::testing::Test {
protected:
    ExtensionCompletionProviderTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          service_(std::make_unique<LanguageFeaturesService>(session_, router_, logger_)) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        EXPECT_TRUE(
            host_
                .send_rpc(Request{1, static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                                  "$registerCompletionsProvider",
                                  JsonArgs{json::array({7, json::array(), json::array({".", "("}),
                                                        false, "ext.id"})
                                               .dump()}})
                .has_value());
        host_.drain_rpc();
        provider_ = service_->find(7)->completion;
        EXPECT_NE(provider_, nullptr);
    }

    anvil::core::RequestHandle ask(Answer& answer, CompletionContext context = {}) {
        return provider_->provide_completion_items(
            {.resource = Uri{"file", "", "/a.ts", "", ""}, .version = 3, .position = {2, 6}},
            context, [&answer](std::expected<CompletionList, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.list = std::move(*result);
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

    // The `$releaseCompletionItems` calls that were sent.
    std::vector<json> releases() {
        std::vector<json> result;
        for (const RpcMessage& message : host_.drain_rpc()) {
            if (const auto* request = std::get_if<Request>(&message)) {
                EXPECT_EQ(request->method, "$releaseCompletionItems");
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
    std::shared_ptr<anvil::core::CompletionProvider> provider_;
};

} // namespace

TEST_F(ExtensionCompletionProviderTest, TheRegistrationGivesTheTriggerCharacters) {
    EXPECT_EQ(provider_->trigger_characters(), (std::vector<std::string>{".", "("}));
    EXPECT_FALSE(service_->find(7)->resolves);
}

TEST_F(ExtensionCompletionProviderTest, AsksTheExtensionHostAsACancellableRequestWithItsContext) {
    Answer answer;
    ask(answer);

    const Request request = sent();

    EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostLanguageFeatures));
    EXPECT_EQ(request.method, "$provideCompletionItems");
    EXPECT_TRUE(request.cancellable);
    EXPECT_EQ(json::parse(std::get<JsonArgs>(request.args).json),
              json::array({7, resource, {{"lineNumber", 3}, {"column", 7}}, {{"triggerKind", 0}}}));
    EXPECT_FALSE(answer.done);
}

TEST_F(ExtensionCompletionProviderTest, ATypedTriggerCharacterAndAnIncompleteListAreInTheContext) {
    Answer typed;
    ask(typed,
        {.trigger = CompletionContext::Trigger::trigger_character, .trigger_character = "."});
    EXPECT_EQ(json::parse(std::get<JsonArgs>(sent().args).json)[3],
              (json{{"triggerKind", 1}, {"triggerCharacter", "."}}));

    Answer again;
    ask(again, {.trigger = CompletionContext::Trigger::incomplete});
    EXPECT_EQ(json::parse(std::get<JsonArgs>(sent().args).json)[3], (json{{"triggerKind", 2}}));
}

TEST_F(ExtensionCompletionProviderTest,
       TheItemsOfTheReplyAreTheCompletionsWithTheirDefaultsFilledIn) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    reply_json(request.req,
               reply_with(json::array(
                   {{{"a", "console"}},
                    {{"a", {{"label", "log"}, {"detail", "(x)"}}},
                     {"b", 1},
                     {"c", "Function"},
                     {"e", "0001"},
                     {"f", "logging"},
                     {"g", true},
                     {"h", "log(${1:x})"},
                     {"i", 4},
                     {"j", range(3, 6, 7)}},
                    {{"a", "Map"},
                     {"i", 1},
                     {"j", {{"insert", range(3, 5, 7)}, {"replace", range(3, 4, 8)}}}}})));

    ASSERT_TRUE(answer.done);
    ASSERT_EQ(answer.list.items.size(), 3u);
    EXPECT_FALSE(answer.list.incomplete);
    // Without a kind it is a property, the insert text is the label, and the ranges are the list's.
    const CompletionItem& plain = answer.list.items[0];
    EXPECT_EQ(plain.label, "console");
    EXPECT_EQ(plain.kind, 9);
    EXPECT_EQ(plain.insert_text, "console");
    EXPECT_FALSE(plain.snippet);
    EXPECT_FALSE(plain.preselect);
    EXPECT_EQ(plain.insert, (Range{{2, 4}, {2, 6}}));
    EXPECT_EQ(plain.replace, (Range{{2, 4}, {2, 8}}));

    const CompletionItem& full = answer.list.items[1];
    EXPECT_EQ(full.label, "log");
    EXPECT_EQ(full.kind, 1);
    EXPECT_EQ(full.detail, "Function");
    EXPECT_EQ(full.sort_text, "0001");
    EXPECT_EQ(full.filter_text, std::optional<std::string>("logging"));
    EXPECT_TRUE(full.preselect);
    EXPECT_EQ(full.insert_text, "log(${1:x})");
    EXPECT_TRUE(full.snippet);
    EXPECT_FALSE(full.keep_whitespace);
    EXPECT_EQ(full.insert, (Range{{2, 5}, {2, 6}}));
    EXPECT_EQ(full.replace, (Range{{2, 5}, {2, 6}}));

    const CompletionItem& pair = answer.list.items[2];
    EXPECT_TRUE(pair.keep_whitespace);
    EXPECT_FALSE(pair.snippet);
    EXPECT_EQ(pair.insert, (Range{{2, 4}, {2, 6}}));
    EXPECT_EQ(pair.replace, (Range{{2, 3}, {2, 7}}));
}

TEST_F(ExtensionCompletionProviderTest, AnIncompleteListSaysSo) {
    Answer answer;
    ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"a", "x"}}}), true));

    EXPECT_TRUE(answer.list.incomplete);
}

TEST_F(ExtensionCompletionProviderTest, NothingFoundIsAnEmptyListWhetherUndefinedNullOrNoItems) {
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
        EXPECT_TRUE(answer.list.items.empty());
    }
}

TEST_F(ExtensionCompletionProviderTest, AnErrorOfTheProviderIsAFailureWithItsMessage) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    ASSERT_TRUE(host_.send_rpc(ErrorReply{request.req, R"({"$isError":true,"message":"it broke"})"})
                    .has_value());

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    EXPECT_EQ(answer.error->message, "it broke");
}

TEST_F(ExtensionCompletionProviderTest, AReplyThatIsMalformedFailsTheRequestAndFreesWhatItHolds) {
    for (const json& reply :
         {json("text"), json{{"a", {{"insert", range(3, 5, 7)}}}, {"b", json::array()}, {"x", 5}},
          reply_with(json::array({{{"b", 1}}}), false, 5),
          reply_with(json::array({{{"a", 4}}}), false, 5),
          reply_with(json::array({{{"a", "x"}, {"j", "far"}}}), false, 5)}) {
        Answer answer;
        ask(answer);
        const Request request = sent();

        reply_json(request.req, reply);

        ASSERT_TRUE(answer.error.has_value()) << reply.dump();
        EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
        const bool holds = reply.is_object() && reply.contains("x");
        EXPECT_EQ(releases().size(), holds ? 1u : 0u) << reply.dump();
    }
}

TEST_F(ExtensionCompletionProviderTest, TheExtensionHostIsToldWhenTheLastCopyOfTheListIsGone) {
    Answer answer;
    ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"a", "x"}}}), false, 42));
    ASSERT_TRUE(answer.done);
    EXPECT_TRUE(host_.drain_rpc().empty());

    CompletionList copy = answer.list;
    answer.list = {};
    EXPECT_TRUE(host_.drain_rpc().empty()) << "a copy keeps it";

    copy = {};
    EXPECT_EQ(releases(), (std::vector<json>{json::array({7, 42})}));
}

TEST_F(ExtensionCompletionProviderTest, CancellingTellsTheHostAndEndsTheRequestAtOnce) {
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

TEST_F(ExtensionCompletionProviderTest, AReplyThatComesAfterCancellingIsNotUsedAndIsFreed) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();
    handle.cancel();
    host_.drain_rpc();

    reply_json(request.req, reply_with(json::array({{{"a", "x"}}}), false, 77));

    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(answer.list.items.empty());
    EXPECT_EQ(releases(), (std::vector<json>{json::array({7, 77})}));
}

TEST_F(ExtensionCompletionProviderTest, AReplyThatHoldsNothingAfterCancellingFreesNothing) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();
    handle.cancel();
    host_.drain_rpc();

    ASSERT_TRUE(host_.send_rpc(EmptyReply{request.req}).has_value());

    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionCompletionProviderTest, CancellingAnAnsweredRequestDoesNothing) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    reply_json(sent().req, reply_with(json::array(), false, 3));

    handle.cancel();

    EXPECT_EQ(answer.calls, 1);
    EXPECT_FALSE(answer.error.has_value());
    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionCompletionProviderTest, ARequestFailsWhenTheSessionIsNotRunning) {
    Session idle("{}");
    ExtensionCompletionProvider provider(std::make_shared<ProviderLink>(idle), 1, {});
    Answer answer;

    provider.provide_completion_items(
        {}, {}, [&answer](std::expected<CompletionList, RequestError> result) {
            ++answer.calls;
            answer.error = result.error();
        });

    EXPECT_EQ(answer.calls, 1);
    EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
}

TEST_F(ExtensionCompletionProviderTest, AListThatOutlivesTheServiceFreesNothing) {
    Answer answer;
    ask(answer);
    reply_json(sent().req, reply_with(json::array({{{"a", "x"}}}), false, 9));
    ASSERT_TRUE(answer.done);

    service_.reset();
    answer.list = {};

    EXPECT_TRUE(host_.drain_rpc().empty());
}

TEST_F(ExtensionCompletionProviderTest, AMalformedRegistrationIsRefused) {
    ASSERT_TRUE(host_
                    .send_rpc(Request{
                        2, static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                        "$registerCompletionsProvider",
                        JsonArgs{json::array({8, json::array(), json::array({1}), false}).dump()}})
                    .has_value());
    host_.drain_rpc();
    EXPECT_EQ(service_->find(8), nullptr);
}
