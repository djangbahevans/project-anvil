#include "anvil/exthost/session.hpp"
#include "fake_host.hpp"

#include <gtest/gtest.h>
#include <memory>

using namespace anvil::exthost;
using anvil::Bytes;
using anvil::ErrorCode;
using anvil::to_bytes;
using anvil::exthost::test::FakeHost;

TEST(Session, AnswersReadyWithInitDataAndBecomesRunningOnInitialized) {
    Session session("{\"init\":true}");
    bool ready = false;
    session.set_ready_handler([&] { ready = true; });
    FakeHost host(session);

    ASSERT_TRUE(host.send_regular(Bytes{std::byte{2}}).has_value());
    EXPECT_EQ(session.state(), SessionState::awaiting_initialized);
    const auto frames = host.drain();
    ASSERT_EQ(frames.size(), 2u); // the init data and an acknowledgement
    EXPECT_EQ(frames[0].type, FrameType::regular);
    EXPECT_EQ(frames[0].id, 1u);
    EXPECT_EQ(anvil::as_text(frames[0].payload), "{\"init\":true}");
    EXPECT_EQ(frames[1].type, FrameType::ack);
    EXPECT_EQ(frames[1].ack, 1u);
    EXPECT_FALSE(ready);

    ASSERT_TRUE(host.send_regular(Bytes{std::byte{1}}).has_value());
    EXPECT_EQ(session.state(), SessionState::running);
    EXPECT_TRUE(ready);
}

TEST(Session, IgnoresFramesThatCarryNoPayload) {
    Session session("{}");
    FakeHost host(session);
    for (FrameType type :
         {FrameType::resume, FrameType::keep_alive, FrameType::pause, FrameType::ack}) {
        ASSERT_TRUE(host.deliver(encode_frame({type, 0, 0, {}})).has_value());
    }
    EXPECT_EQ(session.state(), SessionState::awaiting_ready);
    EXPECT_TRUE(session.take_output().empty());
}

TEST(Session, RejectsAnUnexpectedHandshakePayload) {
    Session session("{}");
    FakeHost host(session);
    const auto result = host.send_regular(Bytes{std::byte{9}});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::protocol_error);
    EXPECT_EQ(session.state(), SessionState::closed);
    EXPECT_FALSE(host.deliver(encode_frame({FrameType::regular, 2, 0, {}})).has_value());
}

TEST(Session, DisconnectFrameClosesTheSession) {
    Session session("{}");
    FakeHost host(session);
    ASSERT_TRUE(host.deliver(encode_frame({FrameType::disconnect, 0, 0, {}})).has_value());
    EXPECT_EQ(session.state(), SessionState::closed);
}

TEST(Session, AcknowledgesRequestsAndRepliesWithTheHandlerResult) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::optional<Request> seen;
    session.set_request_handler([&](const Request& request) -> std::optional<HandlerResult> {
        seen = request;
        return OkJson{"{\"isFocused\":true}"};
    });

    const Request request{5, static_cast<std::uint8_t>(ProxyId::MainThreadWindow),
                          "$getInitialState", JsonArgs{"[]"}};
    ASSERT_TRUE(host.send_rpc(request).has_value());

    ASSERT_TRUE(seen.has_value());
    EXPECT_EQ(*seen, request);
    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0], RpcMessage{Acknowledged{5}});
    EXPECT_EQ(out[1], (RpcMessage{JsonReply{5, "{\"isFocused\":true}"}}));
}

TEST(Session, RequestsWithoutAHandlerGetAnEmptyReply) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    ASSERT_TRUE(host.send_rpc(Request{1, 10, "$registerCommand", JsonArgs{"[\"x\"]"}}).has_value());
    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1], RpcMessage{EmptyReply{1}});
}

TEST(Session, DeferredRequestsAreRepliedToLater) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    session.set_request_handler([](const Request&) { return std::nullopt; });

    ASSERT_TRUE(host.send_rpc(Request{3, 10, "$slow", JsonArgs{"[]"}}).has_value());
    EXPECT_EQ(host.drain_rpc().size(), 1u); // only the acknowledgement
    session.reply(3, Failed{"{\"message\":\"no\"}"});
    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], (RpcMessage{ErrorReply{3, "{\"message\":\"no\"}"}}));
}

