#include "anvil/exthost/extension_host.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

using namespace anvil::exthost;
using anvil::core::DocumentPosition;
using anvil::core::LocationLink;
using anvil::core::Range;
using anvil::core::RequestError;
using anvil::core::Uri;
using std::chrono::milliseconds;
namespace core = anvil::core;

namespace {

struct Answer {
    bool done = false;
    int calls = 0;
    std::vector<LocationLink> links;
    std::optional<RequestError> error;
};

// The definition provider of the fixture extension, asked through the real extension host. Needs
// the pinned checkout from scripts/fetch-vscode.sh and Node.js.
class RealDefinitions : public ::testing::Test {
protected:
    void SetUp() override {
        const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
        const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
        if (node.empty() || !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
            GTEST_SKIP()
                << "needs Node.js and the transpiled VS Code checkout (scripts/fetch-vscode.sh)";
        }
        storage_ = std::filesystem::temp_directory_path() /
                   ("anvil-definition-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(storage_);

        auto started = ExtensionHost::start(ExtensionHostOptions{
            .node_executable = node,
            .vscode_dir = vscode_dir,
            .extension_dirs = {ANVIL_DEFINITION_EXTENSION},
            .storage_dir = storage_,
        });
        ASSERT_TRUE(started.has_value()) << started.error().message;
        host_ = std::move(*started);
        host_->language_features().set_observer(
            {.registered =
                 [this](const LanguageProviderRegistration& registration) {
                     if (registration.definition) {
                         provider_ = registration.definition;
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
        document_ = std::make_shared<core::Document>(
            *core::Document::from_file_bytes("single link many wait broken nothing"));
        ASSERT_TRUE(host_->documents().add_document(uri_, document_).has_value());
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

    // Asks for the definition of the word that starts at the column.
    core::RequestHandle ask(std::size_t column, Answer& answer) {
        return provider_->provide_definition(
            {.resource = uri_, .version = document_->version(), .position = {0, column}},
            [&answer](std::expected<std::vector<LocationLink>, RequestError> result) {
                ++answer.calls;
                answer.done = true;
                if (result) {
                    answer.links = std::move(*result);
                } else {
                    answer.error = result.error();
                }
            });
    }

    const Uri uri_ = Uri::file("/definitions/a.txt");
    const Uri target_ = Uri::file("/definitions/target.ts");
    std::filesystem::path storage_;
    std::unique_ptr<ExtensionHost> host_;
    std::shared_ptr<core::Document> document_;
    std::shared_ptr<core::DefinitionProvider> provider_;
    bool waiting_ = false;
    int cancelled_ = 0;
};

// The columns of the words of the document.
constexpr std::size_t single_column = 0;
constexpr std::size_t link_column = 7;
constexpr std::size_t many_column = 12;
constexpr std::size_t wait_column = 17;
constexpr std::size_t broken_column = 22;
constexpr std::size_t nothing_column = 29;

} // namespace

TEST_F(RealDefinitions, ALocationIsALink) {
    Answer answer;
    ask(single_column + 2, answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    EXPECT_FALSE(answer.error.has_value());
    EXPECT_EQ(answer.links,
              (std::vector<LocationLink>{{.resource = target_, .range = {{3, 4}, {3, 10}}}}));
}

TEST_F(RealDefinitions, ALinkKeepsItsOriginAndTheSelectionOfWhatItNames) {
    Answer answer;
    ask(link_column + 1, answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    EXPECT_EQ(answer.links, (std::vector<LocationLink>{
                                {.resource = target_,
                                 .range = {{10, 0}, {10, 20}},
                                 .selection = Range{{10, 9}, {10, 13}},
                                 .origin = Range{{0, link_column}, {0, link_column + 4}}}}));
}

TEST_F(RealDefinitions, SeveralLocationsComeInTheOrderTheProviderGaveThem) {
    Answer answer;
    ask(many_column, answer);

    ASSERT_TRUE(pump_until([&] { return answer.done; }));

    ASSERT_EQ(answer.links.size(), 2u);
    EXPECT_EQ(answer.links[0].resource, target_);
    EXPECT_EQ(answer.links[1].resource, Uri::file("/definitions/other.ts"));
}

TEST_F(RealDefinitions, NoDefinitionIsNoLinkAndAProviderThatThrowsFailsTheRequest) {
    Answer none;
    ask(nothing_column, none);
    Answer failure;
    ask(broken_column, failure);

    ASSERT_TRUE(pump_until([&] { return none.done && failure.done; }));

    EXPECT_FALSE(none.error.has_value());
    EXPECT_TRUE(none.links.empty());
    ASSERT_TRUE(failure.error.has_value());
    EXPECT_EQ(failure.error->kind, RequestError::Kind::failed);
    EXPECT_NE(failure.error->message.find("it broke"), std::string::npos);
}

TEST_F(RealDefinitions, CancellingAWaitingRequestTripsTheTokenOfTheProvider) {
    Answer answer;
    const core::RequestHandle handle = ask(wait_column, answer);
    ASSERT_TRUE(pump_until([&] { return waiting_; }));
    EXPECT_FALSE(answer.done);

    handle.cancel();

    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->kind, RequestError::Kind::cancelled);
    ASSERT_TRUE(pump_until([&] { return cancelled_ > 0; }));
    EXPECT_EQ(cancelled_, 1);
    EXPECT_EQ(answer.calls, 1);
}
