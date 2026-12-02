#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::CompletionContext;
using anvil::core::CompletionItem;
using anvil::core::CompletionList;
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
    CompletionList list;
    std::optional<RequestError> error;
};

// The completion provider of the fixture extension, asked through the real extension host. Needs
// the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealCompletions : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-completions-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_COMPLETIONS_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->language_features().set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     if (registration.completion) {
                         provider_ = registration.completion;
                         handle_ = registration.handle;
                         resolves_ = registration.resolves;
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
        for (const char* word : {"items", "incomplete", "empty", "wait", "broken", "none"}) {
            const Uri uri = Uri::file(std::string("/completions/") + word + ".txt");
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
    core::RequestHandle ask(const std::string& word, Answer& answer,
                            CompletionContext context = {}) {
        return provider_->provide_completion_items(
            {uris_.at(word), documents_.at(word)->version(), {0, 8}}, context,
            [&answer](std::expected<CompletionList, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.list = std::move(*result);
                } else {
                    answer.error = result.error();
                }
            });
    }

    // What the extension host answers when asked to resolve the item of a list that it kept, which
    // is nothing once the list was released.
    std::optional<json> resolve(int list, int item) {
        bool done = false;
        std::optional<json> result;
        const json args = json::array({handle_, json::array({list, item})});
        host_->session().call_cancellable(ProxyId::ExtHostLanguageFeatures,
                                          "$resolveCompletionItem", args.dump(),
                                          [&](CallResult reply) {
                                              done = true;
                                              if (reply && *reply) {
                                                  result = json::parse(**reply);
                                              }
                                          });
        EXPECT_TRUE(pump_until([&] { return done; }));
        return result;
    }

    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::map<std::string, std::shared_ptr<core::Document>> documents_;
    std::map<std::string, Uri> uris_;
    std::shared_ptr<core::CompletionProvider> provider_;
    int handle_ = 0;
    bool resolves_ = false;
    std::vector<json> asked_;
    bool waiting_ = false;
    int cancelled_ = 0;
};

} // namespace

TEST_F(RealCompletions, TheRegistrationGivesTheTriggerCharactersAndWhetherItResolves) {
    EXPECT_EQ(provider_->trigger_characters(), (std::vector<std::string>{".", ":"}));
    EXPECT_TRUE(resolves_);
}

TEST_F(RealCompletions, TheItemsComeWithTheirFieldsAndTheRangesOfTheWordAtThePosition) {
    Answer answer;
    ask("items", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_FALSE(answer.error.has_value()) << answer.error->message;
    ASSERT_EQ(answer.list.items.size(), 4u);
    EXPECT_FALSE(answer.list.incomplete);
    EXPECT_EQ(asked_, (std::vector<json>{json::array({0, nullptr})}));

    const CompletionItem& plain = answer.list.items[0];
    EXPECT_EQ(plain.label, "console");
    EXPECT_EQ(plain.kind, 4);
    EXPECT_EQ(plain.insert_text, "console");
    EXPECT_EQ(plain.insert, (Range{{0, 6}, {0, 8}}));
    EXPECT_EQ(plain.replace, (Range{{0, 6}, {0, 10}}));

    const CompletionItem& full = answer.list.items[1];
    EXPECT_EQ(full.label, "log");
    // The numbering is that of the editor, where a function is 1 and the API's is 2.
    EXPECT_EQ(full.kind, 1);
    EXPECT_EQ(full.detail, "Function");
    EXPECT_EQ(full.sort_text, "0001");
    EXPECT_EQ(full.filter_text, std::optional<std::string>("logging"));
    EXPECT_TRUE(full.preselect);
    EXPECT_EQ(full.insert_text, "log(${1:x})");
    EXPECT_TRUE(full.snippet);
    EXPECT_EQ(full.insert, (Range{{0, 6}, {0, 7}}));
    EXPECT_EQ(full.replace, (Range{{0, 6}, {0, 7}}));

    const CompletionItem& spaced = answer.list.items[2];
    EXPECT_EQ(spaced.label, "Map");
    EXPECT_TRUE(spaced.keep_whitespace);
    EXPECT_FALSE(spaced.snippet);
    EXPECT_EQ(spaced.insert_text, "Map\n  x");
    EXPECT_EQ(spaced.insert, (Range{{0, 6}, {0, 8}}));
    EXPECT_EQ(spaced.replace, (Range{{0, 6}, {0, 10}}));
}

TEST_F(RealCompletions, TheContextTellsWhatAskedForTheItems) {
    Answer typed;
    ask("items", typed,
        {.trigger = CompletionContext::Trigger::trigger_character, .trigger_character = ":"});
    Answer again;
    ask("items", again, {.trigger = CompletionContext::Trigger::incomplete});

    ASSERT_TRUE(pump_until([&] { return typed.done && again.done; }));

    EXPECT_EQ(asked_, (std::vector<json>{json::array({1, ":"}), json::array({2, nullptr})}));
}

TEST_F(RealCompletions, AnIncompleteListSaysSo) {
    Answer answer;
    ask("incomplete", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_EQ(answer.list.items.size(), 1u);
    EXPECT_EQ(answer.list.items[0].label, "partial");
    EXPECT_TRUE(answer.list.incomplete);
}

TEST_F(RealCompletions, NoItemsAreNoItemsAndAProviderThatThrowsFailsTheRequest) {
    Answer empty;
    Answer none;
    Answer broken;
    ask("empty", empty);
    ask("none", none);
    ask("broken", broken);

    ASSERT_TRUE(pump_until([&] { return empty.done && none.done && broken.done; }));

    EXPECT_FALSE(empty.error.has_value());
    EXPECT_TRUE(empty.list.items.empty());
    EXPECT_FALSE(none.error.has_value());
    EXPECT_TRUE(none.list.items.empty());
    ASSERT_TRUE(broken.error.has_value());
    EXPECT_NE(broken.error->message.find("it broke"), std::string::npos);
}

TEST_F(RealCompletions, CancellingAWaitingRequestTripsTheTokenOfTheProvider) {
    Answer answer;
    const core::RequestHandle handle = ask("wait", answer);
    ASSERT_TRUE(pump_until([&] { return waiting_; }));

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    ASSERT_TRUE(pump_until([&] { return cancelled_ > 0; }));
    EXPECT_EQ(cancelled_, 1);
    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(answer.list.items.empty());
}

TEST_F(RealCompletions, TheExtensionHostKeepsTheListUntilTheLastCopyOfItIsGone) {
    Answer answer;
    ask("items", answer);
    ASSERT_TRUE(pump_until([&] { return answer.done; }));
    ASSERT_EQ(answer.list.items.size(), 4u);

    const auto resolved = resolve(1, 0);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ((*resolved)["c"], "resolved console");

    CompletionList copy = answer.list;
    answer.list = {};
    EXPECT_TRUE(resolve(1, 0).has_value()) << "a copy keeps it";

    copy = {};
    // The release is a call that the host serves before it serves the next one.
    EXPECT_FALSE(resolve(1, 0).has_value());
}

TEST_F(RealCompletions, TheListOfALaterRequestIsAnotherOne) {
    Answer first;
    ask("items", first);
    ASSERT_TRUE(pump_until([&] { return first.done; }));
    Answer second;
    ask("items", second);
    ASSERT_TRUE(pump_until([&] { return second.done; }));

    first.list = {};

    EXPECT_FALSE(resolve(1, 0).has_value());
    EXPECT_TRUE(resolve(2, 0).has_value());
}