TEST(Session, CallsAreNumberedAndMatchedToTheirReplies) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::vector<std::string> results;
    auto record = [&](CallResult result) {
        results.push_back(result ? result->value_or("<undefined>") : "error:" + result.error());
    };
    session.call(ProxyId::ExtHostCommands, "$executeContributedCommand", "[\"a\"]", record);
    session.call(ProxyId::ExtHostCommands, "$executeContributedCommand", "[\"b\"]", record);
    session.call(ProxyId::ExtHostWorkspace, "$initializeWorkspace", "[null,true]", record);

    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 3u);
    const auto& first = std::get<Request>(out[0]);
    EXPECT_EQ(first.req, 1u);
    EXPECT_EQ(first.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostCommands));
    EXPECT_EQ(first.method, "$executeContributedCommand");
    EXPECT_EQ(std::get<JsonArgs>(first.args).json, "[\"a\"]");
    EXPECT_EQ(std::get<Request>(out[2]).req, 3u);

    // replies may arrive in any order
    ASSERT_TRUE(host.send_rpc(JsonReply{2, "\"second\""}).has_value());
    ASSERT_TRUE(host.send_rpc(EmptyReply{3}).has_value());
    ASSERT_TRUE(host.send_rpc(ErrorReply{1, "{\"message\":\"boom\"}"}).has_value());
    EXPECT_EQ(results, (std::vector<std::string>{"\"second\"", "<undefined>",
                                                 "error:{\"message\":\"boom\"}"}));
}

TEST(Session, PendingCallsCanBeFailedAndTheirLateRepliesAreDropped) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::vector<std::string> results;
    auto record = [&](CallResult result) {
        results.push_back(result ? result->value_or("<undefined>") : "error:" + result.error());
    };
    session.call(ProxyId::ExtHostCommands, "$a", "[]", record);
    session.call(ProxyId::ExtHostCommands, "$b", "[]", record);
    ASSERT_TRUE(host.send_rpc(EmptyReply{1}).has_value());
    ASSERT_EQ(results, (std::vector<std::string>{"<undefined>"}));

    session.fail_pending_calls("gone");
    EXPECT_EQ(results, (std::vector<std::string>{"<undefined>", "error:gone"}));

    ASSERT_TRUE(host.send_rpc(JsonReply{2, "\"late\""}).has_value());
    EXPECT_EQ(results.size(), 2u);
}

TEST(Session, BinaryCallsSendBuffersAndReceiveABufferReply) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::optional<BinaryResult> result;
    session.call_binary(ProxyId::ExtHostFileSystem, "$writeFile",
                        {JsonArg{"3"}, BufferArg{to_bytes("bytes")}, UndefinedArg{}},
                        [&](BinaryResult r) { result = std::move(r); });
    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 1u);
    const auto& request = std::get<Request>(out[0]);
    EXPECT_EQ(request.proxy_id, static_cast<std::uint8_t>(ProxyId::ExtHostFileSystem));
    const auto& args = std::get<MixedArgs>(request.args);
    ASSERT_EQ(args.size(), 3u);
    EXPECT_EQ(std::get<BufferArg>(args[1]).data, to_bytes("bytes"));

    ASSERT_TRUE(host.send_rpc(BufferReply{request.req, to_bytes("answer")}).has_value());
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((*result)->buffer, to_bytes("answer"));
    EXPECT_FALSE((*result)->json.has_value());
}

TEST(Session, ACallThatCannotTakeABufferReplyFailsItAsBefore) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::optional<CallResult> result;
    session.call(ProxyId::ExtHostCommands, "$x", "[]",
                 [&](CallResult r) { result = std::move(r); });
    const auto out = host.drain_rpc();
    ASSERT_TRUE(
        host.send_rpc(BufferReply{std::get<Request>(out.at(0)).req, to_bytes("x")}).has_value());
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->has_value());
}

TEST(Session, CallBeforeTheSessionRunsFailsImmediately) {
    Session session("{}");
    std::optional<CallResult> result;
    session.call(ProxyId::ExtHostCommands, "$x", "[]",
                 [&](CallResult r) { result = std::move(r); });
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->has_value());
    EXPECT_TRUE(session.take_output().empty());
}

TEST(Session, ReplyToAnUnknownRequestIsIgnored) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    EXPECT_TRUE(host.send_rpc(JsonReply{99, "1"}).has_value());
    EXPECT_EQ(session.state(), SessionState::running);
}

