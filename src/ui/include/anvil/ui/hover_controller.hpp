#pragma once

#include "anvil/core/document.hpp"
#include "anvil/core/editor_settings.hpp"
#include "anvil/core/language_features.hpp"
#include "anvil/ui/hover_widget.hpp"
#include "anvil/workbench/hovers.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace anvil::ui {

class EditorView;

// Shows the hover of an editor and fills it, as VS Code's content hover controller does:
//
// - The pointer resting on a character for `editor.hover.delay` asks for the hover there, when
//   `editor.hover.enabled` allows it (`on`, or `onKeyboardModifier` while the key of Go to
//   Definition is held). `show_at_caret` asks for the hover at the caret whatever the setting is
//   (`editor.action.showHover`), and such a hover stays until the editor changes, scrolls or the
//   user closes it, whatever the pointer does.
// - It shows the diagnostics marked at the character, and the hovers of all the providers of the
//   document in their order. With neither, nothing is shown. A request that is no longer wanted
//   is cancelled, and an answer for a version of the document that is no longer current is dropped.
//   A provider that fails is logged and leaves the others.
// - A hover that the pointer opened stays while the pointer is on the range that it is about or
//   on the hover itself, and closes `hiding_delay` after the pointer is on neither. A character
//   outside the range asks for the hover there, which takes the place of the open one.
// - A click in the editor closes it. A link in it is followed through `follow_link`, which asks
//   what to do with an external address.
//
// Where the providers and the settings come from is given by the owner.
class HoverController : public QObject {
    Q_OBJECT

public:
    // How long the hover stays after the pointer left it and its range.
    static constexpr int hiding_delay = 300;

    struct Hooks {
        std::function<workbench::HoverProviders(const core::Uri&)> providers;
        // The resource that a document is shown for.
        std::function<std::optional<core::Uri>(const std::shared_ptr<core::Document>&)> uri_of;
        std::function<const core::EditorSettings&()> settings;
        // Records that a provider failed.
        std::function<void(const std::string&)> log;
        std::function<void(const QString&)> follow_link;
    };

    HoverController(HoverWidget& widget, Hooks hooks, QObject* parent = nullptr);
    ~HoverController() override;

    // The user asks for the hover at the caret of `view`.
    void show_at_caret(EditorView& view);
    // What the pointer of `view` is over: the character at this byte, or none; `definition_key`
    // says whether the key of Go to Definition is held.
    void pointer_moved(EditorView& view, std::optional<std::size_t> character, bool definition_key);
    // The pointer left the text of `view`.
    void pointer_left(EditorView& view);
    // A mouse button was pressed in `view`.
    void pointer_pressed(EditorView& view);

    // Whether the pointer is waiting to rest, or a request is open, for a hover that is not shown
    // yet.
    bool pending() const {
        return pending_;
    }
    // Whether the shown hover was asked for with the keyboard.
    bool explicit_hover() const {
        return explicit_;
    }
    // The hovers that the shown hover comes from, which the providers keep until they are gone.
    std::size_t held() const {
        return held_.size();
    }

private:
    void ask(EditorView& view, std::size_t character, bool at_caret);
    void answered(std::uint64_t generation,
                  std::expected<std::vector<core::Hover>, core::RequestError> result);
    void cancel_pending();

    HoverWidget& widget_;
    Hooks hooks_;
    QTimer rest_timer_;
    QTimer hide_timer_;

    // The editor that the pending request, or the pointer, is about.
    QPointer<QWidget> view_guard_;
    EditorView* view_ = nullptr;
    std::shared_ptr<core::Document> document_;
    std::uint64_t version_ = 0;
    std::size_t character_ = 0;
    bool pending_ = false;
    bool explicit_ = false;
    bool at_caret_ = false;
    // Told apart from the answers of the requests that were cancelled.
    std::uint64_t generation_ = 0;
    core::RequestHandle request_;
    std::vector<HoverDiagnostic> diagnostics_;
    std::vector<std::pair<std::size_t, std::size_t>> diagnostic_ranges_;
    std::vector<core::Hover> held_;
    QMetaObject::Connection edits_;
    QMetaObject::Connection changes_;
};

} // namespace anvil::ui
