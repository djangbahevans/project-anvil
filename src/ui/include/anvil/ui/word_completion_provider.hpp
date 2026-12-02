#pragma once

#include "anvil/core/editor_settings.hpp"
#include "anvil/core/language_features.hpp"
#include "anvil/core/text.hpp"
#include "anvil/core/uri.hpp"

#include <QObject>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace anvil::ui {

// The words of the open documents as completions, as VS Code's `WordBasedCompletionItemProvider`
// gives them: the words of the edited document first, then those of the others that
// `editor.wordBasedSuggestions` names, each as an item of kind text.
//
// A request takes a snapshot of the text of each document, which costs the same whatever the size
// of the text, and finds the words on a thread of its own, so that typing never waits for a scan
// of large documents. The answer comes back on the thread that made the request. Cancelling a
// request ends it at once and stops the scan.
//
// The provider belongs to the thread that made it, and answers on that thread's event loop.
class WordCompletionProvider final : public core::CompletionProvider {
public:
    // A document as the provider sees it. The text is a snapshot that the thread can read.
    struct Source {
        core::Uri uri;
        std::string language_id;
        core::Text text;
    };

    struct Hooks {
        // The open documents, in the order that their words are offered after those of the
        // document the request is for.
        std::function<std::vector<Source>()> documents;
        std::function<const core::EditorSettings&()> settings;
        // The documents of more than this many bytes are not read, as VS Code does not sync a
        // model of more than 50 MiB to its worker.
        std::size_t max_document_bytes = 50ULL * 1024 * 1024;
        // Called on the thread of the scan before each scan; tests hold the scan with it.
        std::function<void()> before_scan = {};
    };

    explicit WordCompletionProvider(Hooks hooks);
    ~WordCompletionProvider() override;
    WordCompletionProvider(const WordCompletionProvider&) = delete;
    WordCompletionProvider& operator=(const WordCompletionProvider&) = delete;

    const std::vector<std::string>& trigger_characters() const override;

    core::RequestHandle
    provide_completion_items(const core::DocumentPosition& at,
                             const core::CompletionContext& context,
                             core::RequestCallback<core::CompletionList> done) override;

private:
    struct Request;
    struct Job;

    void scan(std::stop_token stop);

    Hooks hooks_;
    // Receives what the thread posts, on the thread of the provider. Declared before the thread,
    // which is joined first.
    QObject mailbox_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::deque<Job> jobs_;
    std::jthread thread_;
};

} // namespace anvil::ui
