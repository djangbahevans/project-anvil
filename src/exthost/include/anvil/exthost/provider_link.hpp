#pragma once

#include "anvil/core/language_features.hpp"
#include "anvil/exthost/proxy_ids.hpp"
#include "anvil/exthost/session.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace anvil::exthost {

// The connection that the providers of an extension host call through. A provider outlives the
// host that made it while a request to it is in flight, so the owner of the connection closes it
// before the session goes, and a closed link fails a request and cancels nothing.
class ProviderLink {
public:
    explicit ProviderLink(Session& session) : session_(&session) {}

    Session* session() const {
        return session_;
    }
    void close() {
        session_ = nullptr;
    }

private:
    Session* session_;
};

// A call that ended without a reply as the error of a request: cancelled, or failed with the
// message of the error that the extension host serialized, or the text as it came.
inline core::RequestError request_error_of(const std::string& error) {
    if (error == call_cancelled) {
        return core::RequestError::cancelled();
    }
    const nlohmann::json parsed = nlohmann::json::parse(error, nullptr, false);
    if (parsed.is_object() && parsed.contains("message") && parsed["message"].is_string()) {
        return core::RequestError::failed(parsed["message"].get<std::string>());
    }
    return core::RequestError::failed(error);
}

// Calls `method` of `ExtHostLanguageFeatures` as a cancellable request, and answers `done` with
// what `read` makes of the JSON of the reply. A reply of undefined or null is a result of nothing,
// which is `Result{}`; `read` gives the message of a reply that it cannot read. Cancelling the
// handle cancels the call, which runs `done` at once; a link that is closed fails the request.
// `late` is for a result that holds something in the extension host: it runs with the JSON of a
// reply that arrives after the call was cancelled, which `done` never sees, so that what the reply
// holds can be freed.
template <class Result>
core::RequestHandle
call_provider(const std::shared_ptr<ProviderLink>& link, std::string method, std::string args_json,
              std::function<std::expected<Result, std::string>(const nlohmann::json&)> read,
              core::RequestCallback<Result> done,
              std::function<void(const nlohmann::json&)> late = {}) {
    Session* session = link->session();
    if (!session) {
        done(std::unexpected(core::RequestError::failed("the extension host is not running")));
        return {};
    }
    const Session::CallId call = session->call_cancellable(
        ProxyId::ExtHostLanguageFeatures, std::move(method), std::move(args_json),
        [read = std::move(read), done = std::move(done)](CallResult reply) {
            if (!reply) {
                done(std::unexpected(request_error_of(reply.error())));
                return;
            }
            if (!*reply) {
                done(Result{});
                return;
            }
            const nlohmann::json parsed = nlohmann::json::parse(**reply, nullptr, false);
            if (parsed.is_null()) {
                done(Result{});
                return;
            }
            auto result = read(parsed);
            if (!result) {
                done(std::unexpected(core::RequestError::failed(std::move(result.error()))));
                return;
            }
            done(std::move(*result));
        });
    return core::RequestHandle([link, call, late = std::move(late)] {
        Session* session = link->session();
        if (!session) {
            return;
        }
        if (!late) {
            session->cancel(call);
            return;
        }
        session->cancel(call, [late](CallResult reply) {
            if (!reply || !*reply) {
                return;
            }
            const nlohmann::json parsed = nlohmann::json::parse(**reply, nullptr, false);
            if (!parsed.is_null() && !parsed.is_discarded()) {
                late(parsed);
            }
        });
    });
}

} // namespace anvil::exthost