TEST(Session, ARepliesHandlerMayMakeFurtherCalls) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    std::string final_result;
    session.call(ProxyId::ExtHostWorkspace, "$first", "[]", [&](CallResult) {
        session.call(ProxyId::ExtHostCommands, "$second", "[]",
                     [&](CallResult r) { final_result = **r; });
    });
    host.drain();
    ASSERT_TRUE(host.send_rpc(EmptyReply{1}).has_value());
    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(std::get<Request>(out[0]).method, "$second");
    ASSERT_TRUE(host.send_rpc(JsonReply{2, "\"done\""}).has_value());
    EXPECT_EQ(final_result, "\"done\"");
}

TEST(Session, OutgoingFramesAreNumberedAndCarryTheLatestAcknowledgement) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake(); // the host has sent frames 1 and 2

    session.call(ProxyId::ExtHostCommands, "$a", "[]", [](CallResult) {});
    session.call(ProxyId::ExtHostCommands, "$b", "[]", [](CallResult) {});
    const auto frames = host.drain();
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[0].id, 2u); // frame 1 was the init data
    EXPECT_EQ(frames[1].id, 3u);
    EXPECT_EQ(frames[0].ack, 2u);
}

TEST(Session, TerminateSendsTheTerminateMarker) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    session.terminate();
    const auto frames = host.drain();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].payload, Bytes{std::byte{3}});
}

TEST(Session, MalformedRpcPayloadClosesTheSession) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    const auto result = host.send_regular(Bytes{std::byte{0xEE}, std::byte{0}, std::byte{0}});
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(session.state(), SessionState::closed);
}

namespace {

std::string describe(const CallResult& result) {
    return result ? result->value_or("<undefined>") : "error:" + result.error();
}

Request cancellable_request(std::uint32_t req) {
    return Request{req, static_cast<std::uint8_t>(ProxyId::MainThreadQuickOpen), "$show",
                   JsonArgs{"[]"}, true};
}

} // namespace

TEST(Session, ACancellableCallIsSentWithTheCancellationVariantAndAPlainCallIsNot) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();

    const Session::CallId id = session.call_cancellable(ProxyId::ExtHostLanguageFeatures,
                                                        "$provideHover", "[1]", [](CallResult) {});
    session.call(ProxyId::ExtHostLanguageFeatures, "$provideHover", "[2]", [](CallResult) {});

    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 2u);
    const auto& cancellable = std::get<Request>(out[0]);
    EXPECT_EQ(id, cancellable.req);
    EXPECT_TRUE(cancellable.cancellable);
    EXPECT_EQ(std::get<JsonArgs>(cancellable.args).json, "[1]");
    EXPECT_FALSE(std::get<Request>(out[1]).cancellable);
}

TEST(Session, ACancellableCallThatCannotBeSentCompletesAtOnceWithoutAnId) {
    Session session("{}");
    std::optional<CallResult> result;
    EXPECT_EQ(session.call_cancellable(ProxyId::ExtHostCommands, "$x", "[]",
                                       [&](CallResult r) { result = std::move(r); }),
              0u);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->has_value());
    session.cancel(0);
}

TEST(Session, CancellingACallTellsTheHostAndCompletesItAtOnceAndDropsTheLateReply) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    std::vector<std::string> results;
    const Session::CallId id =
        session.call_cancellable(ProxyId::ExtHostLanguageFeatures, "$provideHover", "[]",
                                 [&](CallResult r) { results.push_back(describe(r)); });
    host.drain();

    session.cancel(id);

    EXPECT_EQ(results, (std::vector<std::string>{"error:" + std::string(call_cancelled)}));
    EXPECT_EQ(host.drain_rpc(), (std::vector<RpcMessage>{Cancel{id}}));

    ASSERT_TRUE(host.send_rpc(JsonReply{id, "\"late\""}).has_value());
    session.fail_pending_calls("gone");
    session.cancel(id);
    EXPECT_EQ(results.size(), 1u);
    EXPECT_TRUE(host.drain_rpc().empty());
}

TEST(Session, CancellingACompletedCallDoesNothing) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    std::vector<std::string> results;
    const Session::CallId id =
        session.call_cancellable(ProxyId::ExtHostLanguageFeatures, "$provideHover", "[]",
                                 [&](CallResult r) { results.push_back(describe(r)); });
    host.drain();
    ASSERT_TRUE(host.send_rpc(JsonReply{id, "\"answer\""}).has_value());

    session.cancel(id);
    session.cancel(id + 100);

    EXPECT_EQ(results, (std::vector<std::string>{"\"answer\""}));
    EXPECT_TRUE(host.drain_rpc().empty());
}

