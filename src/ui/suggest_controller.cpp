#include "anvil/ui/suggest_controller.hpp"

#include "anvil/core/editing.hpp"
#include "anvil/core/string_content.hpp"
#include "anvil/ui/editor_view.hpp"

#include <QTimer>
#include <algorithm>
#include <charconv>

namespace anvil::ui {
namespace {

bool is_number(std::string_view word) {
    double value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
    return error == std::errc() && end == word.data() + word.size();
}

bool names(const core::CompletionProvider& provider, const std::string& character) {
    const std::vector<std::string>& characters = provider.trigger_characters();
    return std::ranges::find(characters, character) != characters.end();
}

} // namespace

SuggestController::SuggestController(SuggestWidget& widget, Hooks hooks, QObject* parent)
    : QObject(parent), widget_(widget), hooks_(std::move(hooks)) {
    connect(&widget_, &SuggestWidget::accepted, this,
            [this](std::size_t suggestion) { accept(suggestion); });
    connect(&widget_, &SuggestWidget::dismissed, this, [this] {
        if (!reopening_) {
            end_session();
        }
    });
}

SuggestController::~SuggestController() {
    request_.cancel();
    refresh_request_.cancel();
}

void SuggestController::trigger(EditorView& view) {
    if (view.snippet_choice()) {
        show_choices(view);
    } else {
        start(view, {}, true);
    }
}

void SuggestController::show_choices(EditorView& view) {
    const QPointer<EditorView> guard = &view;
    const auto document = view.document();
    const auto choice = view.snippet_choice();
    if (!choice) {
        if (choices_) {
            widget_.dismiss();
        }
        return;
    }
    // Acceptance closes the current list after its handlers return.
    QTimer::singleShot(0, this, [this, guard, document, choice] {
        if (!guard || !guard->hasFocus() || guard->document() != document ||
            guard->snippet_choice() != choice) {
            return;
        }
        widget_.dismiss();
        const core::RequestHandle previous = std::move(request_);
        request_ = {};
        asking_ = false;
        previous.cancel();
        end_session();
        view_ = guard;
        document_ = document;
        choices_ = true;
        std::vector<Suggestion> suggestions;
        for (const std::string& option : choice->options) {
            Suggestion suggestion;
            suggestion.item.label = option;
            suggestions.push_back(std::move(suggestion));
        }
        reopening_ = true;
        widget_.open(*guard, std::move(suggestions), true);
        reopening_ = false;
    });
}

void SuggestController::typed(EditorView& view, const QString& text) {
    const std::shared_ptr<core::Document>& document = view.document();
    const std::optional<core::Uri> uri = document ? hooks_.uri_of(document) : std::nullopt;
    if (!uri) {
        return;
    }
    if (view.snippet_choice()) {
        return;
    }
    const core::EditorSettings& settings = hooks_.settings();
    if (settings.suggest_on_trigger_characters) {
        const std::string character = text.toStdString();
        for (const auto& group : hooks_.providers(*uri)) {
            if (std::ranges::any_of(
                    group, [&](const auto& provider) { return names(*provider, character); })) {
                start(view,
                      {.trigger = core::CompletionContext::Trigger::trigger_character,
                       .trigger_character = character},
                      false);
                return;
            }
        }
    }
    if (widget_.is_open() || asking_ || !should_auto_trigger(view)) {
        return;
    }
    const core::Text& content = document->text();
    core::SyntaxContext context = core::SyntaxContext::code;
    if (view.highlighter()) {
        context = core::syntax_context_before(content, *view.highlighter(),
                                              document->selections().primary().active);
    }
    const core::QuickSuggestions& allowed = settings.quick_suggestions;
    const bool wanted = context == core::SyntaxContext::comment  ? allowed.comments
                        : context == core::SyntaxContext::string ? allowed.strings
                                                                 : allowed.other;
    if (wanted) {
        start(view, {}, false);
    }
}

bool SuggestController::should_auto_trigger(EditorView& view) const {
    const std::shared_ptr<core::Document>& document = view.document();
    const core::Selection& caret = document->selections().primary();
    const core::Text& text = document->text();
    if (!caret.empty()) {
        return false;
    }
    const auto word = core::word_at(text, caret.active);
    if (!word) {
        return false;
    }
    const std::size_t start_column = text.position_at(word->start()).column;
    const std::size_t caret_column = text.position_at(caret.active).column;
    if (word->end() != caret.active && start_column + 1 != caret_column) {
        return false;
    }
    return !is_number(text.slice(word->start(), word->end() - word->start()));
}

void SuggestController::start(EditorView& view, core::CompletionContext context,
                              bool explicit_request) {
    const core::RequestHandle previous = std::move(request_);
    request_ = {};
    previous.cancel();
    asking_ = false;

    const std::shared_ptr<core::Document>& document = view.document();
    const std::optional<core::Uri> uri = document ? hooks_.uri_of(document) : std::nullopt;
    if (!uri) {
        return;
    }
    const core::Selection& caret = document->selections().primary();
    if (!caret.empty()) {
        return;
    }
    const core::Text& text = document->text();
    const core::Position position = text.position_at(caret.active);

    std::function<bool(const core::CompletionProvider&)> wanted;
    if (context.trigger == core::CompletionContext::Trigger::trigger_character) {
        wanted = [character = context.trigger_character](const core::CompletionProvider& provider) {
            return names(provider, character);
        };
    }
    view_ = &view;
    document_ = document;
    line_ = position.line;
    request_column_ = position.column;
    const std::size_t line_start = text.line_start(position.line);
    prefix_ = text.slice(line_start, caret.active - line_start);

    asking_ = true;
    core::RequestHandle handle = workbench::provide_completions(
        hooks_.providers(*uri), {*uri, document->version(), position}, context, std::move(wanted),
        [this, explicit_request](Answer result) { answered(explicit_request, std::move(result)); });
    // An answer that came at once has been used already.
    if (asking_) {
        request_ = std::move(handle);
    }
}

bool SuggestController::still_valid(const EditorView& view) const {
    const std::shared_ptr<core::Document>& document = view.document();
    if (!document || document != document_) {
        return false;
    }
    const core::Selection& caret = document->selections().primary();
    const core::Text& text = document->text();
    if (!caret.empty() || text.position_at(caret.active).line != line_) {
        return false;
    }
    const std::size_t line_start = text.line_start(line_);
    return text.slice(line_start, caret.active - line_start).starts_with(prefix_);
}

void SuggestController::answered(bool explicit_request, Answer result) {
    asking_ = false;
    request_ = {};
    if (!result || !view_ || !still_valid(*view_)) {
        return;
    }
    lists_ = std::move(*result);
    list_columns_.assign(lists_.size(), request_column_);
    show();
    if (!widget_.is_open() && explicit_request && hooks_.say) {
        hooks_.say(tr("No suggestions."));
    }
}

void SuggestController::show() {
    entries_.clear();
    std::vector<Suggestion> suggestions;
    for (std::size_t list = 0; list < lists_.size(); ++list) {
        for (const core::CompletionItem& item : lists_[list].list.items) {
            // As VS Code leaves out an item that replaces more than the line it was asked on, or
            // starts its two ranges in different places.
            const bool on_line = item.insert.start.line == line_ && item.insert.end.line == line_ &&
                                 item.replace.start.line == line_ && item.replace.end.line == line_;
            if (!on_line || item.insert.start.column != item.replace.start.column) {
                continue;
            }
            Suggestion suggestion;
            suggestion.item = {.label = item.label,
                               .filter_text = item.filter_text,
                               .sort_text = item.sort_text,
                               .preselect = item.preselect,
                               .kind = item.kind,
                               .range_start = item.insert.start.column};
            suggestion.detail = QString::fromStdString(item.detail);
            suggestions.push_back(std::move(suggestion));
            entries_.push_back({item, list_columns_[list]});
        }
    }
    if (suggestions.empty()) {
        widget_.dismiss();
        end_session();
        return;
    }
    reopening_ = true;
    widget_.open(*view_, std::move(suggestions));
    reopening_ = false;
    if (!widget_.is_open()) {
        end_session();
        return;
    }
    QObject::disconnect(edits_);
    edits_ = connect(view_, &EditorView::text_changed, this, [this] { ask_again(); });
}

void SuggestController::ask_again() {
    if (accepting_ || !widget_.is_open() || !view_) {
        return;
    }
    const core::Text& text = view_->document()->text();
    const core::Position position =
        text.position_at(view_->document()->selections().primary().active);
    std::vector<std::shared_ptr<core::CompletionProvider>> asked;
    std::vector<std::size_t> columns;
    for (std::size_t list = 0; list < lists_.size(); ++list) {
        if (lists_[list].list.incomplete && position.column > list_columns_[list]) {
            asked.push_back(lists_[list].provider);
            columns.push_back(position.column);
        }
    }
    if (asked.empty()) {
        return;
    }
    const std::optional<core::Uri> uri = hooks_.uri_of(view_->document());
    if (!uri) {
        return;
    }
    const core::RequestHandle previous = std::move(refresh_request_);
    refresh_request_ = {};
    previous.cancel();
    refresh_request_ =
        workbench::provide_completions({asked}, {*uri, view_->document()->version(), position},
                                       {.trigger = core::CompletionContext::Trigger::incomplete},
                                       {}, [this, asked, columns](Answer result) mutable {
                                           refreshed(asked, std::move(columns), std::move(result));
                                       });
}

void SuggestController::refreshed(
    const std::vector<std::shared_ptr<core::CompletionProvider>>& asked,
    std::vector<std::size_t> columns, Answer result) {
    if (!result || !widget_.is_open() || !view_ || !still_valid(*view_)) {
        return;
    }
    // The lists of the providers that were asked again are replaced by what they gave now, and
    // are gone when they gave nothing.
    std::vector<workbench::ProviderCompletions> lists;
    std::vector<std::size_t> list_columns;
    for (std::size_t list = 0; list < lists_.size(); ++list) {
        const auto was_asked = std::ranges::find(asked, lists_[list].provider);
        if (was_asked == asked.end()) {
            lists.push_back(std::move(lists_[list]));
            list_columns.push_back(list_columns_[list]);
            continue;
        }
        const auto gave = std::ranges::find(*result, lists_[list].provider,
                                            &workbench::ProviderCompletions::provider);
        if (gave != result->end()) {
            lists.push_back(std::move(*gave));
            list_columns.push_back(columns[static_cast<std::size_t>(was_asked - asked.begin())]);
        }
    }
    lists_ = std::move(lists);
    list_columns_ = std::move(list_columns);
    show();
}

void SuggestController::accept(std::size_t suggestion) {
    if (choices_) {
        if (view_ && view_->document() == document_) {
            view_->accept_snippet_choice(suggestion);
        }
        return;
    }
    if (suggestion >= entries_.size() || !view_ || !still_valid(*view_)) {
        return;
    }
    const Entry entry = entries_[suggestion];
    const core::CompletionItem& item = entry.item;
    const core::Text& text = view_->document()->text();
    const std::size_t column =
        text.position_at(view_->document()->selections().primary().active).column;

    core::Completion completion;
    completion.overwrite_before =
        column > item.insert.start.column ? column - item.insert.start.column : 0;
    completion.overwrite_after = item.insert.end.column > entry.request_column
                                     ? item.insert.end.column - entry.request_column
                                     : 0;
    completion.keep_indentation = !item.keep_whitespace;
    completion.text = item.insert_text;
    completion.snippet = item.snippet;
    if (completion.snippet) {
        if (const auto uri = hooks_.uri_of(document_); uri && hooks_.snippet_variables) {
            completion.variables = hooks_.snippet_variables(*uri);
        }
        completion.variables.spread_clipboard = hooks_.settings().spread_multi_cursor_paste;
    }
    accepting_ = true;
    view_->complete(completion);
    accepting_ = false;
}

void SuggestController::end_session() {
    choices_ = false;
    QObject::disconnect(edits_);
    const core::RequestHandle refresh = std::move(refresh_request_);
    refresh_request_ = {};
    refresh.cancel();
    entries_.clear();
    list_columns_.clear();
    lists_.clear();
}

} // namespace anvil::ui
