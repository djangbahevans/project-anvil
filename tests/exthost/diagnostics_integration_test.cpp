#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::Diagnostic;
using anvil::core::DiagnosticSeverity;
using anvil::core::DiagnosticStore;
using anvil::core::Range;
using anvil::core::Uri;
using std::chrono::milliseconds;

namespace {

// The collection of the diagnostics fixture, followed into a store through the real extension
// host. Needs the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealDiagnostics : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-diagnostics-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_DIAGNOSTICS_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->diagnostics().set_observer(
            {.changed =
                 [this](const std::string& owner, std::vector<DiagnosticStore::Report> reports) {
                     store_.report("host", owner, std::move(reports));
                 },
             .cleared = [this](const std::string& owner) { store_.clear("host", owner); }});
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
            const auto pumped = host_->pump(milliseconds(50));
            if (!pumped || !*pumped) {
                break;
            }
        }
        return done();
    }

    void run(const std::string& command) {
        std::optional<CallResult> result;
        host_->commands().execute("anvil.diagnostics." + command, R"(["/first","/second"])",
                                  [&](CallResult r) { result = std::move(r); });
        ASSERT_TRUE(pump_until([&] { return result.has_value(); })) << command;
        ASSERT_TRUE(result->has_value()) << result->error();
    }

    const Uri first_ = Uri::file("/first");
    const Uri second_ = Uri::file("/second");
    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    DiagnosticStore store_;
};

} // namespace

TEST_F(RealDiagnostics, ACollectionIsFollowedThroughSetChangeDeleteAndClear) {
    run("set");
    ASSERT_TRUE(pump_until([&] { return store_.of(first_).size() == 2; }));
    const auto reported = store_.of(first_);
    EXPECT_EQ(reported[0], (Diagnostic{.range = Range{{2, 1}, {2, 4}},
                                       .severity = DiagnosticSeverity::warning,
                                       .message = "full",
                                       .source = "fixture-source",
                                       .code = "42",
                                       .code_target = "https://example.org/rule",
                                       .unnecessary = true,
                                       .deprecated = true}));
    EXPECT_EQ(reported[1].severity, DiagnosticSeverity::error);
    ASSERT_EQ(store_.of(second_).size(), 1u);
    EXPECT_EQ(store_.of(second_)[0].severity, DiagnosticSeverity::hint);
    EXPECT_EQ(store_.counts(), (DiagnosticStore::Counts{.errors = 1, .warnings = 1}));

    run("wholeLine");
    ASSERT_TRUE(pump_until([&] { return store_.of(first_).size() == 1; }));
    EXPECT_EQ(store_.of(first_)[0].range, (Range{{1, 0}, {1, anvil::core::end_of_line_column}}));

    run("change");
    ASSERT_TRUE(pump_until([&] {
        return store_.of(first_).size() == 1 && store_.of(first_)[0].message == "changed";
    }));
    EXPECT_EQ(store_.of(first_)[0].severity, DiagnosticSeverity::information);
    EXPECT_EQ(store_.of(second_).size(), 1u);

    run("delete");
    ASSERT_TRUE(pump_until([&] { return store_.of(first_).empty(); }));
    EXPECT_EQ(store_.of(second_).size(), 1u);

    run("set");
    ASSERT_TRUE(pump_until([&] { return !store_.of(first_).empty(); }));
    run("clear");
    ASSERT_TRUE(
        pump_until([&] { return store_.of(first_).empty() && store_.of(second_).empty(); }));
    EXPECT_EQ(store_.counts(), DiagnosticStore::Counts{});
}
