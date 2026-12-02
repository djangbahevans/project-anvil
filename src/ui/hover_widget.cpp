#include "anvil/ui/hover_widget.hpp"

#include "anvil/core/document.hpp"
#include "anvil/ui/editor_view.hpp"
#include "anvil/ui/scroll_bar.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QPainter>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextOption>
#include <algorithm>
#include <cmath>
#include <memory>

namespace anvil::ui {
namespace {

// The sizes at zoom level 0; the hover reads them through its zoom.
constexpr int border_px = 1;
constexpr int corner_radius_px = 4;
constexpr int padding_px = 8;
constexpr int paragraph_gap_px = 6;
constexpr int window_margin_px = 4;
constexpr int minimum_width_px = 60;

} // namespace

HoverWidget::HoverWidget(QWidget* window, const WorkbenchColors& colors)
    : QFrame(window), colors_(colors), window_(window) {
    hide();
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TranslucentBackground);

    browser_ = new QTextBrowser(this);
    browser_->setFrameShape(QFrame::NoFrame);
    browser_->setFocusPolicy(Qt::NoFocus);
    browser_->setOpenLinks(false);
    browser_->setOpenExternalLinks(false);
    browser_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    browser_->setAutoFillBackground(false);
    browser_->viewport()->setAutoFillBackground(false);
    browser_->document()->setDefaultTextOption(QTextOption(Qt::AlignLeft));
    QTextOption option = browser_->document()->defaultTextOption();
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    browser_->document()->setDefaultTextOption(option);
    auto* bar = new ScrollBar(Qt::Vertical, ScrollBar::list_width, "editorHoverWidget.background");
    bar->set_colors(&colors_);
    browser_->setVerticalScrollBar(bar);

    connect(browser_, &QTextBrowser::anchorClicked, this,
            [this](const QUrl& url) { emit link_activated(url.toString()); });
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* now) { on_focus_changed(now); });
    connect(&colors_, &WorkbenchColors::changed, this, [this] { update(); });
}

HoverWidget::~HoverWidget() = default;

void HoverWidget::set_zoom(const Zoom* zoom) {
    if (zoom_) {
        disconnect(zoom_, &Zoom::changed, this, nullptr);
    }
    zoom_ = zoom;
    if (zoom_) {
        connect(zoom_, &Zoom::changed, this, &HoverWidget::apply_zoom);
    }
    apply_zoom();
}

void HoverWidget::apply_zoom() {
    static_cast<ScrollBar*>(browser_->verticalScrollBar())
        ->set_zoom_level(zoom_ ? zoom_->level() : 0);
    if (is_open()) {
        dismiss();
    }
}

QString HoverWidget::plain_text() const {
    return browser_->document()->toPlainText();
}

void HoverWidget::show_content(EditorView& view, std::size_t begin, std::size_t end,
                               HoverContent content) {
    if (content.empty() || !view.document()) {
        dismiss();
        return;
    }
    if (view_ != &view || !is_open()) {
        dismiss();
        view_ = &view;
        view_guard_ = &view;
        connect_view(view);
    }
    begin_ = begin;
    end_ = end;

    QFont font = QApplication::font();
    if (view.font().pixelSize() > 0) {
        font.setPixelSize(view.font().pixelSize());
    } else {
        font.setPointSizeF(view.font().pointSizeF());
    }
    browser_->setFont(font);
    const QColor foreground = colors_.color("editorHoverWidget.foreground");
    QPalette palette = browser_->palette();
    palette.setColor(QPalette::Text, foreground);
    palette.setColor(QPalette::WindowText, foreground);
    browser_->setPalette(palette);
    QTextDocument* document = browser_->document();
    document->setDefaultFont(font);
    document->setDocumentMargin(zoomed(padding_px));
    document->setDefaultStyleSheet(
        QStringLiteral("body { color: %1; } p { margin-top: 0; margin-bottom: %2px; } "
                       "ul, ol { margin-top: 0; margin-bottom: %2px; margin-left: 0px; "
                       "-qt-list-indent: 1; } "
                       "pre { margin-top: 0; margin-bottom: %2px; } "
                       "blockquote { margin: 0 0 %2px %3px; } hr { margin: %2px 0; }")
            .arg(foreground.name())
            .arg(zoomed(paragraph_gap_px))
            .arg(zoomed(padding_px)));
    browser_->setHtml(hover_html(content, colors_, view.font()));

    place();
}

