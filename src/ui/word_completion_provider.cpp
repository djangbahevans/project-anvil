#include "anvil/ui/word_completion_provider.hpp"

#include "anvil/core/editing.hpp"
#include "anvil/core/words.hpp"

#include <QMetaObject>
#include <algorithm>
#include <memory>

namespace anvil::ui {
namespace {

// The number of VS Code's `CompletionItemKind.Text` in its internal numbering.
constexpr int text_kind = 18;

} // namespace

struct WordCompletionProvider::Request {
    core::RequestCallback<core::CompletionList> done;
    std::stop_source stop;
    core::Range insert;
    core::Range replace;
};

struct WordCompletionProvider::Job {
    std::vector<core::Text> texts;
    std::string leading_word;
    std::shared_ptr<Request> request;
};

WordCompletionProvider::WordCompletionProvider(Hooks hooks) : hooks_(std::move(hooks)) {}

WordCompletionProvider::~WordCompletionProvider() {
    thread_.request_stop();
}

const std::vector<std::string>& WordCompletionProvider::trigger_characters() const {
    static const std::vector<std::string> none;
    return none;
}

core::RequestHandle
WordCompletionProvider::provide_completion_items(const core::DocumentPosition& at,
                                                 const core::CompletionContext&,
                                                 core::RequestCallback<core::CompletionList> done) {
    const core::WordBasedSuggestions mode = hooks_.settings().word_based_suggestions;
    if (mode == core::WordBasedSuggestions::off) {
        done(core::CompletionList{});
        return {};
    }

    std::vector<Source> sources = hooks_.documents();
    const auto edited = std::ranges::find_if(
        sources, [&](const Source& source) { return source.uri == at.resource; });
    if (edited == sources.end() || edited->text.size() > hooks_.max_document_bytes) {
        done(core::CompletionList{});
        return {};
    }

    auto request = std::make_shared<Request>();
    const core::Text& text = edited->text;
    const std::size_t caret = text.offset_at(at.position);
    std::string leading_word;
    std::size_t word_start = caret;
    std::size_t word_end = caret;
    if (const auto word = core::word_at(text, caret)) {
        word_start = word->start();
        word_end = word->end();
        leading_word = text.slice(word_start, word_end - word_start);
    }
    request->insert = {text.position_at(word_start), text.position_at(caret)};
    request->replace = {text.position_at(word_start), text.position_at(word_end)};
    request->done = std::move(done);

    Job job{.texts = {text}, .leading_word = std::move(leading_word), .request = request};
    if (mode != core::WordBasedSuggestions::current_document) {
        for (const Source& source : sources) {
            if (&source == &*edited || source.text.size() > hooks_.max_document_bytes) {
                continue;
            }
            if (mode == core::WordBasedSuggestions::all_documents ||
                source.language_id == edited->language_id) {
                job.texts.push_back(source.text);
            }
        }
    }

    {
        const std::lock_guard lock(mutex_);
        jobs_.push_back(std::move(job));
    }
    if (!thread_.joinable()) {
        thread_ = std::jthread([this](std::stop_token stop) { scan(stop); });
    }
    wake_.notify_one();

    return core::RequestHandle([request] {
        request->stop.request_stop();
        if (auto done = std::exchange(request->done, nullptr)) {
            done(std::unexpected(core::RequestError::cancelled()));
        }
    });
}

void WordCompletionProvider::scan(std::stop_token stop) {
    std::unique_lock lock(mutex_);
    while (true) {
        wake_.wait(lock, stop, [this] { return !jobs_.empty(); });
        if (stop.stop_requested()) {
            return;
        }
        Job job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();

        if (hooks_.before_scan) {
            hooks_.before_scan();
        }
        const std::shared_ptr<Request>& request = job.request;
        const std::stop_callback stop_with_provider(stop,
                                                    [&request] { request->stop.request_stop(); });
        std::vector<std::string> words = core::find_words(
            job.texts, job.leading_word, core::max_suggested_words, request->stop.get_token());
        if (!request->stop.stop_requested()) {
            auto list = std::make_shared<core::CompletionList>();
            list->items.reserve(words.size());
            for (std::string& word : words) {
                list->items.push_back({.label = word,
                                       .kind = text_kind,
                                       .sort_text = word,
                                       .insert_text = std::move(word),
                                       .insert = request->insert,
                                       .replace = request->replace});
            }
            QMetaObject::invokeMethod(
                &mailbox_,
                [request, list] {
                    if (auto done = std::exchange(request->done, nullptr)) {
                        done(std::move(*list));
                    }
                },
                Qt::QueuedConnection);
        }
        lock.lock();
    }
}

} // namespace anvil::ui
