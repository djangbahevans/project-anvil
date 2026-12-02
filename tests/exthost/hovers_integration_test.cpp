#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::Hover;
using anvil::core::Range;
using anvil::core::RequestError;
using anvil::core::Uri;
using nlohmann::json;
using std::chrono::milliseconds;
namespace core = anvil::core;

namespace {

struct Answer {
    bool done = false;
    int calls = 0;
    Hover hover;
    std::optional<RequestError> error;
};

// The completion provider of the fixture extension, asked through the real extension host. Needs
// the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealHovers : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-hovers-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_HOVERS_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->language_features().set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     if (registration.hover) {
                         provider_ = registration.hover;
                         handle_ = registration.handle;
                     }
                 },
             .unregistered = {}});
        host_->commands().add_builtin("anvil.test.asked", [this](const json& args) {
            asked_.push_back(args);
            return CallResult(std::nullopt);
        });
        host_->commands().add_builtin("anvil.test.waiting", [this](const json&) {
            waiting_ = true;
            return CallResult(std::nullopt);
        });
        host_->commands().add_builtin("anvil.test.cancelled", [this](const json&) {
            ++cancelled_;
            return CallResult(std::nullopt);
        });
        for (const char* word : {"words", "ranged", "empty", "wait", "broken", "none"}) {
            const Uri uri = Uri::file(std::string("/hovers/") + word + ".txt");
            documents_[word] = std::make_shared<core::Document>(
                *core::Document::from_file_bytes(std::string(word) + " text\nmore\n"));
            ASSERT_TRUE(host_->documents().add_document(uri, documents_[word]).has_value());
            uris_[word] = uri;
        }
        ASSERT_TRUE(pump_until([&] { return host_->state() != HostState::starting; }));
        ASSERT_EQ(host_->state(), HostState::ready) << host_->failure();
        ASSERT_TRUE(pump_until([&] { return provider_ != nullptr; }));
    }

    void TearDown() override {
        host_.reset();
        std::filesystem::remove_all(storage_);
    }

    template <class Done> bool pump_until(Done done) {
        const auto deadline = std::chrono::steady_clock::now() + milliseconds(30000);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            const auto pumped = host_->pump(milliseconds(20));
            if (!pumped || !*pumped) {
                break;
            }
        }
        return done();
    }

    // Asks at column 8 of the first line, which is in the word `text` that starts at column 6.
    core::RequestHandle ask(const std::string& word, Answer& answer) {
        return provider_->provide_hover({uris_.at(word), documents_.at(word)->version(), {0, 8}},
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

    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::map<std::string, std::shared_ptr<core::Document>> documents_;
    std::map<std::string, Uri> uris_;
    std::shared_ptr<core::HoverProvider> provider_;
    int handle_ = 0;
    std::vector<json> asked_;
    bool waiting_ = false;
    int cancelled_ = 0;
};

} // namespace

TEST_F(RealHovers, TheContentsAreTheMarkdownOfEachPartInTheOrderGiven) {
    Answer answer;
    ask("words", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_FALSE(answer.error.has_value()) << answer.error->message;
    EXPECT_EQ(answer.hover.contents,
              (std::vector<std::string>{"**bold** and `code`", "```ts\nlet a: number\n```\n",
                                        "plain *text*"}));
    EXPECT_EQ(asked_, (std::vector<json>{json::array({0, 8})}));
}

TEST_F(RealHovers, WithoutARangeTheWordAtThePositionIsGiven) {
    Answer answer;
    ask("words", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    EXPECT_EQ(answer.hover.range, (core::Range{{0, 6}, {0, 10}}));
}

TEST_F(RealHovers, ARangeOfTheProviderIsKept) {
    Answer answer;
    ask("ranged", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    EXPECT_EQ(answer.hover.contents, (std::vector<std::string>{"with a range"}));
    EXPECT_EQ(answer.hover.range, (core::Range{{0, 1}, {0, 3}}));
}

TEST_F(RealHovers, NothingToSayIsNoContentsAndAProviderThatThrowsFailsTheRequest) {
    Answer empty;
    Answer none;
    Answer broken;
    ask("empty", empty);
    ask("none", none);
    ask("broken", broken);

    ASSERT_TRUE(pump_until([&] { return empty.done && none.done && broken.done; }));

    EXPECT_FALSE(empty.error.has_value());
    EXPECT_TRUE(empty.hover.contents.empty());
    EXPECT_FALSE(none.error.has_value());
    EXPECT_TRUE(none.hover.contents.empty());
    ASSERT_TRUE(broken.error.has_value());
    EXPECT_NE(broken.error->message.find("it broke"), std::string::npos);
}

TEST_F(RealHovers, CancellingAWaitingRequestTripsTheTokenOfTheProvider) {
    Answer answer;
    const core::RequestHandle handle = ask("wait", answer);
    ASSERT_TRUE(pump_until([&] { return waiting_; }));

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    ASSERT_TRUE(pump_until([&] { return cancelled_ > 0; }));
    EXPECT_EQ(cancelled_, 1);
    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(answer.hover.contents.empty());
}

TEST_F(RealHovers, FreeingAHoverLeavesTheHostServingTheNextRequest) {
    Answer answer;
    ask("words", answer);
    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    answer.hover = {};
    Answer again;
    ask("words", again);

    ASSERT_TRUE(pump_until([&] { return again.done; }));
    EXPECT_EQ(again.hover.contents.size(), 3u);
    EXPECT_EQ(host_->state(), HostState::ready);
}
