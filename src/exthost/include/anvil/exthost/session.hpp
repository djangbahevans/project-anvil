#pragma once

#include "anvil/core/bytes.hpp"
#include "anvil/core/error.hpp"
#include "anvil/exthost/frame.hpp"
#include "anvil/exthost/proxy_ids.hpp"
#include "anvil/exthost/rpc_message.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace anvil::exthost {

// Outcome of handling a request from the extension host.
struct Ok {};
struct OkJson {
    std::string json;
};
// A reply that is a buffer, such as the contents of a file.
struct OkBuffer {
    Bytes data;
};
struct Failed {
    std::string error_json;
};
using HandlerResult = std::variant<Ok, OkJson, OkBuffer, Failed>;

// Outcome of a call to the extension host: the reply's JSON text (std::nullopt for an undefined
// result), or the serialized error.
using CallResult = std::expected<std::optional<std::string>, std::string>;

// The reply to a call that may carry bytes: a buffer (`ReplyOKVSBuffer`, `buffer` set), a JSON
// value (`json` set, empty for an undefined result), or the serialized error.
struct BinaryReply {
    std::optional<std::string> json;
    std::optional<Bytes> buffer;
};
using BinaryResult = std::expected<BinaryReply, std::string>;

// The error that completes a call which was cancelled (`Session::cancel`).
inline constexpr std::string_view call_cancelled = "the call was cancelled";

enum class SessionState {
    awaiting_ready,
    awaiting_initialized,
    running,
    closed,
};

// The editor side of one extension host connection, independent of any I/O: bytes read from the
// socket go into receive(), bytes to write to the socket come out of take_output(). Handlers run
// synchronously inside receive() and call().
//
// After the extension host announces itself the session sends the init data, waits for the
// extension host to confirm, and then calls the ready handler. From then on it numbers and
// acknowledges frames, acknowledges and dispatches requests from the extension host, and matches
// replies to calls made with call().
class Session {
public:
    // Returns the reply, or std::nullopt to reply later with reply().
    using RequestHandler = std::function<std::optional<HandlerResult>(const Request&)>;
    using ReplyHandler = std::function<void(CallResult)>;
    using BinaryReplyHandler = std::function<void(BinaryResult)>;
    using ReadyHandler = std::function<void()>;

    explicit Session(std::string init_data_json);

    // Requests without a handler are acknowledged and answered with an empty reply.
    void set_request_handler(RequestHandler handler);
    void set_ready_handler(ReadyHandler handler);

    // A protocol violation closes the session and is returned; later calls return the same state.
    std::expected<void, Error> receive(std::span<const std::byte> data);

    // Bytes queued for the socket since the last call.
    Bytes take_output();

    // Calls `method` of an extension host service with `args_json`, the JSON text of the argument
    // array. `on_reply` runs when the reply arrives, or immediately with an error if the session
    // is not running.
    void call(ProxyId target, std::string method, std::string args_json, ReplyHandler on_reply);

    // Names a call that can be cancelled; 0 names no call.
    using CallId = std::uint32_t;

    // Like call(), but sent as a cancellable request, so that the handler in the extension host
    // receives a cancellation token as its last argument (a handler that takes no token is
    // given none by call()). Returns the id for cancel(); 0 when the call failed at once.
    CallId call_cancellable(ProxyId target, std::string method, std::string args_json,
                            ReplyHandler on_reply);

    // Stops waiting for a call: tells the extension host to cancel it, and completes `on_reply`
    // at once with `call_cancelled`. The reply that arrives later is dropped. A handler in the
    // extension host that has no reason to stop still replies; cancelling only trips its token.
    // Does nothing for a call that has completed.
    void cancel(CallId call);
    // Like cancel(call), and `late` runs with the reply if one arrives after all, for a reply that
    // holds something in the extension host which has to be freed. It is dropped, never run, when
    // the session ends first.
    void cancel(CallId call, ReplyHandler late);

    // Calls `method` with arguments that may be buffers (`RequestMixedArgs`); the reply may be a
    // buffer. Otherwise like call().
    void call_binary(ProxyId target, std::string method, MixedArgs args,
                     BinaryReplyHandler on_reply);

    // Completes every call that has no reply yet with `reason` as its error; replies that arrive
    // later are dropped.
    void fail_pending_calls(const std::string& reason);

    // Sends the reply to a request whose handler returned std::nullopt.
    void reply(std::uint32_t req, HandlerResult result);

    // Runs `callback` once if the extension host cancels request `req`, which it can do for a
    // request that was sent with a cancellation token and has no reply yet. Cancelling does not
    // answer the request: the handler still replies, which the extension host waits for. When the
    // request is cancelled already the callback runs at once. It is forgotten when the request
    // is replied to, and never runs for a request without a token. Setting it again replaces it.
    void on_cancelled(std::uint32_t req, std::function<void()> callback);

    // Asks the extension host to shut down.
    void terminate();

    SessionState state() const {
        return state_;
    }

private:
    std::expected<void, Error> handle_frame(Frame frame);
    std::expected<void, Error> handle_payload(const Bytes& payload);
    void handle_rpc(RpcMessage message);
    void send_regular(Bytes payload);
    void send_frame(Frame frame);
    void send_rpc(const RpcMessage& message);
    std::expected<void, Error> fail(Error error);

    std::string init_data_json_;
    SessionState state_ = SessionState::awaiting_ready;
    FrameDecoder decoder_;
    Bytes output_;
    std::uint32_t last_sent_id_ = 0;
    std::uint32_t last_received_id_ = 0;
    bool needs_ack_ = false;
    std::uint32_t next_request_ = 1;
    CallId send_call(ProxyId target, std::string method, std::variant<JsonArgs, MixedArgs> args,
                     bool cancellable, BinaryReplyHandler on_reply);
    static BinaryReplyHandler json_only(ReplyHandler on_reply);

    // The requests from the extension host that carry a cancellation token and have no reply yet.
    struct CancellableRequest {
        bool cancelled = false;
        std::function<void()> on_cancelled;
    };

    std::unordered_map<std::uint32_t, BinaryReplyHandler> pending_calls_;
    // The calls that were cancelled with a handler for a reply that comes late.
    std::unordered_map<std::uint32_t, BinaryReplyHandler> late_replies_;
    std::unordered_map<std::uint32_t, CancellableRequest> cancellable_requests_;
    RequestHandler request_handler_;
    ReadyHandler ready_handler_;
};

} // namespace anvil::exthost
