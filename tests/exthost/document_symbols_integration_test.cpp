#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::DocumentSymbol;
using anvil::core::Range;
using anvil::core::RequestError;
using anvil::core::SymbolKind;
using anvil::core::Uri;
using std::chrono::milliseconds;
namespace core = anvil::core;

namespace {

struct Answer {
    bool done = false;
    int calls = 0;
    std::vector<DocumentSymbol> symbols;
    std::optional<RequestError> error;
};

// The document symbol provider of the fixture extension, asked through the real extension host.
// Needs the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealDocumentSymbols : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-symbols-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_SYMBOLS_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->language_features().set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     if (registration.document_symbols) {
                         provider_ = registration.document_symbols;
                         label_ = registration.label;
                     }
                 },
             .unregistered = {}});
        host_->commands().add_builtin("anvil.test.waiting", [this](const nlohmann::json&) {
            waiting_ = true;
            return CallResult(std::nullopt);
        });
        host_->commands().add_builtin("anvil.test.cancelled", [this](const nlohmann::json&) {
            ++cancelled_;
            return CallResult(std::nullopt);
        });
        for (const char* word : {"tree", "flat", "empty", "wait", "broken", "none"}) {
            const Uri uri = Uri::file(std::string("/symbols/") + word + ".txt");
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

    core::RequestHandle ask(const std::string& word, Answer& answer) {
        return provider_->provide_document_symbols(
            {uris_.at(word), documents_.at(word)->version()},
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

    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::map<std::string, std::shared_ptr<core::Document>> documents_;
    std::map<std::string, Uri> uris_;
    std::shared_ptr<core::DocumentSymbolProvider> provider_;
    std::string label_;
    bool waiting_ = false;
    int cancelled_ = 0;
};

} // namespace

TEST_F(RealDocumentSymbols, TheLabelOfTheProviderIsKept) {
    EXPECT_EQ(label_, "Fixture Outline");
}

TEST_F(RealDocumentSymbols, ATreeOfDocumentSymbolsComesWithItsKindsDetailsAndTags) {
    Answer answer;
    ask("tree", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_FALSE(answer.error.has_value()) << answer.error->message;
    ASSERT_EQ(answer.symbols.size(), 1u);
    const DocumentSymbol& outer = answer.symbols[0];
    EXPECT_EQ(outer.name, "Outer");
    EXPECT_EQ(outer.detail, "class");
    EXPECT_EQ(outer.kind, SymbolKind::class_);
    EXPECT_EQ(outer.range, (Range{{0, 0}, {9, 1}}));
    EXPECT_EQ(outer.selection_range, (Range{{0, 6}, {0, 11}}));
    ASSERT_EQ(outer.children.size(), 1u);
    EXPECT_EQ(outer.children[0].name, "method");
    EXPECT_EQ(outer.children[0].kind, SymbolKind::method);
    EXPECT_TRUE(outer.children[0].deprecated);
    EXPECT_FALSE(outer.deprecated);
}

TEST_F(RealDocumentSymbols, SymbolInformationBecomesATreeByContainmentWithItsContainerNames) {
    Answer answer;
    ask("flat", answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_EQ(answer.symbols.size(), 1u);
    EXPECT_EQ(answer.symbols[0].name, "Thing");
    EXPECT_EQ(answer.symbols[0].container_name, "Box");
    EXPECT_EQ(answer.symbols[0].kind, SymbolKind::function);
    ASSERT_EQ(answer.symbols[0].children.size(), 1u);
    EXPECT_EQ(answer.symbols[0].children[0].name, "inner");
    EXPECT_EQ(answer.symbols[0].children[0].container_name, "Thing");
}

TEST_F(RealDocumentSymbols, NoSymbolsAreNoSymbolsAndAProviderThatThrowsFailsTheRequest) {
    Answer empty;
    Answer none;
    Answer broken;
    ask("empty", empty);
    ask("none", none);
    ask("broken", broken);

    ASSERT_TRUE(pump_until([&] { return empty.done && none.done && broken.done; }));

    EXPECT_FALSE(empty.error.has_value());
    EXPECT_TRUE(empty.symbols.empty());
    EXPECT_FALSE(none.error.has_value());
    EXPECT_TRUE(none.symbols.empty());
    ASSERT_TRUE(broken.error.has_value());
    EXPECT_NE(broken.error->message.find("it broke"), std::string::npos);
}

TEST_F(RealDocumentSymbols, CancellingAWaitingRequestTripsTheTokenOfTheProvider) {
    Answer answer;
    const core::RequestHandle handle = ask("wait", answer);
    ASSERT_TRUE(pump_until([&] { return waiting_; }));

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    ASSERT_TRUE(pump_until([&] { return cancelled_ > 0; }));
    EXPECT_EQ(cancelled_, 1);
    EXPECT_EQ(answer.calls, 1);
}
