#pragma once

#include "anvil/core/document.hpp"
#include "anvil/core/editor_settings.hpp"
#include "anvil/core/language_features.hpp"
#include "anvil/core/snippet_variables.hpp"
#include "anvil/ui/suggest_widget.hpp"
#include "anvil/workbench/completions.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace anvil::ui {

class EditorView;

// Opens the list of suggestions at the caret of an editor and fills it from the completion
// providers of the document, as VS Code's suggest controller does:
//
// - The user asks for it (`trigger`), or types a character that a provider names
//   (`editor.suggestOnTriggerCharacters`), or types a word where `editor.quickSuggestions` allows
//   it, which is where the caret is in code, in a comment or in a string. A word is typed when
//   the caret is at its end, or just after its first character, and it is no number.
// - The providers of the best group that has items are asked, and the answer is shown when it
//   comes. Typing does not wait for it: what was typed meanwhile filters the list as it opens, as
//   long as the text before the place that was asked for is as it was. A request that is no longer
//   wanted is cancelled.
// - A list that a provider says is incomplete is asked for again, with the new position, while the
//   user types on.
// - Accepting a suggestion puts its text in at every caret, over the range that it names, as one
//   undo step. A snippet is put in written out, with its first tab stop selected.
// - Every list that was used or dropped is released, which frees what the provider holds for it.
//
// Where the providers come from, and the settings, are given by the owner.
class SuggestController : public QObject {
    Q_OBJECT

public:
    struct Hooks {
        // The providers of the document, in groups of equal score, the best first.
        std::function<workbench::CompletionProviderGroups(const core::Uri&)> providers;
        // The resource that a document is shown for.
        std::function<std::optional<core::Uri>(const std::shared_ptr<core::Document>&)> uri_of;
        std::function<const core::EditorSettings&()> settings;
        // Shows a short message, such as that there are no suggestions.
        std::function<void(const QString&)> say;
        std::function<core::SnippetVariables(const core::Uri&)> snippet_variables = {};
    };

    SuggestController(SuggestWidget& widget, Hooks hooks, QObject* parent = nullptr);
    ~SuggestController() override;

    // The user asks for suggestions at the caret of `view` (Ctrl+Space).
    void trigger(EditorView& view);
    void show_choices(EditorView& view);
    // The user typed `text` in `view`, which has changed the text and moved the carets already.
    void typed(EditorView& view, const QString& text);

    // Whether a request for suggestions is open, which the list is not shown for yet.
    bool asking() const {
        return asking_;
    }
    // The lists that the shown suggestions come from, which the providers keep until they are gone.
    std::size_t lists() const {
        return lists_.size();
    }

private:
    struct Entry {
        core::CompletionItem item;
        // The column of the caret when the provider of the item was asked.
        std::size_t request_column = 0;
    };

    void start(EditorView& view, core::CompletionContext context, bool explicit_request);
    using Answer = std::expected<std::vector<workbench::ProviderCompletions>, core::RequestError>;
    void answered(bool explicit_request, Answer result);
    void refreshed(const std::vector<std::shared_ptr<core::CompletionProvider>>& asked,
                   std::vector<std::size_t> columns, Answer result);
    void show();
    void accept(std::size_t suggestion);
    void end_session();
    void ask_again();
    bool still_valid(const EditorView& view) const;
    bool should_auto_trigger(EditorView& view) const;

    SuggestWidget& widget_;
    Hooks hooks_;
    QPointer<EditorView> view_;
    std::shared_ptr<core::Document> document_;
    // Where the request was made: the line, and the text of the line before the caret, which the
    // line must still start with for the answer to be of use.
    std::size_t line_ = 0;
    std::string prefix_;
    std::size_t request_column_ = 0;
    core::RequestHandle request_;
    // The request that asks the providers of incomplete lists again, which ends with the session.
    core::RequestHandle refresh_request_;
    bool asking_ = false;
    bool choices_ = false;
    bool reopening_ = false;
    bool accepting_ = false;
    // The lists with the column that each was asked at, and the items of all of them as they are
    // shown.
    std::vector<workbench::ProviderCompletions> lists_;
    std::vector<std::size_t> list_columns_;
    std::vector<Entry> entries_;
    QMetaObject::Connection edits_;
};

} // namespace anvil::ui
