#include "anvil/ui/word_completion_provider.hpp"

#include <QCoreApplication>
#include <QTest>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <optional>
#include <thread>

using namespace anvil;
using ui::WordCompletionProvider;

namespace {

core::Text text_of(std::string_view content) {
    return *core::Text::from_utf8(content);
}

core::Uri uri(const char* name) {
    return core::Uri::file(std::filesystem::path("/words") / name);
}

class WordCompletionProviderTest : public ::testing::Test {
protected:
    void add(const char* name, std::string_view content, std::string language = "plaintext") {
        sources_.push_back({uri(name), std::move(language), text_of(content)});
    }
    void use(const std::string& setting) {
        const auto parsed =
            core::Settings::parse(R"j({"editor.wordBasedSuggestions": ")j" + setting + R"j("})j");
        settings_ = *core::EditorSettings::from_settings(*parsed, {});
    }

    std::unique_ptr<WordCompletionProvider> provider() {
        return std::make_unique<WordCompletionProvider>(WordCompletionProvider::Hooks{
            .documents = [this] { return sources_; },
            .settings = [this]() -> const core::EditorSettings& { return settings_; },
            .max_document_bytes = max_bytes_,
            .before_scan =
                [this] {
                    ++scans_;
                    while (held_) {
                        std::this_thread::yield();
                    }
                }});
    }

    struct Answer {
        std::optional<std::expected<core::CompletionList, core::RequestError>> result;
        int calls = 0;
    };

    core::RequestHandle ask(WordCompletionProvider& provider, const char* name,
                            core::Position position, Answer& answer) {
        const core::CompletionContext context;
        return provider.provide_completion_items(
            {uri(name), 1, position}, context,
            [&answer](std::expected<core::CompletionList, core::RequestError> result) {
                ++answer.calls;
                answer.result = std::move(result);
            });
    }

    bool wait_for(Answer& answer) {
        return QTest::qWaitFor([&] { return answer.calls > 0; }, 5000);
    }

    std::vector<std::string> labels(const Answer& answer) {
        std::vector<std::string> found;
        if (answer.result && *answer.result) {
            for (const core::CompletionItem& item : (*answer.result)->items) {
                found.push_back(item.label);
            }
        }
        return found;
    }

    using Labels = std::vector<std::string>;

    std::vector<WordCompletionProvider::Source> sources_;
    core::EditorSettings settings_ = core::EditorSettings{};
    std::size_t max_bytes_ = 50ULL * 1024 * 1024;
    std::atomic<bool> held_ = false;
    std::atomic<int> scans_ = 0;
};

} // namespace

TEST_F(WordCompletionProviderTest, TheWordsOfTheDocumentAreItemsOfKindTextAtTheWordTheCaretIsIn) {
    add("a.txt", "alpha beta alphabet\nal");
    const auto words = provider();
    Answer answer;

    ask(*words, "a.txt", {1, 2}, answer);
    ASSERT_TRUE(wait_for(answer));

    ASSERT_TRUE(answer.result->has_value());
    const core::CompletionList& list = **answer.result;
    EXPECT_FALSE(list.incomplete);
    EXPECT_EQ(labels(answer), (Labels{"alpha", "beta", "alphabet"}));
    for (const core::CompletionItem& item : list.items) {
        EXPECT_EQ(item.kind, 18);
        EXPECT_EQ(item.insert_text, item.label);
        EXPECT_EQ(item.sort_text, item.label);
        EXPECT_EQ(item.insert, (core::Range{{1, 0}, {1, 2}}));
        EXPECT_EQ(item.replace, (core::Range{{1, 0}, {1, 2}}));
    }
    EXPECT_TRUE(words->trigger_characters().empty());
}

TEST_F(WordCompletionProviderTest, TheReplaceRangeReachesTheEndOfTheWordAndTheWordItselfIsLeftOut) {
    add("a.txt", "foo foobar fox");
    const auto words = provider();
    Answer answer;

    ask(*words, "a.txt", {0, 2}, answer);
    ASSERT_TRUE(wait_for(answer));

    EXPECT_EQ(labels(answer), (Labels{"foobar", "fox"}));
    const core::CompletionItem& item = (**answer.result).items.front();
    EXPECT_EQ(item.insert, (core::Range{{0, 0}, {0, 2}}));
    EXPECT_EQ(item.replace, (core::Range{{0, 0}, {0, 3}}));
}

