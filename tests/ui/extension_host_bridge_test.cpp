#include "anvil/ui/extension_host_bridge.hpp"

#include <QTest>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <unistd.h>

using namespace anvil;
using nlohmann::json;

namespace {

class ExtensionHostBridgeTest : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        scratch_ = std::filesystem::temp_directory_path() /
                   ("anvil-bridge-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(scratch_);
        config_ = {node, vscode_dir, {ANVIL_CONFIGURATION_EXTENSION}, scratch_};
    }
    void TearDown() override {
        std::filesystem::remove_all(scratch_);
    }

    static core::Settings tab_size(int size) {
        return *core::Settings::from_json({{"editor.tabSize", size}});
    }

    // The tab size that an extension reads once the host that runs is ready.
    static json read_tab_size(ui::ExtensionHostBridge& bridge) {
        if (!QTest::qWaitFor([&] { return bridge.host()->state() != exthost::HostState::starting; },
                             30000)) {
            return "the host did not start";
        }
        std::optional<exthost::CallResult> result;
        bridge.host()->commands().execute("anvil.configuration.report", "[]",
                                          [&](exthost::CallResult r) { result = std::move(r); });
        if (!QTest::qWaitFor([&] { return result.has_value(); }, 30000) || !*result || !**result) {
            return "no report";
        }
        return json::parse(***result).at("tabSize");
    }

    std::filesystem::path scratch_;
    ui::ExtensionHostBridge::Config config_;
};

TEST_F(ExtensionHostBridgeTest, EveryHostStartsWithTheCurrentSettings) {
    config_.user_settings = tab_size(2);
    ui::ExtensionHostBridge bridge;
    ASSERT_TRUE(bridge.start(config_, nullptr, {}).has_value());
    EXPECT_EQ(read_tab_size(bridge), 2);

    bridge.set_settings(tab_size(6));
    ASSERT_TRUE(bridge.restart(std::nullopt).has_value());
    EXPECT_EQ(read_tab_size(bridge), 6);
}

} // namespace
