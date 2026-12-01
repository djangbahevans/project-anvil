#include "anvil/exthost/extension_host.hpp"
#include "anvil/exthost/vscode_types.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using nlohmann::json;
using std::chrono::milliseconds;
namespace core = anvil::core;

namespace {

// Cancellation in both directions through the real extension host: a provider that waits for the
// token of a call, and a request that an extension cancels. Needs the pinned checkout from
// scripts/fetch-vscode.sh and Node.js; the tests skip when either is missing.
class RealCancellation : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-cancellation-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_CANCELLATION_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);

        host_->router().on(
            ProxyId::MainThreadLanguageFeatures, "$registerHoverProvider",
            [this](const Request&, const json& args) -> std::optional<HandlerResult> {
                hover_handle_ = args.at(0).get<int>();
                return Ok{};
            });
        host_->commands().add_builtin("anvil.test.providerStarted", [this](const json& args) {
            provider_started_ = true;
            started_cancelled_ = args.at(0).get<bool>();
            return CallResult(std::nullopt);
        });
        host_->commands().add_builtin("anvil.test.providerCancelled", [this](const json&) {
            ++provider_cancelled_;
            return CallResult(std::nullopt);
        });
        host_->router().on(
            ProxyId::MainThreadQuickOpen, "$show",
            [this](const Request& request, const json&) -> std::optional<HandlerResult> {
                shown_ = request;
                host_->session().on_cancelled(request.req, [this] { ++pick_cancelled_; });
                return std::nullopt;
            });

        document_ = std::make_shared<core::Document>(*core::Document::from_file_bytes("hello"));
        ASSERT_TRUE(host_->documents().add_document(uri_, document_).has_value());
        ASSERT_TRUE(pump_until([&] { return host_->state() != HostState::starting; }));
        ASSERT_EQ(host_->state(), HostState::ready) << host_->failure();
    }

    void TearDown() override {
        host_.reset();
        std::filesystem::remove_all(storage_);
    }

    template <class Done> bool pump_until(Done done) {
        const auto deadline = std::chrono::steady_clock::now() + milliseconds(30000);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            const auto pumped = host_->pump(milliseconds(20));
            if (!pumped) {
                ADD_FAILURE() << pumped.error().message;
                return false;
            }
            if (!*pumped) {
                break;
            }
        }
        return done();
    }

    void pump_for(milliseconds time) {
        const auto until = std::chrono::steady_clock::now() + time;
        while (std::chrono::steady_clock::now() < until) {
            ASSERT_TRUE(host_->pump(milliseconds(20)).has_value());
        }
    }

    const core::Uri uri_ = core::Uri::file("/cancellation/a.txt");
    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::shared_ptr<core::Document> document_;
    std::optional<int> hover_handle_;
    bool provider_started_ = false;
    bool started_cancelled_ = true;
    int provider_cancelled_ = 0;
    std::optional<Request> shown_;
    int pick_cancelled_ = 0;
};

} // namespace

TEST_F(RealCancellation, AProviderGetsTheTokenOfACallAndSeesItCancelled) {
    ASSERT_TRUE(pump_until([&] { return hover_handle_.has_value(); }));
    std::vector<CallResult> results;
    const json args = json::array(
        {*hover_handle_, uri_to_json(uri_), json{{"lineNumber", 1}, {"column", 1}}, nullptr});

    const Session::CallId call = host_->session().call_cancellable(
        ProxyId::ExtHostLanguageFeatures, "$provideHover", args.dump(),
        [&](CallResult result) { results.push_back(std::move(result)); });
    ASSERT_NE(call, 0u);
    ASSERT_TRUE(pump_until([&] { return provider_started_; }));
    EXPECT_FALSE(started_cancelled_);
    EXPECT_EQ(provider_cancelled_, 0);
    EXPECT_TRUE(results.empty());

    host_->session().cancel(call);

    ASSERT_EQ(results.size(), 1u);
    ASSERT_FALSE(results[0].has_value());
    EXPECT_EQ(results[0].error(), call_cancelled);
    ASSERT_TRUE(pump_until([&] { return provider_cancelled_ > 0; }));
    // The provider answers after it saw the cancellation; nobody waits for the reply.
    pump_for(milliseconds(300));
    EXPECT_EQ(provider_cancelled_, 1);
    EXPECT_EQ(results.size(), 1u);
}

TEST_F(RealCancellation, ARequestThatAnExtensionCancelsReachesItsHandlerWhichThenReplies) {
    std::optional<CallResult> picked;
    host_->commands().execute("anvil.cancellation.pick", "[]",
                              [&](CallResult result) { picked = std::move(result); });
    ASSERT_TRUE(pump_until([&] { return shown_.has_value(); }));
    EXPECT_TRUE(shown_->cancellable);
    EXPECT_EQ(pick_cancelled_, 0);

    std::optional<CallResult> cancelled;
    host_->commands().execute("anvil.cancellation.cancelPick", "[]",
                              [&](CallResult result) { cancelled = std::move(result); });
    ASSERT_TRUE(pump_until([&] { return pick_cancelled_ > 0; }));
    EXPECT_EQ(pick_cancelled_, 1);
    EXPECT_FALSE(picked.has_value());

    // Cancelling does not answer the request. The extension waits until the handler replies.
    host_->session().reply(shown_->req, Ok{});
    ASSERT_TRUE(pump_until([&] { return picked.has_value(); }));
    ASSERT_TRUE(picked->has_value()) << picked->error();
    EXPECT_EQ(**picked, R"("undefined")");
    EXPECT_EQ(pick_cancelled_, 1);
}