void HoverWidget::place() {
    if (!is_open() || !view_->document()) {
        return;
    }
    const core::Text& text = view_->document()->text();
    const std::size_t anchor = std::min(begin_, text.size());
    const QRect caret = view_->cursor_rect(anchor);
    QWidget* viewport = view_->viewport();
    if (!viewport->isVisible() || !viewport->rect().intersects(caret)) {
        hide();
        return;
    }

    const int border = zoomed(border_px);
    const int margin = zoomed(window_margin_px);
    // The text browser sets the width of its own document to that of its viewport, so the size is
    // measured on a copy.
    const std::unique_ptr<QTextDocument> measured(browser_->document()->clone());
    const int widest = std::max(zoomed(minimum_width_px),
                                std::min(zoomed(max_width), window_->width() - 2 * margin));
    measured->setTextWidth(widest - 2 * border);
    int width =
        std::min(widest, static_cast<int>(std::ceil(measured->idealWidth())) + 2 * border + 1);
    measured->setTextWidth(width - 2 * border);
    const int wanted = static_cast<int>(std::ceil(measured->size().height())) + 2 * border;
    const int limit = zoomed(max_height);
    if (wanted > limit) {
        width = std::min(widest, width + browser_->verticalScrollBar()->sizeHint().width());
    }

    const QPoint line_top = viewport->mapTo(window_, caret.topLeft());
    const int line_bottom = line_top.y() + caret.height();
    const int above = line_top.y() - margin;
    const int below = window_->height() - line_bottom - margin;
    const bool put_above = std::min(wanted, limit) <= above || above >= below;
    const int room = put_above ? above : below;
    const int height = std::max(2 * border + 1, std::min({wanted, limit, room}));
    const int x =
        std::clamp(line_top.x(), margin, std::max(margin, window_->width() - width - margin));
    const int y = put_above ? line_top.y() - height : line_bottom;

    setGeometry(x, y, width, height);
    browser_->setGeometry(border, border, width - 2 * border, height - 2 * border);
    show();
    raise();
}

void HoverWidget::connect_view(EditorView& view) {
    connect(&view, &EditorView::text_changed, this, [this] { dismiss(); });
    connect(&view, &EditorView::selections_changed, this, [this] { dismiss(); });
    connect(&view, &EditorView::content_changed, this, [this] { dismiss(); });
    connect(view.verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { dismiss(); });
    connect(view.horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { dismiss(); });
    connect(&view, &QObject::destroyed, this, [this] {
        view_guard_.clear();
        view_ = nullptr;
        window_->removeEventFilter(this);
        hide();
        emit dismissed();
    });
    view.installEventFilter(this);
    window_->installEventFilter(this);
}

void HoverWidget::disconnect_view() {
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
        disconnect(view_->verticalScrollBar(), nullptr, this, nullptr);
        disconnect(view_->horizontalScrollBar(), nullptr, this, nullptr);
        view_->removeEventFilter(this);
    }
    window_->removeEventFilter(this);
}

void HoverWidget::dismiss() {
    if (!is_open()) {
        return;
    }
    disconnect_view();
    view_guard_.clear();
    view_ = nullptr;
    hide();
    browser_->clear();
    emit dismissed();
}

void HoverWidget::on_focus_changed(QWidget* now) {
    if (is_open() && now && now != view_guard_ && !isAncestorOf(now)) {
        dismiss();
    }
}

bool HoverWidget::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
    if (is_open()) {
        if (watched == view_ && (type == QEvent::Hide || type == QEvent::Resize)) {
            dismiss();
        } else if (watched == window_ && (type == QEvent::Resize || type == QEvent::Move)) {
            dismiss();
        }
    }
    return QFrame::eventFilter(watched, event);
}

void HoverWidget::enterEvent(QEnterEvent* event) {
    QFrame::enterEvent(event);
    emit pointer_entered();
}

void HoverWidget::leaveEvent(QEvent* event) {
    QFrame::leaveEvent(event);
    emit pointer_left();
}

void HoverWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = zoomed(corner_radius_px);
    painter.setPen(colors_.color("editorHoverWidget.border"));
    painter.setBrush(colors_.color("editorHoverWidget.background"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

} // namespace anvil::ui