TEST_F(WordCompletionProviderTest, ACaretOutsideAWordHasEmptyRanges) {
    add("a.txt", "alpha  beta");
    const auto words = provider();
    Answer answer;

    ask(*words, "a.txt", {0, 6}, answer);
    ASSERT_TRUE(wait_for(answer));

    EXPECT_EQ(labels(answer), (Labels{"alpha", "beta"}));
    const core::CompletionItem& item = (**answer.result).items.front();
    EXPECT_EQ(item.insert, (core::Range{{0, 6}, {0, 6}}));
    EXPECT_EQ(item.replace, item.insert);
}

TEST_F(WordCompletionProviderTest, TheEditedDocumentComesFirstAndMatchingDocumentsFollow) {
    add("a.txt", "one two\n", "x");
    add("b.txt", "three one four\n", "x");
    add("c.txt", "other\n", "y");
    add("d.txt", "five\n", "x");
    const auto words = provider();
    Answer answer;

    ask(*words, "b.txt", {1, 0}, answer);
    ASSERT_TRUE(wait_for(answer));

    EXPECT_EQ(labels(answer), (Labels{"three", "one", "four", "two", "five"}));
}

TEST_F(WordCompletionProviderTest, TheSettingChoosesTheDocumentsTheWordsComeFrom) {
    add("a.txt", "one\n", "x");
    add("b.txt", "two\n", "x");
    add("c.txt", "three\n", "y");
    const struct {
        const char* setting;
        Labels expected;
    } cases[] = {
        {"off", {}},
        {"currentDocument", {"one"}},
        {"matchingDocuments", {"one", "two"}},
        {"offWithInlineSuggestions", {"one", "two"}},
        {"allDocuments", {"one", "two", "three"}},
    };
    for (const auto& [setting, expected] : cases) {
        use(setting);
        const auto words = provider();
        Answer answer;
        ask(*words, "a.txt", {1, 0}, answer);
        ASSERT_TRUE(wait_for(answer)) << setting;
        EXPECT_EQ(labels(answer), expected) << setting;
    }
}

TEST_F(WordCompletionProviderTest, TheSettingIsReadWhenTheRequestIsMade) {
    add("a.txt", "one\n", "x");
    add("b.txt", "two\n", "x");
    const auto words = provider();
    use("currentDocument");
    {
        Answer answer;
        ask(*words, "a.txt", {1, 0}, answer);
        ASSERT_TRUE(wait_for(answer));
        EXPECT_EQ(labels(answer), (Labels{"one"}));
    }
    use("matchingDocuments");
    Answer answer;
    ask(*words, "a.txt", {1, 0}, answer);
    ASSERT_TRUE(wait_for(answer));
    EXPECT_EQ(labels(answer), (Labels{"one", "two"}));
}

TEST_F(WordCompletionProviderTest, ADocumentThatIsTooLargeIsSkipped) {
    add("a.txt", "one\n", "x");
    add("b.txt", "two three four\n", "x");
    max_bytes_ = 10;
    const auto words = provider();
    Answer answer;

    ask(*words, "a.txt", {1, 0}, answer);
    ASSERT_TRUE(wait_for(answer));
    EXPECT_EQ(labels(answer), (Labels{"one"}));

    Answer large;
    ask(*words, "b.txt", {1, 0}, large);
    ASSERT_TRUE(wait_for(large));
    EXPECT_TRUE(labels(large).empty()) << "nothing is read of a document that is too large";
}

TEST_F(WordCompletionProviderTest, ADocumentThatIsNotOpenGivesNoWords) {
    add("a.txt", "one");
    const auto words = provider();
    Answer answer;

    ask(*words, "missing.txt", {0, 0}, answer);
    ASSERT_TRUE(wait_for(answer));

    EXPECT_TRUE(labels(answer).empty());
}

