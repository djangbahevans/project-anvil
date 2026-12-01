#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::DocumentFilter;
using anvil::core::LanguageSelector;
using anvil::core::RelativePattern;
using anvil::core::score_selector;
using anvil::core::Uri;
using std::chrono::milliseconds;

namespace {

// The providers that the language features fixture registers, followed through the real extension
// host. Needs the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealLanguageFeatures : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-language-features-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_LANGUAGE_FEATURES_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->language_features().set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     registered_.push_back(registration);
                 },
             .unregistered = [this](int handle) { unregistered_.push_back(handle); }});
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

    void run(const std::string& command, const std::string& args = "[]") {
        std::optional<CallResult> result;
        host_->commands().execute("anvil.languages." + command, args,
                                  [&](CallResult r) { result = std::move(r); });
        ASSERT_TRUE(pump_until([&] { return result.has_value(); })) << command;
        ASSERT_TRUE(result->has_value()) << result->error();
    }

    // The `index`th registration of the feature.
    const LanguageProviderRegistration& of(LanguageFeature feature, std::size_t index = 0) const {
        std::size_t seen = 0;
        for (const LanguageProviderRegistration& registration : registered_) {
            if (registration.feature == feature && seen++ == index) {
                return registration;
            }
        }
        ADD_FAILURE() << "no such registration";
        return registered_.front();
    }

    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::vector<LanguageProviderRegistration> registered_;
    std::vector<int> unregistered_;
};

} // namespace

TEST_F(RealLanguageFeatures, TheProvidersOfAnExtensionAreKeptWithTheirSelectors) {
    run("register");
    ASSERT_TRUE(pump_until([&] { return registered_.size() == 5; }));

    EXPECT_EQ(of(LanguageFeature::hover).selector,
              (LanguageSelector{{.language = "typescript"},
                                {.scheme = "file", .pattern = std::string("**/*.ts")}}));
    EXPECT_EQ(of(LanguageFeature::definition).selector, (LanguageSelector{{.language = "python"}}));
    const LanguageProviderRegistration& symbols = of(LanguageFeature::document_symbols);
    EXPECT_EQ(symbols.selector, (LanguageSelector{{.pattern = RelativePattern{"/work", "*.py"}}}));
    EXPECT_EQ(symbols.label, "Fixture Symbols");
    const LanguageProviderRegistration& completion = of(LanguageFeature::completion);
    EXPECT_EQ(completion.selector, (LanguageSelector{{.language = "*"}}));
    EXPECT_EQ(completion.trigger_characters, (std::vector<std::string>{".", ":"}));
    EXPECT_TRUE(completion.resolves);
    EXPECT_FALSE(of(LanguageFeature::completion, 1).resolves);
    EXPECT_TRUE(of(LanguageFeature::completion, 1).trigger_characters.empty());

    EXPECT_EQ(host_->language_features().registrations().size(), 5u);
    const Uri script = Uri::file("/work/a.py");
    EXPECT_EQ(score_selector(symbols.selector, {script, "python", true}), 10);
    EXPECT_EQ(score_selector(completion.selector, {script, "python", true}), 5);
}

TEST_F(RealLanguageFeatures, DisposingAProviderWithdrawsItsRegistration) {
    run("register");
    ASSERT_TRUE(pump_until([&] { return registered_.size() == 5; }));
    const int hover = of(LanguageFeature::hover).handle;
    const int symbols = of(LanguageFeature::document_symbols).handle;

    run("dispose", R"(["hover"])");
    ASSERT_TRUE(pump_until([&] { return !unregistered_.empty(); }));

    EXPECT_EQ(unregistered_, (std::vector<int>{hover}));
    EXPECT_EQ(host_->language_features().find(hover), nullptr);
    EXPECT_NE(host_->language_features().find(symbols), nullptr);
    EXPECT_EQ(host_->language_features().registrations().size(), 4u);

    run("dispose", R"(["symbols"])");
    ASSERT_TRUE(pump_until([&] { return unregistered_.size() == 2; }));
    EXPECT_EQ(unregistered_[1], symbols);
}

TEST_F(RealLanguageFeatures, ACodeLensProviderIsAcceptedAndNotKept) {
    run("register");
    ASSERT_TRUE(pump_until([&] { return registered_.size() == 5; }));
    EXPECT_TRUE(host_->unhandled_requests().contains(
        "MainThreadLanguageFeatures.$registerCodeLensSupport"));
}

TEST_F(RealLanguageFeatures, AbandoningTheHostWithdrawsEveryRegistration) {
    run("register");
    ASSERT_TRUE(pump_until([&] { return registered_.size() == 5; }));

    host_->abandon("the extension host restarted");

    EXPECT_TRUE(host_->language_features().registrations().empty());
    EXPECT_EQ(unregistered_.size(), 5u);
}
