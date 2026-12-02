#pragma once

#include "anvil/ui/hover_content.hpp"
#include "anvil/ui/workbench_colors.hpp"
#include "anvil/ui/zoom.hpp"

#include <QFrame>
#include <QPointer>
#include <QString>
#include <cstddef>
#include <utility>

class QTextBrowser;

namespace anvil::ui {

class EditorView;

// The hover of an editor, as VS Code's content hover widget: the diagnostics and the Markdown of
// the hovers in a box next to the text that they are about, drawn in the `editorHoverWidget.*`
// colors. It is a child of the window, so that it can reach past the edge of the editor, and it
// never takes the keyboard focus: the editor keeps it, and `editor.action.hideHover` closes the
// hover with Escape.
//
// `show_content` puts the hover over the line of the start of a range of the text, or below it when
// there is no room above, at most `max_width` wide and `max_height` tall at zoom level 0, and the
// content scrolls where it is taller. The hover closes when the text changes, when the selection
// changes, when the editor scrolls, hides or shows another document, and when another widget takes
// the keyboard focus. A link in it is not followed here: `link_activated` gives its address.
class HoverWidget : public QFrame {
    Q_OBJECT

public:
    static constexpr int max_width = 500;
    static constexpr int max_height = 250;

    // `window` is the widget that the hover lays itself over and the parent of the widget. The
    // colors must outlive the hover, which draws again when they change.
    HoverWidget(QWidget* window, const WorkbenchColors& colors);
    ~HoverWidget() override;

    // The zoom that the sizes of the hover are read through, which must outlive it. Null means
    // level 0.
    void set_zoom(const Zoom* zoom);

    // Shows `content` next to the bytes [begin, end) of the text of `view`, replacing a hover that
    // is open. A hover without content closes the one that is open.
    void show_content(EditorView& view, std::size_t begin, std::size_t end, HoverContent content);
    // Closes the hover, and `dismissed` is emitted if one was open.
    void dismiss();
    bool is_open() const {
        return view_guard_ != nullptr;
    }
    EditorView* view() const {
        return is_open() ? view_ : nullptr;
    }
    // The bytes of the text that the hover is about.
    std::pair<std::size_t, std::size_t> range() const {
        return {begin_, end_};
    }

    QTextBrowser* browser() const {
        return browser_;
    }
    // What the hover reads, without the markup.
    QString plain_text() const;

signals:
    // The user clicked a link of the hover: its address.
    void link_activated(const QString& address);
    // The hover closed.
    void dismissed();
    // The pointer came onto the hover, or left it.
    void pointer_entered();
    void pointer_left();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void connect_view(EditorView& view);
    void disconnect_view();
    void place();
    void on_focus_changed(QWidget* now);
    void apply_zoom();
    int zoomed(int size) const {
        return scaled_by(zoom_, size);
    }

    const WorkbenchColors& colors_;
    const Zoom* zoom_ = nullptr;
    QWidget* window_;
    QTextBrowser* browser_ = nullptr;
    // The guard tells that the editor is gone; a QPointer of the type itself would downcast a
    // widget that is being destroyed.
    QPointer<QWidget> view_guard_;
    EditorView* view_ = nullptr;
    std::size_t begin_ = 0;
    std::size_t end_ = 0;
};

} // namespace anvil::ui