TEST_F(WordCompletionProviderTest, TheRequestReturnsBeforeTheScanAnswersOnTheThreadOfTheCaller) {
    add("a.txt", "one two\n");
    held_ = true;
    const auto words = provider();
    Answer answer;

    ask(*words, "a.txt", {1, 0}, answer);
    QCoreApplication::processEvents();

    EXPECT_EQ(answer.calls, 0) << "the scan is held, and the request is not waiting for it";
    ASSERT_TRUE(QTest::qWaitFor([&] { return scans_ == 1; }, 5000));
    held_ = false;
    ASSERT_TRUE(wait_for(answer));
    EXPECT_EQ(answer.calls, 1);
    EXPECT_EQ(labels(answer), (Labels{"one", "two"}));
}

TEST_F(WordCompletionProviderTest, TheRequestCostsTheSameWhateverTheSizeOfTheDocuments) {
    const auto time_request = [&](const std::string& content, int documents) {
        sources_.clear();
        for (int i = 0; i < documents; ++i) {
            add(("d" + std::to_string(i) + ".txt").c_str(), content, "x");
        }
        held_ = true;
        const auto words = provider();
        auto best = std::chrono::steady_clock::duration::max();
        std::vector<Answer> answers(5);
        for (Answer& answer : answers) {
            const auto start = std::chrono::steady_clock::now();
            const core::RequestHandle handle = ask(*words, "d0.txt", {0, 0}, answer);
            best = std::min(best, std::chrono::steady_clock::now() - start);
            handle.cancel();
        }
        held_ = false;
        return best;
    };
    std::string large;
    for (int i = 0; i < 400000; ++i) {
        large += "word" + std::to_string(i) + " ";
    }

    const auto small = time_request("one two ", 3);
    const auto big = time_request(large, 3);

    EXPECT_LT(big, small * 5 + std::chrono::milliseconds(5))
        << "small: " << std::chrono::duration_cast<std::chrono::microseconds>(small).count()
        << " us, large: " << std::chrono::duration_cast<std::chrono::microseconds>(big).count()
        << " us";
}

TEST_F(WordCompletionProviderTest, CancellingEndsTheRequestAtOnceAndTheAnswerIsDropped) {
    add("a.txt", "one two\n");
    held_ = true;
    const auto words = provider();
    Answer answer;

    const core::RequestHandle handle = ask(*words, "a.txt", {1, 0}, answer);
    ASSERT_TRUE(QTest::qWaitFor([&] { return scans_ == 1; }, 5000));
    handle.cancel();

    ASSERT_EQ(answer.calls, 1);
    ASSERT_FALSE(answer.result->has_value());
    EXPECT_EQ(answer.result->error().kind, core::RequestError::Kind::cancelled);

    held_ = false;
    Answer next;
    ask(*words, "a.txt", {1, 0}, next);
    ASSERT_TRUE(wait_for(next));
    EXPECT_EQ(answer.calls, 1) << "what the scan found for the cancelled request is dropped";
    EXPECT_EQ(labels(next), (Labels{"one", "two"}));
    handle.cancel();
    EXPECT_EQ(answer.calls, 1) << "and cancelling again does nothing";
}

TEST_F(WordCompletionProviderTest, CancellingAfterTheAnswerDoesNothing) {
    add("a.txt", "one");
    const auto words = provider();
    Answer answer;

    const core::RequestHandle handle = ask(*words, "a.txt", {0, 0}, answer);
    ASSERT_TRUE(wait_for(answer));
    handle.cancel();

    EXPECT_EQ(answer.calls, 1);
    EXPECT_TRUE(answer.result->has_value());
}

TEST_F(WordCompletionProviderTest, TheProviderCanBeDestroyedWhileAScanIsHeld) {
    add("a.txt", "one two");
    held_ = true;
    auto words = provider();
    Answer answer;
    ask(*words, "a.txt", {0, 0}, answer);
    ASSERT_TRUE(QTest::qWaitFor([&] { return scans_ == 1; }, 5000));

    std::thread release([this] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        held_ = false;
    });
    words.reset();
    release.join();
    QCoreApplication::processEvents();

    EXPECT_EQ(answer.calls, 0) << "a request that was never answered is left alone";
}
