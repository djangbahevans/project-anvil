#include "anvil/exthost/language_features_service.hpp"
#include "anvil/exthost/vscode_types.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace anvil::exthost;
using anvil::core::DocumentSymbol;
using anvil::core::RequestError;
using anvil::core::SymbolKind;
using anvil::core::Uri;
using anvil::core::VersionedDocument;
using anvil::exthost::test::FakeHost;
using nlohmann::json;

namespace {

const json resource = {{"$mid", 1}, {"scheme", "file"}, {"path", "/a.ts"}};

json symbol(const std::string& name, int kind, int line, json children = nullptr) {
    json result = {{"name", name},
                   {"detail", ""},
                   {"kind", kind},
                   {"tags", json::array()},
                   {"range",
                    {{"startLineNumber", line},
                     {"startColumn", 1},
                     {"endLineNumber", line + 1},
                     {"endColumn", 2}}},
                   {"selectionRange",
                    {{"startLineNumber", line},
                     {"startColumn", 1},
                     {"endLineNumber", line},
                     {"endColumn", 5}}}};
    if (!children.is_null()) {
        result["children"] = std::move(children);
    }
    return result;
}

struct Answer {
    bool done = false;
    int calls = 0;
    std::vector<DocumentSymbol> symbols;
    std::optional<RequestError> error;
};

class ExtensionDocumentSymbolProviderTest : public ::testing::Test {
protected:
    ExtensionDocumentSymbolProviderTest()
        : session_("{}"), host_(session_),
          logger_(std::make_shared<anvil::core::RecordingLogger>()),
          service_(std::make_unique<LanguageFeaturesService>(session_, router_, logger_)) {
        session_.set_request_handler(
            [this](const Request& request) { return router_.dispatch(request); });
        host_.complete_handshake();
        EXPECT_TRUE(
            host_
                .send_rpc(Request{1, static_cast<std::uint8_t>(ProxyId::MainThreadLanguageFeatures),
                                  "$registerDocumentSymbolProvider",
                                  JsonArgs{json::array({7, json::array(), "Outline"}).dump()}})
                .has_value());
        host_.drain_rpc();
        provider_ = service_->find(7)->document_symbols;
        EXPECT_NE(provider_, nullptr);
    }

    anvil::core::RequestHandle ask(Answer& answer) {
        return provider_->provide_document_symbols(
            VersionedDocument{Uri{"file", "", "/a.ts", "", ""}, 3},
            [&answer](std::expected<std::vector<DocumentSymbol>, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.symbols = std::move(*result);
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

    Session session_;
    FakeHost host_;
    RequestRouter router_;
    std::shared_ptr<anvil::core::RecordingLogger> logger_;
    std::unique_ptr<LanguageFeaturesService> service_;
    std::shared_ptr<anvil::core::DocumentSymbolProvider> provider_;
};

} // namespace

TEST_F(ExtensionDocumentSymbolProviderTest,
       AsksTheExtensionHostAsACancellableRequestForTheDocument) {
    Answer answer;
    ask(answer);

    const Request request = sent();

    EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostLanguageFeatures));
    EXPECT_EQ(request.method, "$provideDocumentSymbols");
    EXPECT_TRUE(request.cancellable);
    EXPECT_EQ(json::parse(std::get<JsonArgs>(request.args).json), json::array({7, resource}));
    EXPECT_FALSE(answer.done);
}

TEST_F(ExtensionDocumentSymbolProviderTest, TheTreeOfTheReplyIsTheSymbols) {
    Answer answer;
    ask(answer);
    const Request request = sent();

    reply_json(request.req, json::array({symbol("Outer", 4, 1, json::array({symbol("run", 5, 2)})),
                                         symbol("main", 11, 8)}));

    ASSERT_TRUE(answer.done);
    EXPECT_EQ(answer.calls, 1);
    ASSERT_EQ(answer.symbols.size(), 2u);
    EXPECT_EQ(answer.symbols[0].name, "Outer");
    EXPECT_EQ(answer.symbols[0].kind, SymbolKind::class_);
    ASSERT_EQ(answer.symbols[0].children.size(), 1u);
    EXPECT_EQ(answer.symbols[0].children[0].kind, SymbolKind::method);
    EXPECT_EQ(answer.symbols[1].kind, SymbolKind::function);
}

TEST_F(ExtensionDocumentSymbolProviderTest, NothingIsNoSymbolsWhetherUndefinedNullOrEmpty) {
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
        EXPECT_TRUE(answer.symbols.empty());
    }
}

TEST_F(ExtensionDocumentSymbolProviderTest, AnErrorOfTheProviderOrAMalformedSymbolFailsTheRequest) {
    Answer error;
    ask(error);
    const Request first = sent();
    ASSERT_TRUE(host_.send_rpc(ErrorReply{first.req, R"({"$isError":true,"message":"it broke"})"})
                    .has_value());
    ASSERT_TRUE(error.error.has_value());
    EXPECT_EQ(error.error->kind, RequestError::Kind::failed);
    EXPECT_EQ(error.error->message, "it broke");

    for (const json& reply :
         {json("text"), json::array({"symbol"}), json::array({{{"name", "x"}}})}) {
        Answer answer;
        ask(answer);
        const Request request = sent();
        reply_json(request.req, reply);
        ASSERT_TRUE(answer.error.has_value()) << reply.dump();
        EXPECT_EQ(answer.error->kind, RequestError::Kind::failed);
    }
}

TEST_F(ExtensionDocumentSymbolProviderTest, CancellingTellsTheHostAndEndsTheRequestAtOnce) {
    Answer answer;
    const anvil::core::RequestHandle handle = ask(answer);
    const Request request = sent();

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    EXPECT_EQ(host_.drain_rpc(), (std::vector<RpcMessage>{Cancel{request.req}}));
    reply_json(request.req, json::array());
    EXPECT_EQ(answer.calls, 1);
}

TEST_F(ExtensionDocumentSymbolProviderTest, AProviderThatOutlivesTheServiceFails) {
    Answer pending;
    const anvil::core::RequestHandle handle = ask(pending);
    sent();

    service_.reset();
    handle.cancel();
    Answer later;
    ask(later);

    ASSERT_TRUE(later.error.has_value());
    EXPECT_EQ(later.error->kind, RequestError::Kind::failed);
    EXPECT_TRUE(host_.drain_rpc().empty());
}