TEST(Session, ACancelledCallsHandlerMayMakeFurtherCalls) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    const Session::CallId id =
        session.call_cancellable(ProxyId::ExtHostWorkspace, "$first", "[]", [&](CallResult) {
            session.call(ProxyId::ExtHostCommands, "$second", "[]", [](CallResult) {});
        });
    host.drain();

    session.cancel(id);

    const auto out = host.drain_rpc();
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0], (RpcMessage{Cancel{id}}));
    EXPECT_EQ(std::get<Request>(out[1]).method, "$second");
}

TEST(Session, ALaterReplyToACancelledRequestIsStillSent) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    session.set_request_handler([&](const Request& request) -> std::optional<HandlerResult> {
        session.on_cancelled(request.req,
                             [&session, req = request.req] { session.reply(req, Ok{}); });
        return std::nullopt;
    });

    ASSERT_TRUE(host.send_rpc(cancellable_request(4)).has_value());
    EXPECT_EQ(host.drain_rpc(), (std::vector<RpcMessage>{Acknowledged{4}}));
    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());

    EXPECT_EQ(host.drain_rpc(), (std::vector<RpcMessage>{EmptyReply{4}}));
}

TEST(Session, ACancelledRequestRunsItsCallbackOnce) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    int cancelled = 0;
    session.set_request_handler([&](const Request& request) -> std::optional<HandlerResult> {
        session.on_cancelled(request.req, [&] { ++cancelled; });
        return std::nullopt;
    });
    ASSERT_TRUE(host.send_rpc(cancellable_request(4)).has_value());
    ASSERT_TRUE(host.send_rpc(cancellable_request(5)).has_value());

    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());
    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());
    EXPECT_EQ(cancelled, 1);

    ASSERT_TRUE(host.send_rpc(Cancel{5}).has_value());
    EXPECT_EQ(cancelled, 2);
}

TEST(Session, TheCallbackOfARequestThatWasRepliedToNeverRunsAndIsForgotten) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    int cancelled = 0;
    const auto witness = std::make_shared<int>(0);
    session.set_request_handler([&](const Request& request) -> std::optional<HandlerResult> {
        session.on_cancelled(request.req, [&cancelled, witness] { ++cancelled; });
        if (request.req == 5) {
            return Ok{};
        }
        return std::nullopt;
    });
    ASSERT_TRUE(host.send_rpc(cancellable_request(4)).has_value());
    ASSERT_TRUE(host.send_rpc(cancellable_request(5)).has_value());
    ASSERT_EQ(witness.use_count(), 2); // one of the two callbacks is still waiting

    session.reply(4, Ok{});
    EXPECT_EQ(witness.use_count(), 1);
    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());
    ASSERT_TRUE(host.send_rpc(Cancel{5}).has_value());

    EXPECT_EQ(cancelled, 0);
}

TEST(Session, ACallbackSetAfterTheCancellationRunsAtOnce) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    session.set_request_handler([](const Request&) { return std::nullopt; });
    ASSERT_TRUE(host.send_rpc(cancellable_request(4)).has_value());
    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());

    int cancelled = 0;
    session.on_cancelled(4, [&] { ++cancelled; });

    EXPECT_EQ(cancelled, 1);
}

TEST(Session, ARequestWithoutATokenAndAnUnknownRequestNeverRunTheCallback) {
    Session session("{}");
    FakeHost host(session);
    host.complete_handshake();
    session.set_request_handler([](const Request&) { return std::nullopt; });
    Request plain = cancellable_request(4);
    plain.cancellable = false;
    ASSERT_TRUE(host.send_rpc(plain).has_value());

    int cancelled = 0;
    session.on_cancelled(4, [&] { ++cancelled; });
    session.on_cancelled(99, [&] { ++cancelled; });
    ASSERT_TRUE(host.send_rpc(Cancel{4}).has_value());
    ASSERT_TRUE(host.send_rpc(Cancel{99}).has_value());

    EXPECT_EQ(cancelled, 0);
    EXPECT_EQ(session.state(), SessionState::running);
}
