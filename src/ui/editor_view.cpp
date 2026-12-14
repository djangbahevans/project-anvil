#include "anvil/ui/editor_view.hpp"

#include "anvil/core/drag_scroll.hpp"
#include "anvil/core/highlights.hpp"
#include "anvil/core/visible_column.hpp"
#include "anvil/core/zoom.hpp"
#include "anvil/ui/line_layout.hpp"
#include "anvil/ui/scroll_bar.hpp"
#include "anvil/ui/snippet_variables.hpp"
#include "anvil/ui/wheel_input.hpp"
#include "anvil/ui/zoom.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QScrollBar>
#include <QTextLayout>
#include <QTextOption>
#include <QToolTip>
#include <QTransform>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace anvil::ui {
namespace {

// What the modifiers are once the key of the event is down or up. Qt can still report a modifier
// that was released with its own key.
Qt::KeyboardModifiers modifiers_of(const QKeyEvent* event) {
    Qt::KeyboardModifier changed = Qt::NoModifier;
    switch (event->key()) {
    case Qt::Key_Control:
        changed = Qt::ControlModifier;
        break;
    case Qt::Key_Alt:
        changed = Qt::AltModifier;
        break;
    case Qt::Key_Meta:
        changed = Qt::MetaModifier;
        break;
    case Qt::Key_Shift:
        changed = Qt::ShiftModifier;
        break;
    default:
        break;
    }
    return event->type() == QEvent::KeyRelease
               ? event->modifiers() & ~Qt::KeyboardModifiers(changed)
               : event->modifiers() | changed;
}

QColor to_color(const core::Rgba& color) {
    return QColor(color.red, color.green, color.blue, color.alpha);
}

constexpr int caret_width = 2;
// How often a drag past the edge scrolls.
constexpr int drag_frame_ms = 16;
constexpr int guide_width = 1;
constexpr int text_padding_px = 6;
constexpr int shadow_height_px = 6;
constexpr int gutter_padding_px = 8;
const QColor match_highlight(255, 190, 0, 90);
// VS Code draws a control character in white on this red, whatever the theme.
const QColor control_background(150, 0, 0);

// Marks clipboard text that was copied from a lone caret and stands for its line, so that a paste
// inserts it above the line of the caret. It travels with the text and is gone as soon as anything
// else is copied.
constexpr const char* line_marker_format = "application/x-anvil-editor-data";
constexpr const char* line_marker_key = "isFromEmptySelection";
constexpr const char* pieces_key = "multicursorText";

QString to_qstring(const std::string& utf8) {
    return QString::fromUtf8(utf8.data(), static_cast<qsizetype>(utf8.size()));
}

// The families of a CSS-style font list: comma separated, each optionally in quotes.
QStringList font_families(const QString& list) {
    QStringList families;
    for (QString name : list.split(',')) {
        name = name.trimmed();
        if (name.size() >= 2 && (name.front() == '\'' || name.front() == '"') &&
            name.back() == name.front()) {
            name = name.sliced(1, name.size() - 2).trimmed();
        }
        if (!name.isEmpty()) {
            families << name;
        }
    }
    return families;
}

// The first installed family of the list, with "monospace" standing for the system's fixed-width
// font, which is also what an uninstalled list falls back to.
QFont font_for(const std::string& family_list, int pixel_size) {
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QFont font = fixed;
    const QStringList installed = QFontDatabase::families();
    for (const QString& family : font_families(to_qstring(family_list))) {
        if (family.compare(QLatin1String("monospace"), Qt::CaseInsensitive) == 0) {
            break;
        }
        const auto match =
            std::find_if(installed.begin(), installed.end(), [&](const QString& name) {
                return name.compare(family, Qt::CaseInsensitive) == 0;
            });
        if (match != installed.end()) {
            font.setFamily(*match);
            break;
        }
    }
    font.setPixelSize(pixel_size);
    return font;
}

bool is_marked_as_line(const QMimeData* data) {
    return data != nullptr && data->hasFormat(line_marker_format) &&
           QJsonDocument::fromJson(data->data(line_marker_format))
               .object()
               .value(line_marker_key)
               .toBool();
}

std::vector<std::string> copied_pieces(const QMimeData* data) {
    std::vector<std::string> pieces;
    if (data == nullptr || !data->hasFormat(line_marker_format)) {
        return pieces;
    }
    const QJsonValue value =
        QJsonDocument::fromJson(data->data(line_marker_format)).object().value(pieces_key);
    if (!value.isArray()) {
        return pieces;
    }
    for (const QJsonValue piece : value.toArray()) {
        if (!piece.isString()) {
            return {};
        }
        pieces.push_back(piece.toString().toStdString());
    }
    return pieces;
}

} // namespace

struct EditorView::ShownLine {
    LineLayout text;
    // The UTF-16 columns of the control characters, which `text` shows as symbols.
    std::vector<int> control_columns;
    // The digest of the highlighter's spans that the formats were made from, when there are any.
    std::optional<std::size_t> spans;

    // A line of one row that is laid out in several parts, whose widths are worth keeping.
    bool chunked() {
        return text.row_count() == 1 && text.row(0).chunk_count() > 1;
    }
};

// The square between the two scroll bars, in the color of the editor.
class EditorView::Corner : public QWidget {
public:
    explicit Corner(const EditorView& view) : view_(view) {}

protected:
    void paintEvent(QPaintEvent*) override;

private:
    const EditorView& view_;
};

EditorView::EditorView(QWidget* parent) : QAbstractScrollArea(parent) {
    setVerticalScrollBar(
        new ScrollBar(Qt::Vertical, ScrollBar::editor_vertical_width, "editor.background"));
    setHorizontalScrollBar(
        new ScrollBar(Qt::Horizontal, ScrollBar::editor_horizontal_height, "editor.background"));
    setCornerWidget(new Corner(*this));
    animator_ = std::make_unique<ScrollAnimator>(*this);
    apply_settings(core::EditorSettings{});

    viewport()->setCursor(Qt::IBeamCursor);
    // The pointer is followed without a button, for the link of Go to Definition.
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_InputMethodEnabled);
    setAttribute(Qt::WA_InputMethodEnabled);
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    verticalScrollBar()->setSingleStep(line_height_);
    horizontalScrollBar()->setSingleStep(char_width_ * 4);

    connect(verticalScrollBar(), &QScrollBar::valueChanged, viewport(),
            qOverload<>(&QWidget::update));
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, viewport(),
            qOverload<>(&QWidget::update));
    caret_timer_.setInterval(std::max(QApplication::cursorFlashTime() / 2, 100));
    drag_timer_.setInterval(drag_frame_ms);
    connect(&drag_timer_, &QTimer::timeout, this,
            [this] { step_drag_scroll(std::chrono::milliseconds(drag_clock_.restart())); });
    connect(&caret_timer_, &QTimer::timeout, this, [this] {
        caret_visible_ = !caret_visible_;
        viewport()->update();
    });
}

EditorView::~EditorView() = default;

void EditorView::update_metrics() {
    const QFontMetrics metrics(font());
    QTextLayout sample(QStringLiteral("_gjpqy"), font());
    sample.beginLayout();
    const QTextLine line = sample.createLine();
    sample.endLayout();
    const qreal ink =
        line.ascent() + QFontMetricsF(font()).tightBoundingRect(sample.text()).bottom();
    // VS Code's line height, and for a font that needs more, room for a laid out line and for the
    // underscores that some fonts draw below it.
    const int wanted =
        static_cast<int>(std::lround(line_height_ratio_ * QFontInfo(font()).pixelSize()));
    line_height_ = std::max(wanted, static_cast<int>(std::ceil(std::max(line.height(), ink))));
    text_top_ = (line_height_ - static_cast<int>(std::ceil(line.height()))) / 2;
    char_width_ = std::max(1, metrics.horizontalAdvance(QLatin1Char('M')));
}

void EditorView::apply_settings(const core::EditorSettings& settings) {
    // Scroll positions are in pixels, so they are converted to places in the text and back to keep
    // the same text in view when the metrics or the rows change.
    animator_->finish();
    const int vertical = verticalScrollBar()->value();
    const int horizontal = horizontalScrollBar()->value();
    const TextPlace place = top_place();
    clear_layouts();
    rows_.reset();
    const int first_column = horizontal / char_width_;
    const int previous_line_height = line_height_;
    const int previous_char_width = char_width_;

    default_indentation_ = {static_cast<std::size_t>(settings.tab_size), settings.insert_spaces};
    detect_indentation_ = settings.detect_indentation;
    use_tab_stops_ = settings.use_tab_stops;
    take_indentation();
    line_height_ratio_ = settings.line_height_ratio;
    render_whitespace_ = settings.render_whitespace;
    render_control_characters_ = settings.render_control_characters;
    multi_cursor_modifier_ = settings.multi_cursor_modifier;
    column_selection_ = settings.column_selection;
    double_click_selects_block_ = settings.double_click_selects_block;
    links_ = settings.links;
    wheel_ = settings.wheel;
    match_brackets_ = settings.match_brackets;
    selection_highlight_ = settings.selection_highlight;
    occurrences_highlight_ = settings.occurrences_highlight;
    indent_guides_ = settings.indent_guides;
    highlight_active_indent_guide_ = settings.highlight_active_indent_guide;
    scroll_beyond_last_line_ = settings.scroll_beyond_last_line;
    scroll_beyond_last_column_ = settings.scroll_beyond_last_column;
    smooth_scrolling_ = settings.smooth_scrolling;
    text_padding_ = core::scale_for_zoom(text_padding_px, settings.zoom_level);
    shadow_height_ = core::scale_for_zoom(shadow_height_px, settings.zoom_level);
    gutter_padding_ = core::scale_for_zoom(gutter_padding_px, settings.zoom_level);
    diagnostic_scale_ = core::zoom_factor(settings.zoom_level);
    for (QScrollBar* bar : {verticalScrollBar(), horizontalScrollBar()}) {
        static_cast<ScrollBar*>(bar)->set_zoom_level(settings.zoom_level);
    }
    const QFont wanted = font_for(settings.font_family,
                                  core::scale_for_zoom(settings.font_size, settings.zoom_level));
    if (wanted != font()) {
        setFont(wanted);
    }
    update_metrics();
    // The widest line is only measured while painting, so until the next paint the old width,
    // scaled to the new font, keeps the horizontal range from collapsing to nothing.
    max_line_width_ =
        wrapping_ == Wrapping::off ? max_line_width_ * char_width_ / previous_char_width : 0;
    verticalScrollBar()->setSingleStep(line_height_);
    horizontalScrollBar()->setSingleStep(char_width_ * 4);
    update_scroll_bars();
    // A reload that leaves the metrics alone, such as a change of color theme, keeps the exact
    // position instead of snapping to whole rows.
    const bool same_metrics =
        line_height_ == previous_line_height && char_width_ == previous_char_width;
    verticalScrollBar()->setValue(static_cast<int>(row_of_place(place)) * line_height_ +
                                  (same_metrics ? vertical % previous_line_height : 0));
    horizontalScrollBar()->setValue(same_metrics ? horizontal : first_column * char_width_);
    viewport()->update();
}

void EditorView::take_indentation() {
    const core::Indentation indentation =
        document_ ? document_->resolve_indentation(default_indentation_, detect_indentation_)
                  : default_indentation_;
    tab_size_ = indentation.tab_size;
    insert_spaces_ = indentation.insert_spaces;
    if (controller_) {
        controller_->set_tab_size(tab_size_);
        controller_->set_use_tab_stops(use_tab_stops_);
    }
}

void EditorView::refresh_indentation() {
    take_indentation();
    clear_layouts();
    rows_.reset();
    viewport()->update();
}

void EditorView::set_document(std::shared_ptr<core::Document> document) {
    if (document != document_) {
        find_scope_.reset();
        diagnostic_marks_.reset();
        end_drag();
        since_multi_click_.invalidate();
    }
    document_ = std::move(document);
    controller_ = document_ ? std::make_unique<core::EditController>(*document_) : nullptr;
    if (controller_) {
        controller_->set_row_source([this] { return rows(); });
    }
    take_indentation();
    max_line_width_ = 0;
    typed_since_move_ = false;
    highlights_.clear();
    clear_layouts();
    rows_.reset();
    animator_->stop();
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(0);
    update_scroll_bars();
    viewport()->update();
    emit content_changed();
}

void EditorView::set_wrapping(Wrapping wrapping, std::size_t column) {
    column = std::max<std::size_t>(column, 1);
    if (wrapping == wrapping_ && column == wrap_column_) {
        return;
    }
    animator_->finish();
    const TextPlace place = top_place();
    set_wrap_mode(wrapping, column);
    horizontalScrollBar()->setValue(0);
    reflow(place, 0);
}

void EditorView::set_wrap_mode(Wrapping wrapping, std::size_t column) {
    wrapping_ = wrapping;
    wrap_column_ = std::max<std::size_t>(column, 1);
    // The scroll bar of wrapped text is always there: its coming and going would change the width
    // that the rows are made for.
    setVerticalScrollBarPolicy(wrapping == Wrapping::off ? Qt::ScrollBarAsNeeded
                                                         : Qt::ScrollBarAlwaysOn);
}

void EditorView::set_document(std::shared_ptr<core::Document> document, Wrapping wrapping,
                              std::size_t column) {
    // Layouts and rows of the document shown now are of no use to the next one.
    rows_.reset();
    clear_layouts();
    set_wrap_mode(wrapping, column);
    set_document(std::move(document));
}

const core::RowMap* EditorView::rows() const {
    sync_rows();
    return rows_ ? &*rows_ : nullptr;
}

std::optional<core::WrapOptions> EditorView::wrap_options() const {
    if (wrapping_ == Wrapping::off || !document_) {
        return std::nullopt;
    }
    const QFontMetricsF metrics(font());
    const qreal advance = std::max<qreal>(1, metrics.horizontalAdvance(QLatin1Char('M')));
    const auto fits = static_cast<std::size_t>(
        std::max<qreal>(1, std::floor((text_width() - caret_width) / advance)));
    const std::size_t column = wrapping_ == Wrapping::view     ? fits
                               : wrapping_ == Wrapping::column ? wrap_column_
                                                               : std::min(fits, wrap_column_);
    // U+4E2D stands for the full-width characters.
    const qreal full_width = metrics.horizontalAdvance(QChar(0x4E2D)) / advance;
    return core::WrapOptions{tab_size_, column, std::max<qreal>(1, full_width)};
}

void EditorView::sync_rows() const {
    if (!document_ || wrapping_ == Wrapping::off) {
        rows_.reset();
        return;
    }
    if (rows_ && rows_version_ == document_->version()) {
        return;
    }
    const core::WrapOptions options = rows_ ? rows_->options() : *wrap_options();
    rows_.emplace(document_->text(), options);
    rows_version_ = document_->version();
}

void EditorView::apply_rows(const core::DocumentChange& change) {
    if (rows_ && rows_version_ + 1 == change.version) {
        rows_->apply(change, document_->text());
        rows_version_ = change.version;
    }
}

void EditorView::rewrap() {
    const std::optional<core::WrapOptions> wanted = wrap_options();
    if (rows_ ? wanted == rows_->options() : !wanted) {
        return;
    }
    animator_->finish();
    reflow(top_place(), verticalScrollBar()->value() % line_height_);
}

void EditorView::reflow(const TextPlace& place, int pixels) {
    clear_layouts();
    rows_.reset();
    max_line_width_ = 0;
    update_scroll_bars();
    verticalScrollBar()->setValue(static_cast<int>(row_of_place(place)) * line_height_ + pixels);
    viewport()->update();
}

EditorView::TextPlace EditorView::top_place() const {
    if (!document_) {
        return {};
    }
    const auto row = static_cast<std::size_t>(verticalScrollBar()->value() / line_height_);
    if (!rows_) {
        return {row, 0};
    }
    // The rows can be those of an earlier text, whose lines the current one need not have.
    const std::size_t line = std::min(rows_->line_of(row), document_->text().line_count() - 1);
    const auto layout = layout_line(line);
    const std::size_t part =
        std::min(row - std::min(row, rows_->first_row(line)), layout->text.row_count() - 1);
    return {line, layout->text.begin(part)};
}

std::size_t EditorView::row_of_place(const TextPlace& place) const {
    if (!document_) {
        return 0;
    }
    const std::size_t line = std::min(place.line, document_->text().line_count() - 1);
    if (!rows_) {
        return line;
    }
    const auto layout = layout_line(line);
    return rows_->first_row(line) +
           layout->text.row_of(
               std::min(place.column, static_cast<std::size_t>(layout->text.text().size())));
}

std::size_t EditorView::row_count() const {
    if (!document_) {
        return 0;
    }
    return rows_ ? rows_->row_count() : document_->text().line_count();
}

std::size_t EditorView::first_row(std::size_t line) const {
    return rows_ ? rows_->first_row(line) : line;
}

std::size_t EditorView::line_of_row(std::size_t row) const {
    return rows_ ? rows_->line_of(row) : std::min(row, document_->text().line_count() - 1);
}

void EditorView::document_changed_elsewhere() {
    find_scope_.reset();
    show_changed_elsewhere();
}

void EditorView::show_changed_elsewhere() {
    // The selections may have been moved out of the tab stops, which ends a snippet session and
    // takes its marks away.
    if (controller_) {
        controller_->in_snippet();
    }
    typed_since_move_ = false;
    rewrap();
    update_scroll_bars();
    viewport()->update();
    emit content_changed();
}

void EditorView::document_changed_elsewhere(const core::DocumentChange& change) {
    if (controller_) {
        controller_->follow_outside_change(change);
    }
    update_layouts(change);
    apply_rows(change);
    follow_find_scope(change);
    show_changed_elsewhere();
    typed_since_move_ = true;
}

void EditorView::select_range(core::Selection range) {
    if (controller_) {
        apply(controller_->select(range));
        ensure_cursor_visible();
    }
}

void EditorView::select_ranges(std::vector<core::Selection> ranges, std::size_t primary) {
    if (controller_) {
        apply(controller_->select_ranges(std::move(ranges), primary));
        ensure_cursor_visible();
    }
}

void EditorView::replace_ranges(std::vector<core::Edit> edits,
                                std::optional<core::Selection> selection_after) {
    if (controller_) {
        apply(controller_->replace_ranges(std::move(edits), selection_after));
    }
}

void EditorView::set_highlighter(std::shared_ptr<const core::Highlighter> highlighter) {
    highlighter_ = std::move(highlighter);
    clear_layouts();
    painted_highlighter_version_ = highlighter_ ? highlighter_->version() : 0;
    viewport()->update();
}

void EditorView::refresh_highlighting() {
    if (!highlighter_ || highlighter_->version() == painted_highlighter_version_) {
        return;
    }
    painted_highlighter_version_ = highlighter_->version();
    if (!document_ || line_height_ <= 0) {
        viewport()->update();
        return;
    }
    sync_rows();
    const int scroll = verticalScrollBar()->value();
    const std::size_t first = line_of_row(static_cast<std::size_t>(scroll / line_height_));
    const std::size_t last =
        line_of_row(static_cast<std::size_t>((scroll + viewport()->height()) / line_height_)) + 1;
    QRegion changed;
    const auto repaint = [&](std::size_t line) {
        const int y = static_cast<int>(first_row(line)) * line_height_ - scroll;
        const auto rows = static_cast<int>(rows_ ? rows_->rows_of(line) : 1);
        changed += QRect(0, y, viewport()->width(), rows * line_height_);
    };
    // Only the lines in view are asked for spans; a layout made from spans elsewhere is dropped
    // and made again when it comes into view.
    for (auto layout = layouts_.begin(); layout != layouts_.end();) {
        auto& [line, cached] = *layout;
        const bool in_view = line >= first && line < last;
        if (cached.stale || !cached.layout->spans ||
            (in_view && *cached.layout->spans == span_digest(line))) {
            ++layout;
            continue;
        }
        if (in_view) {
            repaint(line);
        }
        if (cached.layout->chunked()) {
            cached.stale = true;
            ++layout;
        } else {
            layout = layouts_.erase(layout);
        }
    }
    if (!changed.isEmpty()) {
        viewport()->update(changed);
    }
}

std::size_t EditorView::span_digest(std::size_t line) const {
    std::size_t digest = 0;
    for (const core::HighlightSpan& span : highlighter_->spans(line)) {
        digest = digest * 1000003 ^ (span.begin * 31 + span.end);
        digest = digest * 1000003 ^ std::hash<std::string_view>{}(span.scope);
    }
    return digest;
}

void EditorView::set_diagnostic_marks(std::shared_ptr<const core::DiagnosticMarks> marks) {
    diagnostic_marks_ = std::move(marks);
    viewport()->update();
}

void EditorView::draw_squiggle(QPainter& painter, qreal from, qreal to, qreal bottom,
                               const QColor& color, bool dots) const {
    // VS Code's tiles: a zigzag of three polygons in 6 by 3, and three dots in 12 by 3.
    const qreal scale = diagnostic_scale_;
    const qreal top = bottom - 3 * scale;
    painter.save();
    painter.setClipRect(QRectF(from, top, to - from, 3 * scale), Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    if (dots) {
        for (const int center : {1, 5, 9}) {
            painter.drawEllipse(QPointF(from + center * scale, top + scale), scale, scale);
        }
    } else {
        const QPolygonF zigzag[] = {
            QPolygonF({{5.5, 0}, {2.5, 3}, {1.1, 3}, {4.1, 0}}),
            QPolygonF({{4, 0}, {6, 2}, {6, 0.6}, {5.4, 0}}),
            QPolygonF({{0, 2}, {1, 3}, {2.4, 3}, {0, 0.6}}),
        };
        const qreal period = 6 * scale;
        // Tiles left of the view are not looked at, whatever the length of the line.
        qreal x = from + std::floor(std::max<qreal>(0, -from) / period) * period;
        for (; x < std::min<qreal>(to, viewport()->width()); x += period) {
            const QTransform place = QTransform::fromTranslate(x, top).scale(scale, scale);
            for (const QPolygonF& part : zigzag) {
                painter.drawPolygon(place.map(part));
            }
        }
    }
    painter.restore();
}

void EditorView::set_find_scope(std::optional<core::Match> scope) {
    find_scope_ = scope;
    viewport()->update();
}

void EditorView::follow_find_scope(const core::DocumentChange& change) {
    if (find_scope_) {
        find_scope_ = core::follow_search_scope(document_->text(), *find_scope_, change);
    }
}

void EditorView::set_highlights(std::vector<core::Match> highlights) {
    highlights_ = std::move(highlights);
    viewport()->update();
}

int EditorView::gutter_width() const {
    if (!document_) {
        return 0;
    }
    const int digits =
        std::max(3, static_cast<int>(QString::number(document_->text().line_count()).size()));
    return digits * char_width_ + 2 * gutter_padding_;
}

int EditorView::text_origin_x() const {
    return gutter_width() + text_padding_ - horizontalScrollBar()->value();
}

int EditorView::text_width() const {
    return viewport()->width() - gutter_width() - 2 * text_padding_;
}

int EditorView::scroll_width(qreal end) const {
    // Wrapped rows that fit need no scrolling, not even for the room after them.
    const int width = static_cast<int>(end);
    return !wraps_at_view() || width > text_width() ? width : 0;
}

bool EditorView::wraps_at_view() const {
    return wrapping_ == Wrapping::view || wrapping_ == Wrapping::bounded;
}

QList<QTextLayout::FormatRange> EditorView::syntax_formats(const core::TokenTheme& token_theme,
                                                           std::size_t line, qsizetype size) const {
    QList<QTextLayout::FormatRange> formats;
    const std::string_view root = highlighter_->root_scope();
    for (const core::HighlightSpan& span : highlighter_->spans(line)) {
        const qsizetype begin = static_cast<qsizetype>(span.begin);
        const qsizetype end = std::min(static_cast<qsizetype>(span.end), size);
        if (begin >= end) {
            continue;
        }
        const std::string_view stack[] = {root, span.scope};
        const core::TokenStyle style = token_theme.style_for(stack);
        QTextCharFormat format;
        if (style.foreground) {
            format.setForeground(to_color(*style.foreground));
        }
        if (style.background) {
            format.setBackground(to_color(*style.background));
        }
        if (const std::uint8_t bits = style.font_style.value_or(0); bits != 0) {
            format.setFontWeight((bits & core::FontStyle::bold) ? QFont::Bold : QFont::Normal);
            format.setFontItalic((bits & core::FontStyle::italic) != 0);
            format.setFontUnderline((bits & core::FontStyle::underline) != 0);
            format.setFontStrikeOut((bits & core::FontStyle::strikethrough) != 0);
        }
        if (format.properties().isEmpty()) {
            continue;
        }
        formats.push_back({static_cast<int>(begin), static_cast<int>(end - begin), format});
    }
    return formats;
}

std::shared_ptr<EditorView::ShownLine> EditorView::layout_line(std::size_t line) const {
    if (layout_version_ != document_->version()) {
        layouts_.clear();
        layout_version_ = document_->version();
    }
    const auto found = layouts_.find(line);
    if (found != layouts_.end() && !found->second.stale) {
        found->second.used = ++layout_clock_;
        return found->second.layout;
    }
    auto layout = build_layout(line);
    if (found != layouts_.end()) {
        if (layout->chunked()) {
            layout->text.row(0).keep_widths(found->second.layout->text.row(0),
                                            found->second.unchanged);
        }
        found->second = {layout, ++layout_clock_};
        return layout;
    }
    const std::size_t capacity = layout_capacity();
    if (layouts_.size() >= capacity) {
        std::vector<std::uint64_t> stamps;
        stamps.reserve(layouts_.size());
        for (const auto& entry : layouts_) {
            stamps.push_back(entry.second.used);
        }
        const auto quarter = stamps.begin() + static_cast<std::ptrdiff_t>(stamps.size() / 4);
        std::nth_element(stamps.begin(), quarter, stamps.end());
        std::erase_if(layouts_, [&](const auto& entry) { return entry.second.used < *quarter; });
    }
    layouts_[line] = {layout, ++layout_clock_};
    return layout;
}

std::size_t EditorView::layout_capacity() const {
    const std::size_t in_view = static_cast<std::size_t>(viewport()->height() / line_height_ + 2);
    return std::max<std::size_t>(256, 2 * in_view);
}

void EditorView::clear_layouts() {
    layouts_.clear();
}

void EditorView::update_layouts(const core::DocumentChange& change) {
    if (layout_version_ + 1 != change.version) {
        layouts_.clear();
        layout_version_ = change.version;
        return;
    }
    layout_version_ = change.version;
    for (const core::TextChange& edit : change.changes) {
        const std::size_t first = edit.range.start.line;
        const std::size_t last = edit.range.end.line;
        const std::size_t inserted = static_cast<std::size_t>(std::ranges::count(edit.text, '\n'));
        // A long line keeps the widths before the edit, so that the text there does not move.
        const auto edited = layouts_.find(first);
        if (edited != layouts_.end() && edited->second.layout->chunked()) {
            edited->second.stale = true;
            edited->second.unchanged = std::min(edited->second.unchanged, edit.range.start.column);
        } else {
            layouts_.erase(first);
        }
        std::erase_if(layouts_, [&](const auto& entry) {
            return entry.first > first && entry.first <= last;
        });
        if (inserted == last - first) {
            continue;
        }
        std::vector<std::pair<std::size_t, CachedLayout>> moved;
        for (auto it = layouts_.begin(); it != layouts_.end();) {
            if (it->first > last) {
                moved.emplace_back(it->first - last + first + inserted, std::move(it->second));
                it = layouts_.erase(it);
            } else {
                ++it;
            }
        }
        layouts_.insert(std::make_move_iterator(moved.begin()),
                        std::make_move_iterator(moved.end()));
    }
}

std::shared_ptr<EditorView::ShownLine> EditorView::build_layout(std::size_t line) const {
    const std::string content = document_->text().line(line);
    QString text = to_qstring(content);
    std::vector<int> control_columns;
    if (render_control_characters_) {
        // Through a pointer: the line can be long, and each access by index is checked.
        QChar* const units = text.data();
        for (int i = 0; i < text.size(); ++i) {
            const char16_t c = units[i].unicode();
            if ((c < 0x20 && c != u'\t') || c == 0x7f) {
                // The Control Pictures block has one symbol for each, as many columns as the
                // character.
                units[i] = QChar(c == 0x7f ? 0x2421 : 0x2400 + c);
                control_columns.push_back(i);
            }
        }
    }
    QList<QTextLayout::FormatRange> formats;
    std::optional<std::size_t> spans;
    if (highlighter_ && colors_ && colors_->token_theme()) {
        formats = syntax_formats(*colors_->token_theme(), line, text.size());
        spans = span_digest(line);
    }
    // A tab stop is a whole number of spaces, at the fraction of a pixel that the layout places
    // them at, so that text after a tab lines up with text after spaces.
    const QFontMetricsF metrics(font());
    const ChunkedLine::Style style{
        font(), metrics.horizontalAdvance(QLatin1Char(' ')) * static_cast<qreal>(tab_size_),
        metrics.horizontalAdvance(QLatin1Char('M'))};
    LineLayout::Wrap wrap;
    if (rows_) {
        const core::LineBreaks breaks = core::break_line(content, rows_->options());
        std::size_t byte = 0;
        std::size_t column = 0;
        for (std::size_t i = 0; i < breaks.starts.size(); ++i) {
            for (; byte < breaks.starts[i]; ++byte) {
                const auto unit = static_cast<unsigned char>(content[byte]);
                if ((unit & 0xC0u) != 0x80u) {
                    column += unit >= 0xF0 ? 2 : 1;
                }
            }
            wrap.breaks.push_back({column, breaks.columns[i]});
        }
        wrap.indent_end = breaks.indent > 0 ? content.find_first_not_of(" \t") : 0;
        wrap.tab_size = rows_->options().tab_size;
    }
    return std::make_shared<ShownLine>(ShownLine{
        LineLayout(std::move(text), std::move(formats), style, std::move(wrap), &layouts_built_),
        std::move(control_columns), spans});
}

QRect EditorView::cursor_rect(std::size_t offset) const {
    if (!document_) {
        return {};
    }
    sync_rows();
    const core::Position position = document_->text().position_at(offset);
    const auto layout = layout_line(position.line);
    const std::size_t part = caret_part(*layout, position.column, offset);
    const int x =
        text_origin_x() +
        static_cast<int>(layout->text.left(part) +
                         layout->text.row(part).x_of(position.column - layout->text.begin(part)));
    const std::size_t row = first_row(position.line) + part;
    const int y = static_cast<int>(row) * line_height_ - verticalScrollBar()->value();
    return QRect(x, y, caret_width, line_height_);
}

std::size_t EditorView::offset_at(const QPoint& point) const {
    return hit_at(point).offset;
}

EditorView::Hit EditorView::hit_at(const QPoint& point) const {
    if (!document_) {
        return {};
    }
    sync_rows();
    const int y = std::max(0, point.y() + verticalScrollBar()->value());
    const auto row = static_cast<std::size_t>(y / line_height_);
    // As in VS Code, whatever is below the last row stands for the end of the text.
    if (row >= row_count()) {
        return {document_->text().size(), false};
    }
    return hit_at_row(row, point.x() - text_origin_x());
}

EditorView::Hit EditorView::hit_at_row(std::size_t row, qreal x) const {
    const std::size_t line = line_of_row(row);
    const auto layout = layout_line(line);
    const std::size_t part = row - first_row(line);
    const std::size_t column = layout->text.column_at(part, x);
    return {document_->text().offset_at({line, column}),
            part + 1 < layout->text.row_count() && column == layout->text.end(part)};
}

std::size_t EditorView::caret_part(const ShownLine& line, std::size_t column,
                                   std::size_t offset) const {
    const std::size_t part = line.text.row_of(column);
    const bool earlier =
        part > 0 && column == line.text.begin(part) && controller_ && controller_->ends_row(offset);
    return earlier ? part - 1 : part;
}

void EditorView::update_scroll_bars() {
    sync_rows();
    const int rows = static_cast<int>(row_count());
    const int bottom = scroll_beyond_last_line_ ? (rows - 1) * line_height_
                                                : rows * line_height_ - viewport()->height();
    verticalScrollBar()->setRange(0, std::max(0, bottom));
    verticalScrollBar()->setPageStep(viewport()->height());
    const int available = text_width();
    // VS Code counts no columns beyond the last one while lines wrap at the width of the view.
    // The caret after the longest line needs room in any case.
    const std::int64_t beyond =
        wraps_at_view() ? char_width_
                        : std::max<std::int64_t>(
                              std::int64_t{scroll_beyond_last_column_} * char_width_, caret_width);
    const std::int64_t end = max_line_width_ + beyond - available;
    horizontalScrollBar()->setRange(
        0, static_cast<int>(std::clamp<std::int64_t>(end, 0, std::numeric_limits<int>::max())));
    horizontalScrollBar()->setPageStep(available);
}

void EditorView::ensure_cursor_visible() {
    if (!document_) {
        return;
    }
    sync_rows();
    const std::size_t active = document_->selections().primary().active;
    const core::Position position = document_->text().position_at(active);
    const auto layout = layout_line(position.line);
    const std::size_t part = caret_part(*layout, position.column, active);
    const int top = static_cast<int>(first_row(position.line) + part) * line_height_;
    // Against where the view is going, so that movements asked for in quick succession add up.
    QPoint wanted = animator_->target();
    if (top < wanted.y()) {
        wanted.setY(top);
    } else if (top + line_height_ > wanted.y() + viewport()->height()) {
        wanted.setY(top + line_height_ - viewport()->height());
    }

    const int available = text_width();
    ChunkedLine& row = layout->text.row(part);
    const std::size_t column = position.column - layout->text.begin(part);
    const qreal left = layout->text.left(part);
    // The parts of the row that are going to be on screen are laid out first, since their measured
    // widths can move the caret.
    const qreal estimate = row.x_of(column);
    row.columns_between(estimate - available, estimate + available);
    const int x = static_cast<int>(left + row.x_of(column));
    max_line_width_ = std::max(max_line_width_, scroll_width(left + row.width()));
    update_scroll_bars();
    if (x < wanted.x()) {
        wanted.setX(x);
    } else if (x + caret_width > wanted.x() + available) {
        wanted.setX(x + caret_width - available);
    }
    reveal(wanted);
}

void EditorView::reveal(QPoint position) {
    if (position == animator_->target()) {
        return;
    }
    // A drag follows the pointer, so what it uncovers shows at once.
    if (!smooth_scrolling_ || mouse_drag_ != MouseDrag::none) {
        animator_->scroll_to(position, false);
        return;
    }
    // VS Code moves a line or less up or down at once, so that typing and the arrow keys do not
    // lag; sideways it moves over time.
    if (std::abs(position.y() - verticalScrollBar()->value()) <= line_height_) {
        animator_->scroll_to({horizontalScrollBar()->value(), position.y()}, false);
    }
    animator_->scroll_to(position, true);
}

QPoint EditorView::scroll_target() const {
    return animator_->target();
}

void EditorView::scroll_to(QPoint position) {
    animator_->scroll_to(position, false);
}

void EditorView::reveal_in_center(std::size_t offset) {
    if (!document_) {
        return;
    }
    sync_rows();
    const core::Text& text = document_->text();
    offset = std::min(offset, text.size());
    const core::Position position = text.position_at(offset);
    const auto layout = layout_line(position.line);
    const std::size_t part = caret_part(*layout, position.column, offset);
    const int top = static_cast<int>(first_row(position.line) + part) * line_height_;
    QPoint wanted = animator_->target();
    wanted.setY(std::max(0, top - (viewport()->height() - line_height_) / 2));
    reveal(wanted);
}

bool EditorView::scrolling() const {
    return animator_->moving();
}

void EditorView::set_scroll_clock(std::function<std::int64_t()> now) {
    animator_->set_clock(std::move(now));
}

void EditorView::restart_caret_blink() {
    caret_visible_ = true;
    if (hasFocus() && QApplication::cursorFlashTime() > 0) {
        caret_timer_.start();
    }
}

void EditorView::apply(const core::EditOutcome& outcome) {
    if (!outcome.changed_anything()) {
        return;
    }
    typed_since_move_ = outcome.change.has_value();
    if (outcome.change) {
        update_layouts(*outcome.change);
        apply_rows(*outcome.change);
        follow_find_scope(*outcome.change);
        // The width of the line numbers, and with it of the text, follows the number of lines.
        rewrap();
        update_scroll_bars();
    }
    if (!hold_reveal_) {
        ensure_cursor_visible();
    }
    restart_caret_blink();
    viewport()->update();
    if (outcome.change) {
        emit text_changed(*outcome.change);
        emit content_changed();
    }
    if (outcome.selections_changed) {
        emit selections_changed();
    }
}

void EditorView::move(core::Motion motion, bool extend) {
    if (controller_) {
        apply(controller_->move(motion, extend));
    }
}

core::TypingRules EditorView::typing_rules() const {
    core::TypingRules rules = typing_rules_source_ ? typing_rules_source_() : core::TypingRules{};
    rules.highlighter = highlighter_.get();
    rules.indentation = {tab_size_, insert_spaces_};
    return rules;
}

void EditorView::type_text(const QString& text) {
    const std::string bytes = text.toUtf8().toStdString();
    // Pairs are completed for one typed character, not for a word that an input method commits.
    if (text.toUcs4().size() != 1) {
        apply(controller_->type(bytes));
        emit typed(text);
        return;
    }
    apply(controller_->type_character(bytes, typing_rules()));
    if (controller_) {
        apply(controller_->close_typed_pair());
    }
    emit typed(text);
}

void EditorView::complete(const core::Completion& completion) {
    if (controller_) {
        core::Completion indented = completion;
        indented.insert_spaces = insert_spaces_;
        if (indented.snippet) {
            indented.variables.clipboard = QApplication::clipboard()->text().toStdString();
            indented.variables.time = snippet_time(QDateTime::currentDateTime());
            indented.variables.random = snippet_random;
        }
        apply(controller_->complete(indented));
        emit tab_stop_changed();
    }
}

bool EditorView::in_snippet() const {
    return controller_ && controller_->in_snippet();
}

std::optional<core::SnippetSession::Choice> EditorView::snippet_choice() const {
    return controller_ ? controller_->snippet_choice() : std::nullopt;
}

void EditorView::accept_snippet_choice(std::size_t option) {
    if (controller_) {
        apply(controller_->accept_snippet_choice(option));
        viewport()->update();
        emit tab_stop_changed();
    }
}

bool EditorView::has_previous_tab_stop() const {
    return controller_ && controller_->has_previous_tab_stop();
}

// A snippet session can end without the selections changing, and its marks go then all the same.
void EditorView::next_tab_stop() {
    if (controller_) {
        apply(controller_->next_tab_stop());
        viewport()->update();
        emit tab_stop_changed();
    }
}

void EditorView::previous_tab_stop() {
    if (controller_) {
        apply(controller_->previous_tab_stop());
        viewport()->update();
        emit tab_stop_changed();
    }
}

void EditorView::leave_snippet() {
    if (controller_) {
        apply(controller_->leave_snippet());
        viewport()->update();
        emit tab_stop_changed();
    }
}

void EditorView::delete_backward() {
    if (controller_) {
        apply(controller_->delete_backward(typing_rules()));
    }
}

void EditorView::delete_word_left() {
    if (controller_) {
        apply(controller_->delete_word_left());
    }
}

void EditorView::delete_word_right() {
    if (controller_) {
        apply(controller_->delete_word_right());
    }
}

void EditorView::delete_forward() {
    if (controller_) {
        apply(controller_->delete_forward());
    }
}

void EditorView::move_by_page(bool down, bool extend) {
    if (!controller_) {
        return;
    }
    const int lines = std::max(1, viewport()->height() / line_height_ - 1);
    apply(controller_->move(down ? core::Motion::down : core::Motion::up, extend,
                            static_cast<std::size_t>(lines)));
}

void EditorView::undo() {
    if (controller_) {
        apply(controller_->undo());
    }
}

void EditorView::redo() {
    if (controller_) {
        apply(controller_->redo());
    }
}

void EditorView::copy() {
    if (!controller_) {
        return;
    }
    const core::CopiedText copied = controller_->copied_text();
    if (copied.text.empty()) {
        return;
    }
    auto* data = new QMimeData;
    data->setText(to_qstring(copied.text));
    if (copied.whole_line || !copied.pieces.empty()) {
        QJsonObject metadata{{line_marker_key, copied.whole_line}};
        if (!copied.pieces.empty()) {
            QJsonArray pieces;
            for (const std::string& piece : copied.pieces) {
                pieces.append(to_qstring(piece));
            }
            metadata.insert(pieces_key, pieces);
        }
        data->setData(line_marker_format, QJsonDocument(metadata).toJson(QJsonDocument::Compact));
    }
    QGuiApplication::clipboard()->setMimeData(data);
}

void EditorView::cut() {
    if (!controller_) {
        return;
    }
    const core::CopiedText copied = controller_->copied_text();
    if (copied.text.empty()) {
        return;
    }
    copy();
    apply(controller_->delete_cut());
}

void EditorView::paste() {
    if (controller_) {
        const QClipboard* clipboard = QGuiApplication::clipboard();
        apply(controller_->paste(clipboard->text().toUtf8().toStdString(),
                                 is_marked_as_line(clipboard->mimeData()),
                                 copied_pieces(clipboard->mimeData())));
    }
}

EditorView::OccurrenceSession* EditorView::occurrence_session(const OccurrenceSource& source) {
    if (occurrence_session_ && (document_->selections() != occurrence_session_->selections ||
                                (occurrence_session_->uses_find_options &&
                                 (occurrence_session_->match_case != source.match_case ||
                                  occurrence_session_->whole_word != source.whole_word)))) {
        occurrence_session_.reset();
    }
    return occurrence_session_ ? &*occurrence_session_ : nullptr;
}

std::optional<EditorView::OccurrenceSession>
EditorView::begin_occurrence_session(const OccurrenceSource& source) const {
    core::Query query;
    std::optional<core::Selection> first;
    bool uses_find_options = true;
    if (!source.find_text.empty()) {
        query = {.pattern = source.find_text,
                 .match_case = source.match_case,
                 .whole_word = source.whole_word};
    } else {
        auto occurrence = controller_->occurrence_query(source.match_case, source.whole_word);
        if (!occurrence) {
            return std::nullopt;
        }
        query = std::move(occurrence->query);
        first = occurrence->first;
        const auto& selections = document_->selections();
        uses_find_options = !(selections.all().size() == 1 && selections.primary().empty());
    }
    auto search = core::Search::create(query);
    if (!search) {
        return std::nullopt;
    }
    return OccurrenceSession{.first = first,
                             .search = std::move(*search),
                             .selections = document_->selections(),
                             .uses_find_options = uses_find_options,
                             .match_case = source.match_case,
                             .whole_word = source.whole_word};
}

void EditorView::add_next_occurrence(const OccurrenceSource& source) {
    add_occurrence(source, true);
}

void EditorView::add_previous_occurrence(const OccurrenceSource& source) {
    add_occurrence(source, false);
}

void EditorView::add_cursors_vertically(bool down) {
    if (controller_) {
        apply(controller_->add_cursors_vertically(down));
    }
}

void EditorView::add_cursors_to_line_ends() {
    if (controller_) {
        apply(controller_->add_cursors_to_line_ends());
    }
}

void EditorView::jump_to_bracket() {
    if (controller_) {
        apply(controller_->jump_to_bracket(highlighter_.get()));
        ensure_cursor_visible();
    }
}

void EditorView::comment_lines(core::LineCommentType type, const core::CommentOptions& options) {
    if (controller_) {
        apply(controller_->comment_lines(type, options));
    }
}

void EditorView::toggle_block_comment(const core::CommentOptions& options) {
    if (controller_) {
        apply(controller_->toggle_block_comment(options));
    }
}

void EditorView::expand_selection() {
    if (controller_) {
        apply(controller_->expand_selection(highlighter_.get()));
    }
}

void EditorView::shrink_selection() {
    if (controller_) {
        apply(controller_->shrink_selection());
    }
}

void EditorView::add_occurrence(const OccurrenceSource& source, bool next) {
    if (!controller_) {
        return;
    }
    OccurrenceSession* session = occurrence_session(source);
    if (!session) {
        if (document_->selections().all().size() > 1 &&
            !controller_->selections_share_text(source.match_case)) {
            // Several selections of different text have no single thing to look for: each caret
            // grows to its word, and the next press searches from there.
            apply(controller_->expand_carets_to_words());
            return;
        }
        occurrence_session_ = begin_occurrence_session(source);
        if (!occurrence_session_) {
            return;
        }
        session = &*occurrence_session_;
    }
    if (session->first) {
        const core::Selection first = *session->first;
        session->first.reset();
        apply(controller_->add_selection(first));
    } else {
        apply(next ? controller_->add_next_occurrence(session->search)
                   : controller_->add_previous_occurrence(session->search));
    }
    session->selections = document_->selections();
}

bool EditorView::select_all_occurrences(const OccurrenceSource& source, std::size_t limit) {
    if (!controller_) {
        return false;
    }
    const OccurrenceSession* session = occurrence_session(source);
    std::optional<OccurrenceSession> started;
    if (!session) {
        started = begin_occurrence_session(source);
        if (!started) {
            return false;
        }
        session = &*started;
    }
    const bool truncated = select_all_matches(session->search, limit);
    occurrence_session_.reset();
    return truncated;
}

bool EditorView::select_all_matches(const core::Search& search, std::size_t limit) {
    if (!controller_) {
        return false;
    }
    const auto result = controller_->select_all_occurrences(search, limit, find_scope_);
    apply(result.outcome);
    return result.truncated;
}

void EditorView::select_all() {
    if (controller_) {
        apply(controller_->select_all());
    }
}

void EditorView::move_lines(bool down) {
    if (controller_) {
        apply(controller_->move_lines(down));
    }
}

void EditorView::copy_lines(bool down) {
    if (controller_) {
        apply(controller_->copy_lines(down));
    }
}

void EditorView::duplicate_selection() {
    if (controller_) {
        apply(controller_->duplicate_selection());
    }
}

void EditorView::delete_lines() {
    if (controller_) {
        apply(controller_->delete_lines());
    }
}

void EditorView::insert_line(bool below) {
    if (controller_) {
        apply(below ? controller_->insert_line_after(typing_rules())
                    : controller_->insert_line_before(typing_rules()));
    }
}

void EditorView::join_lines() {
    if (controller_) {
        apply(controller_->join_lines());
    }
}

void EditorView::sort_lines(bool descending) {
    if (controller_) {
        apply(controller_->sort_lines(descending));
    }
}

void EditorView::tab() {
    if (controller_) {
        apply(controller_->tab(typing_rules()));
    }
}

void EditorView::indent_lines() {
    if (controller_) {
        apply(controller_->indent_lines(insert_spaces_, typing_rules()));
    }
}

void EditorView::outdent_lines() {
    if (controller_) {
        apply(controller_->outdent_lines(insert_spaces_, typing_rules()));
    }
}

bool EditorView::focusNextPrevChild(bool) {
    return false;
}

void EditorView::keyPressEvent(QKeyEvent* event) {
    refresh_definition_pointer(modifiers_of(event));
    notify_pointer(modifiers_of(event), true);
    if (!controller_) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    struct Binding {
        QKeySequence::StandardKey key;
        core::Motion motion;
        bool extend;
    };
    static const Binding motions[] = {
        {QKeySequence::MoveToNextChar, core::Motion::right, false},
        {QKeySequence::MoveToPreviousChar, core::Motion::left, false},
        {QKeySequence::MoveToNextLine, core::Motion::down, false},
        {QKeySequence::MoveToPreviousLine, core::Motion::up, false},
        {QKeySequence::MoveToStartOfLine, core::Motion::home, false},
        {QKeySequence::MoveToEndOfLine, core::Motion::line_end, false},
        {QKeySequence::MoveToStartOfDocument, core::Motion::document_start, false},
        {QKeySequence::MoveToEndOfDocument, core::Motion::document_end, false},
        {QKeySequence::MoveToNextWord, core::Motion::word_right, false},
        {QKeySequence::MoveToPreviousWord, core::Motion::word_left, false},
        {QKeySequence::SelectNextChar, core::Motion::right, true},
        {QKeySequence::SelectPreviousChar, core::Motion::left, true},
        {QKeySequence::SelectNextLine, core::Motion::down, true},
        {QKeySequence::SelectPreviousLine, core::Motion::up, true},
        {QKeySequence::SelectStartOfLine, core::Motion::home, true},
        {QKeySequence::SelectEndOfLine, core::Motion::line_end, true},
        {QKeySequence::SelectStartOfDocument, core::Motion::document_start, true},
        {QKeySequence::SelectEndOfDocument, core::Motion::document_end, true},
        {QKeySequence::SelectNextWord, core::Motion::word_right, true},
        {QKeySequence::SelectPreviousWord, core::Motion::word_left, true},
    };
    for (const Binding& binding : motions) {
        if (event->matches(binding.key)) {
            move(binding.motion, binding.extend);
            return;
        }
    }

    if (event->matches(QKeySequence::MoveToNextPage) ||
        event->matches(QKeySequence::SelectNextPage)) {
        move_by_page(true, event->matches(QKeySequence::SelectNextPage));
    } else if (event->matches(QKeySequence::MoveToPreviousPage) ||
               event->matches(QKeySequence::SelectPreviousPage)) {
        move_by_page(false, event->matches(QKeySequence::SelectPreviousPage));
    } else if (event->matches(QKeySequence::Undo)) {
        undo();
    } else if (event->matches(QKeySequence::Redo)) {
        redo();
    } else if (event->matches(QKeySequence::Cut)) {
        cut();
    } else if (event->matches(QKeySequence::Copy)) {
        copy();
    } else if (event->matches(QKeySequence::Paste)) {
        paste();
    } else if (event->matches(QKeySequence::SelectAll)) {
        select_all();
    } else if (event->matches(QKeySequence::Delete)) {
        delete_forward();
    } else if (event->key() == Qt::Key_Backspace) {
        delete_backward();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        apply(controller_->insert_newline(typing_rules()));
    } else if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier) {
        tab();
    } else if (event->key() == Qt::Key_Backtab) {
        outdent_lines();
    } else if (event->key() == Qt::Key_Escape) {
        apply(controller_->keep_primary_selection());
    } else {
        const QString text = event->text();
        const bool has_command_modifier =
            event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
        // The first code point, not the first UTF-16 unit: half of a surrogate pair is not
        // printable.
        if (!text.isEmpty() && QChar::isPrint(text.toUcs4().first()) && !has_command_modifier) {
            type_text(text);
        } else {
            QAbstractScrollArea::keyPressEvent(event);
        }
        return;
    }
    event->accept();
}

QPoint EditorView::text_point(const QPoint& viewport_point) const {
    return {viewport_point.x() - text_origin_x(),
            std::max(0, viewport_point.y() + verticalScrollBar()->value())};
}

bool EditorView::has_multi_cursor_modifier(Qt::KeyboardModifiers modifiers) const {
    // Qt reports the Command key of macOS as the control modifier.
    return modifiers.testFlag(multi_cursor_modifier_ == core::MultiCursorModifier::alt
                                  ? Qt::AltModifier
                                  : Qt::ControlModifier);
}

bool EditorView::has_other_modifier(Qt::KeyboardModifiers modifiers) const {
    const Qt::KeyboardModifier multi = multi_cursor_modifier_ == core::MultiCursorModifier::alt
                                           ? Qt::AltModifier
                                           : Qt::ControlModifier;
    return (modifiers & (Qt::AltModifier | Qt::ControlModifier | Qt::MetaModifier) &
            ~Qt::KeyboardModifiers(multi)) != 0;
}

bool EditorView::is_definition_modifier(Qt::KeyboardModifiers modifiers) const {
    // Qt reports the Command key of macOS as the control modifier.
    const Qt::KeyboardModifier trigger = multi_cursor_modifier_ == core::MultiCursorModifier::alt
                                             ? Qt::ControlModifier
                                             : Qt::AltModifier;
    return (modifiers & (Qt::AltModifier | Qt::ControlModifier | Qt::MetaModifier |
                         Qt::ShiftModifier)) == Qt::KeyboardModifiers(trigger);
}

// The web address that the pointer is over.
std::optional<core::Link> EditorView::link_under(const QPoint& point) const {
    if (!links_ || point.x() < gutter_width()) {
        return std::nullopt;
    }
    auto link = core::link_at(document_->text(), hit_at(point).offset);
    if (link && !core::is_openable_link(link->url)) {
        link.reset();
    }
    return link;
}

std::optional<std::size_t> EditorView::character_at(const QPoint& point) const {
    if (!document_ || point.x() < gutter_width() || point.y() < 0 ||
        point.y() >= viewport()->height() || point.x() >= viewport()->width()) {
        return std::nullopt;
    }
    sync_rows();
    if (static_cast<std::size_t>((point.y() + verticalScrollBar()->value()) / line_height_) >=
        row_count()) {
        return std::nullopt;
    }
    const core::Text& text = document_->text();
    // The nearest edge between characters; the character is the one after it when the point is
    // right of the edge.
    std::size_t offset = hit_at(point).offset;
    if (point.x() < cursor_rect(offset).left()) {
        if (offset == 0 || text.position_at(offset).column == 0) {
            return std::nullopt;
        }
        do {
            --offset;
        } while (!text.is_char_boundary(offset));
    }
    if (offset >= text.line_end(text.position_at(offset).line)) {
        return std::nullopt;
    }
    return offset;
}

void EditorView::notify_pointer(Qt::KeyboardModifiers modifiers, bool by_key) {
    const bool key = is_definition_modifier(modifiers);
    if (by_key && key == hover_definition_key_) {
        return;
    }
    hover_definition_key_ = key;
    std::optional<std::size_t> character;
    if (controller_ && pointer_inside_ && mouse_drag_ == MouseDrag::none) {
        character = character_at(pointer_);
    }
    emit pointer_moved(character, key);
}

void EditorView::refresh_definition_pointer(Qt::KeyboardModifiers modifiers) {
    std::optional<std::pair<std::size_t, std::size_t>> word;
    std::optional<core::Link> link;
    std::size_t offset = 0;
    if (controller_ && pointer_inside_ && mouse_drag_ == MouseDrag::none &&
        is_definition_modifier(modifiers) && pointer_.x() >= gutter_width()) {
        offset = hit_at(pointer_).offset;
        link = link_under(pointer_);
        // The pointer has to be over the word: past the end of a line, the offset of the line's
        // end is next to a word that the pointer is not over.
        if (const auto found = link ? std::nullopt : core::word_at(document_->text(), offset)) {
            const QRect first = cursor_rect(found->start());
            const QRect last = cursor_rect(found->end());
            if (first.top() != last.top() ||
                (first.left() <= pointer_.x() && pointer_.x() < last.left())) {
                word = std::pair(found->start(), found->end());
            }
        }
    }
    if (word == pointed_word_ && link == pointed_link_) {
        return;
    }
    pointed_word_ = word;
    const bool was_link = pointed_link_.has_value();
    pointed_link_ = link;
    set_definition_link(link ? std::optional(std::pair(link->begin, link->end)) : std::nullopt);
    viewport()->setCursor(word || link ? Qt::PointingHandCursor : Qt::IBeamCursor);
    if (link) {
        QToolTip::showText(viewport()->mapToGlobal(pointer_), follow_link_hint(), viewport());
    } else if (was_link) {
        QToolTip::hideText();
    }
    emit definition_pointed_at(word ? std::optional(offset) : std::nullopt);
}

// As VS Code's hover over a link: how to follow it.
QString EditorView::follow_link_hint() const {
    const bool alt = multi_cursor_modifier_ != core::MultiCursorModifier::alt;
#ifdef Q_OS_MACOS
    const QString key = alt ? tr("alt") : tr("cmd");
#else
    const QString key = alt ? tr("alt") : tr("ctrl");
#endif
    return tr("Follow link (%1 + click)").arg(key);
}

void EditorView::set_definition_link(std::optional<std::pair<std::size_t, std::size_t>> bytes) {
    if (bytes == definition_link_ && (!bytes || definition_link_version_ == document_->version())) {
        return;
    }
    definition_link_ = bytes;
    definition_link_version_ = document_ ? document_->version() : 0;
    viewport()->update();
}

void EditorView::select_column_to(const QPoint& viewport_point) {
    sync_rows();
    const QPoint point = text_point(viewport_point);
    const std::size_t last_row = row_count() - 1;
    const auto row_at = [&](int y) {
        return std::min<std::size_t>(static_cast<std::size_t>(std::max(0, y) / line_height_),
                                     last_row);
    };
    const std::size_t from = row_at(drag_origin_.y());
    const std::size_t to = row_at(point.y());
    std::vector<core::Selection> ranges;
    std::vector<std::size_t> row_ends;
    for (std::size_t row = std::min(from, to); row <= std::max(from, to); ++row) {
        const Hit active = hit_at_row(row, point.x());
        ranges.push_back({hit_at_row(row, drag_origin_.x()).offset, active.offset});
        if (active.row_end) {
            row_ends.push_back(active.offset);
        }
    }
    apply(controller_->select_ranges(std::move(ranges), to - std::min(from, to),
                                     std::move(row_ends)));
}

void EditorView::mousePressEvent(QMouseEvent* event) {
    if (!controller_ || event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    setFocus();
    emit pointer_pressed();
    // The release of an earlier drag can have gone elsewhere.
    end_drag();
    const QPoint point = event->position().toPoint();
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool shift = modifiers.testFlag(Qt::ShiftModifier);
    if (point.x() < gutter_width()) {
        since_multi_click_.invalidate();
        press_line_number(point, modifiers);
        return;
    }
    const Hit hit = hit_at(point);
    definition_press_ =
        is_definition_modifier(modifiers) ? std::optional(hit.offset) : std::nullopt;
    const bool follows = follows_clicks(hit.offset);
    if (follows) {
        ++multi_clicks_;
        since_multi_click_.restart();
    } else {
        since_multi_click_.invalidate();
    }
    if (follows && multi_clicks_ > 3) {
        select_all_by_click();
        return;
    }
    if (follows) {
        // A drag goes on from the third click by lines.
        const bool keep = has_multi_cursor_modifier(modifiers);
        mouse_drag_ = keep ? MouseDrag::added_cursor_lines : MouseDrag::lines;
        if (shift) {
            drag_lines_to_row(row_under(point));
        } else {
            apply(keep ? controller_->move_line_to(hit.offset)
                       : controller_->select_line_at(hit.offset));
        }
        return;
    }
    drag_origin_ = text_point(point);
    mouse_drag_ = MouseDrag::extend;
    // As in VS Code, a rectangle that Shift asks for grows from where the selection began, so that
    // clicking with Shift+Alt extends it, and dragging goes on from there.
    const auto grow_rectangle = [&] {
        drag_origin_ = text_point(cursor_rect(document_->selections().primary().anchor).topLeft());
        mouse_drag_ = MouseDrag::column;
        select_column_to(point);
    };
    if (has_multi_cursor_modifier(modifiers)) {
        if (has_other_modifier(modifiers)) {
            mouse_drag_ = MouseDrag::none;
        } else if (shift) {
            grow_rectangle();
        } else {
            // As in VS Code, the click does not scroll: after a removal, the cursor that is
            // primary can be anywhere.
            hold_reveal_ = true;
            apply(controller_->toggle_caret(hit.offset, hit.row_end));
            hold_reveal_ = false;
            follow_unit_ = true;
            mouse_drag_ = drag_by_unit();
        }
    } else if (shift && (column_selection_ || modifiers.testFlag(Qt::AltModifier))) {
        grow_rectangle();
    } else if (shift && controller_->selection_unit() == core::SelectionUnit::lines) {
        mouse_drag_ = MouseDrag::lines;
        drag_lines_to_row(row_under(point));
    } else if (shift && controller_->selection_unit() == core::SelectionUnit::words) {
        mouse_drag_ = MouseDrag::words;
        apply(controller_->extend_words_to(hit.offset));
    } else {
        apply(controller_->set_caret(hit.offset, shift, hit.row_end));
    }
}

// As VS Code: a click on a line number selects the line, Shift extends by lines to it, and the
// multi-cursor modifier adds it, or with Shift moves the line added last there.
void EditorView::press_line_number(const QPoint& viewport_point, Qt::KeyboardModifiers modifiers) {
    const bool shift = modifiers.testFlag(Qt::ShiftModifier);
    const std::size_t offset = hit_at({text_origin_x(), viewport_point.y()}).offset;
    if (has_multi_cursor_modifier(modifiers)) {
        mouse_drag_ = MouseDrag::added_line;
        apply(shift ? controller_->move_line_to(offset) : controller_->add_line_at(offset));
        return;
    }
    mouse_drag_ = MouseDrag::lines;
    if (shift) {
        drag_lines_to_row(row_under(viewport_point));
    } else {
        apply(controller_->select_line_at(offset));
    }
}

std::size_t EditorView::row_under(const QPoint& viewport_point) const {
    sync_rows();
    const int y = std::max(0, viewport_point.y() + verticalScrollBar()->value());
    return std::min(static_cast<std::size_t>(y / line_height_), row_count() - 1);
}

void EditorView::drag_lines_to_row(std::size_t row) {
    const core::Text& text = document_->text();
    const std::size_t line = line_of_row(row);
    const std::size_t part = row - first_row(line);
    const auto layout = layout_line(line);
    const std::size_t begin = text.offset_at({line, layout->text.begin(part)});
    if (mouse_drag_ == MouseDrag::added_line) {
        apply(controller_->move_line_to(begin));
        return;
    }
    std::size_t next = line + 1 < text.line_count() ? text.line_start(line + 1) : text.size();
    if (part + 1 < layout->text.row_count()) {
        next = text.offset_at({line, layout->text.begin(part + 1)});
    }
    apply(controller_->extend_lines_to(begin, begin, next,
                                       mouse_drag_ == MouseDrag::added_cursor_lines));
}

void EditorView::mouseMoveEvent(QMouseEvent* event) {
    pointer_ = event->position().toPoint();
    pointer_inside_ = true;
    refresh_definition_pointer(event->modifiers());
    notify_pointer(event->modifiers());
    if (!controller_ || mouse_drag_ == MouseDrag::none) {
        return;
    }
    drag_pointer_ = event->position().toPoint();
    drag_modifiers_ = event->modifiers();
    if (!is_past_the_edge(drag_pointer_)) {
        drag_timer_.stop();
        drag_to(drag_pointer_);
        return;
    }
    if (!drag_timer_.isActive()) {
        drag_remainder_ = 0;
        drag_clock_.start();
        drag_timer_.start();
    }
    step_drag_scroll(std::chrono::milliseconds::zero());
}

bool EditorView::is_column_drag() const {
    return mouse_drag_ == MouseDrag::column ||
           (mouse_drag_ == MouseDrag::extend &&
            (column_selection_ || (multi_cursor_modifier_ == core::MultiCursorModifier::ctrl_cmd &&
                                   drag_modifiers_.testFlag(Qt::AltModifier))));
}

void EditorView::drag_to(const QPoint& viewport_point) {
    if (follow_unit_) {
        mouse_drag_ = drag_by_unit();
    }
    if (is_line_drag()) {
        drag_lines_to_row(row_under(viewport_point));
    } else if (is_column_drag()) {
        select_column_to(viewport_point);
    } else {
        extend_drag_to(hit_at(viewport_point));
    }
}

// The line numbers count as left of the editor, as in VS Code.
bool EditorView::is_past_the_edge(const QPoint& viewport_point) const {
    return viewport_point.y() < 0 || viewport_point.y() >= viewport()->height() ||
           viewport_point.x() < gutter_width() || viewport_point.x() >= viewport()->width();
}

// Past the top or the bottom the rows scroll, and the selection reaches the start of the first row
// in view, or follows the pointer along the last one until there is no more below, when it reaches
// the end of the text. Past a side the columns scroll, and the selection reaches that end of the
// pointer's row. A column selection keeps to the column of the pointer above and below.
void EditorView::step_drag_scroll(std::chrono::milliseconds elapsed) {
    if (!controller_ || mouse_drag_ == MouseDrag::none || !is_past_the_edge(drag_pointer_)) {
        drag_timer_.stop();
        return;
    }
    sync_rows();
    const int width = viewport()->width();
    const int height = viewport()->height();
    const QPoint pointer = drag_pointer_;
    const double seconds = std::chrono::duration<double>(elapsed).count();
    const auto whole_pixels = [this](double pixels) {
        const double wanted = pixels + drag_remainder_;
        const int whole = static_cast<int>(wanted);
        drag_remainder_ = wanted - whole;
        return whole;
    };
    const auto last_row_in_view = [&] {
        const int bottom = verticalScrollBar()->value() + height - 1;
        return std::min(static_cast<std::size_t>(bottom / line_height_), row_count() - 1);
    };
    Hit hit;
    QPoint corner;
    std::size_t reached = 0;
    const bool above = pointer.y() < 0;
    if (above || pointer.y() >= height) {
        const double rows = static_cast<double>(above ? -pointer.y() : pointer.y() - height) /
                            static_cast<double>(line_height_);
        const double speed = core::drag_scroll_speed(rows, static_cast<double>(height) /
                                                               static_cast<double>(line_height_));
        const int pixels = whole_pixels(speed * seconds * line_height_);
        scroll_to(scroll_target() + QPoint(0, above ? -pixels : pixels));
        if (above) {
            const auto row = static_cast<std::size_t>(verticalScrollBar()->value() / line_height_);
            const std::size_t line = line_of_row(row);
            const std::size_t column = layout_line(line)->text.begin(row - first_row(line));
            reached = row;
            hit = {document_->text().offset_at({line, column}), false};
            corner = {pointer.x(), 0};
        } else {
            const std::size_t row = last_row_in_view();
            reached = row;
            const int y = static_cast<int>(row) * line_height_ - verticalScrollBar()->value();
            hit = row + 1 < row_count() ? hit_at_row(row, pointer.x() - text_origin_x())
                                        : Hit{document_->text().size(), false};
            corner = {pointer.x(), y};
        }
    } else {
        const bool left = pointer.x() < gutter_width();
        // Twice the width of a character, which stands for VS Code's full-width one.
        const double unit = 2.0 * char_width_;
        const double speed = core::drag_scroll_speed(
            (left ? gutter_width() - pointer.x() : pointer.x() - width) / unit,
            text_width() / unit);
        const auto row = std::min(
            static_cast<std::size_t>((pointer.y() + verticalScrollBar()->value()) / line_height_),
            row_count() - 1);
        const std::size_t line = line_of_row(row);
        const std::size_t part = row - first_row(line);
        const auto layout = layout_line(line);
        reached = row;
        const qreal row_width = layout->text.left(part) + layout->text.row(part).width();
        const int pixels = whole_pixels(speed * seconds * unit / 2);
        scroll_to(scroll_target() + QPoint(left ? -pixels : pixels, 0));
        const std::size_t column = left ? layout->text.begin(part) : layout->text.end(part);
        hit = {document_->text().offset_at({line, column}),
               !left && part + 1 < layout->text.row_count()};
        corner = {text_origin_x() + (left ? 0 : static_cast<int>(row_width)), pointer.y()};
    }
    // The selection must not scroll the view, which moves at its own speed.
    hold_reveal_ = true;
    if (is_line_drag()) {
        drag_lines_to_row(reached);
    } else if (is_column_drag()) {
        select_column_to(corner);
    } else {
        extend_drag_to(hit);
    }
    hold_reveal_ = false;
}

void EditorView::extend_drag_to(const Hit& hit) {
    switch (mouse_drag_) {
    case MouseDrag::words:
        apply(controller_->extend_words_to(hit.offset));
        break;
    case MouseDrag::extend_added_words:
        apply(controller_->extend_words_to(hit.offset, true));
        break;
    case MouseDrag::added_cursor_words:
        apply(controller_->move_word_to(hit.offset));
        break;
    default:
        apply(controller_->set_caret(hit.offset, true, hit.row_end));
        break;
    }
}

// A removal can leave a cursor that was made of words or lines primary, and the drag goes by what
// the primary selection is made of at each step: not by words or lines once it has merged with
// another.
EditorView::MouseDrag EditorView::drag_by_unit() const {
    switch (controller_->selection_unit()) {
    case core::SelectionUnit::words:
        return MouseDrag::extend_added_words;
    case core::SelectionUnit::lines:
        return MouseDrag::added_cursor_lines;
    case core::SelectionUnit::characters:
        break;
    }
    return MouseDrag::extend_added_cursor;
}

void EditorView::end_drag() {
    follow_unit_ = false;
    mouse_drag_ = MouseDrag::none;
    drag_timer_.stop();
}

void EditorView::mouseReleaseEvent(QMouseEvent* event) {
    const std::optional<std::size_t> pressed = std::exchange(definition_press_, std::nullopt);
    end_drag();
    QAbstractScrollArea::mouseReleaseEvent(event);
    // A click, as VS Code's: the key was held at the press, and the pointer stayed at the word.
    if (controller_ && pressed && event->button() == Qt::LeftButton &&
        hit_at(event->position().toPoint()).offset == *pressed) {
        if (const auto link = link_under(event->position().toPoint())) {
            emit link_requested(QString::fromStdString(link->url));
        } else {
            emit definition_requested(*pressed);
        }
    }
}

bool EditorView::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::Leave) {
        pointer_inside_ = false;
        refresh_definition_pointer(Qt::NoModifier);
        emit pointer_left();
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void EditorView::keyReleaseEvent(QKeyEvent* event) {
    refresh_definition_pointer(modifiers_of(event));
    notify_pointer(modifiers_of(event), true);
    QAbstractScrollArea::keyReleaseEvent(event);
}

void EditorView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!controller_ || event->button() != Qt::LeftButton) {
        return;
    }
    // A second click on a line number is a click like the first.
    if (event->position().toPoint().x() < gutter_width()) {
        mousePressEvent(event);
        return;
    }
    end_drag();
    const std::size_t offset = offset_at(event->position().toPoint());
    // Qt delivers every second click as a double click, also the fourth.
    if (follows_clicks(offset) && multi_clicks_ >= 3) {
        ++multi_clicks_;
        since_multi_click_.restart();
        select_all_by_click();
        return;
    }
    if (has_multi_cursor_modifier(event->modifiers())) {
        mouse_drag_ = MouseDrag::added_cursor_words;
        apply(controller_->move_word_to(offset));
    } else {
        // A drag goes on by words, and Shift extends to the click instead of taking its word.
        mouse_drag_ = MouseDrag::words;
        if (event->modifiers().testFlag(Qt::ShiftModifier)) {
            apply(controller_->extend_words_to(offset));
        } else if (const auto block = double_click_block(offset)) {
            apply(controller_->select_block(*block));
        } else {
            apply(controller_->select_word_at(offset));
        }
    }
    multi_click_offset_ = offset;
    multi_clicks_ = 2;
    since_multi_click_.start();
}

std::optional<core::Selection> EditorView::double_click_block(std::size_t offset) const {
    if (!double_click_selects_block_) {
        return std::nullopt;
    }
    return controller_->block_at(offset, highlighter_.get());
}

bool EditorView::follows_clicks(std::size_t offset) const {
    return since_multi_click_.isValid() &&
           since_multi_click_.elapsed() < QApplication::doubleClickInterval() &&
           offset == multi_click_offset_;
}

// As VS Code, which does not scroll to the end of what it selects.
void EditorView::select_all_by_click() {
    hold_reveal_ = true;
    apply(controller_->select_all());
    hold_reveal_ = false;
}

// As VS Code: the menu of a click is for the text under the pointer, and the line numbers have
// none.
void EditorView::contextMenuEvent(QContextMenuEvent* event) {
    if (!controller_) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }
    event->accept();
    if (event->reason() != QContextMenuEvent::Mouse) {
        request_context_menu_at_caret();
        return;
    }
    if (event->pos().x() < gutter_width()) {
        return;
    }
    setFocus();
    const Hit hit = hit_at(event->pos());
    const auto holds = [&](const core::Selection& selection) {
        return selection.start() <= hit.offset && hit.offset <= selection.end();
    };
    if (std::ranges::none_of(document_->selections().all(), holds)) {
        apply(controller_->set_caret(hit.offset, false, hit.row_end));
    }
    emit context_menu_requested(event->globalPos());
}

void EditorView::request_context_menu_at_caret() {
    if (!controller_) {
        return;
    }
    setFocus();
    ensure_cursor_visible();
    // The movement of a smooth scroll is ended, so that the caret is where the menu opens.
    scroll_to(scroll_target());
    const QRect caret = cursor_rect(document_->selections().primary().active);
    emit context_menu_requested(viewport()->mapToGlobal(QPoint(caret.left(), caret.bottom() + 1)));
}

void EditorView::inputMethodEvent(QInputMethodEvent* event) {
    if (controller_ && !event->commitString().isEmpty()) {
        type_text(event->commitString());
    }
    preedit_ = event->preeditString();
    viewport()->update();
    event->accept();
}

QVariant EditorView::inputMethodQuery(Qt::InputMethodQuery query) const {
    if (!document_) {
        return QAbstractScrollArea::inputMethodQuery(query);
    }
    const std::size_t active = document_->selections().primary().active;
    switch (query) {
    case Qt::ImCursorRectangle:
        return cursor_rect(active);
    case Qt::ImFont:
        return font();
    case Qt::ImCursorPosition:
        return static_cast<int>(document_->text().position_at(active).column);
    case Qt::ImSurroundingText:
        return to_qstring(document_->text().line(document_->text().position_at(active).line));
    default:
        return QAbstractScrollArea::inputMethodQuery(query);
    }
}

void EditorView::wheelEvent(QWheelEvent* event) {
#if defined(Q_OS_MACOS)
    constexpr bool macos = true;
#else
    constexpr bool macos = false;
#endif
    const core::WheelTurn turn = wheel_turn(*event, QGuiApplication::platformName());
    const core::ScrollDistance distance =
        core::wheel_scroll(turn,
                           {.alt = event->modifiers().testFlag(Qt::AltModifier),
                            .shift = event->modifiers().testFlag(Qt::ShiftModifier)},
                           macos, wheel_);
    if (turn.x != 0 || turn.y != 0) {
        wheel_classifier_.accept(turn);
    }
    const auto moved = [](const QScrollBar* bar, int from, int pixels) {
        return static_cast<int>(
            std::clamp<std::int64_t>(std::int64_t{from} + pixels, bar->minimum(), bar->maximum()));
    };
    const QPoint from = animator_->target();
    const QPoint to(moved(horizontalScrollBar(), from.x(), distance.x),
                    moved(verticalScrollBar(), from.y(), distance.y));
    if (to != from) {
        // A touchpad gives pixels or the phases of a gesture, except where the platform plugin
        // gives neither, and its movements already follow the finger.
        const bool wheel = event->pixelDelta().isNull() && event->phase() == Qt::NoScrollPhase &&
                           wheel_classifier_.is_mouse_wheel();
        animator_->scroll_to(to, smooth_scrolling_ && wheel);
    }
    // The wheel over the editor never scrolls what is around it.
    event->accept();
}

void EditorView::resizeEvent(QResizeEvent* event) {
    QAbstractScrollArea::resizeEvent(event);
    rewrap();
    update_scroll_bars();
}

void EditorView::focusInEvent(QFocusEvent* event) {
    QAbstractScrollArea::focusInEvent(event);
    typed_since_move_ = false;
    restart_caret_blink();
    viewport()->update();
}

void EditorView::focusOutEvent(QFocusEvent* event) {
    end_drag();
    refresh_definition_pointer(Qt::NoModifier);
    QAbstractScrollArea::focusOutEvent(event);
    occurrence_session_.reset();
    caret_timer_.stop();
    caret_visible_ = true;
    viewport()->update();
}

void EditorView::changeEvent(QEvent* event) {
    QAbstractScrollArea::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        clear_layouts();
        rows_.reset();
        update_metrics();
        verticalScrollBar()->setSingleStep(line_height_);
        horizontalScrollBar()->setSingleStep(char_width_ * 4);
        update_scroll_bars();
    }
}

struct EditorView::Colors {
    QColor background;
    QColor foreground;
    QColor selection_background;
    QColor selection_foreground;
    QColor line_highlight;
    QColor line_number;
    QColor line_number_active;
    QColor cursor;
    QColor gutter_background;
    QColor find_match;
    QColor find_highlight;
    QColor whitespace;
    // The marks are drawn only in the colors a theme has for them: each is invalid otherwise.
    struct Box {
        QColor background;
        QColor border;
    };
    Box bracket;
    Box selection_match;
    Box word;
    Box find_scope;
    Box snippet_stop;
    Box snippet_final;
    // The colors of the indent guides, which the levels take in turn, and of the active one of
    // each; empty when the theme has none.
    struct Guide {
        QColor plain;
        QColor active;
    };
    std::vector<Guide> guides;
    // Invalid when no theme gives the editor a shadow.
    QColor shadow;
    // What diagnostics are marked with. The hint's dots and the border of unused code are drawn
    // only when their colors are valid, and unused code is faded to `unnecessary_opacity`.
    struct Diagnostics {
        QColor error;
        QColor warning;
        QColor information;
        QColor hint;
        QColor unnecessary_border;
        qreal unnecessary_opacity = 1;
    };
    Diagnostics diagnostics;
    // The text of a link to a definition, which is underlined.
    QColor link;
};

void EditorView::set_colors(const WorkbenchColors* colors) {
    QObject::disconnect(colors_connection_);
    colors_ = colors;
    for (QScrollBar* bar : {verticalScrollBar(), horizontalScrollBar()}) {
        static_cast<ScrollBar*>(bar)->set_colors(colors);
    }
    cornerWidget()->update();
    if (colors_) {
        colors_connection_ = connect(colors_, &WorkbenchColors::changed, this, [this] {
            clear_layouts();
            viewport()->update();
            cornerWidget()->update();
        });
    }
    clear_layouts();
    viewport()->update();
}

void EditorView::Corner::paintEvent(QPaintEvent*) {
    QPainter(this).fillRect(rect(), view_.current_colors().background);
}

EditorView::Colors EditorView::current_colors() const {
    if (!colors_) {
        const QPalette& palette = this->palette();
        return {palette.color(QPalette::Base),
                palette.color(QPalette::Text),
                palette.color(QPalette::Highlight),
                palette.color(QPalette::HighlightedText),
                palette.color(QPalette::AlternateBase),
                palette.color(QPalette::PlaceholderText),
                palette.color(QPalette::Text),
                palette.color(QPalette::Text),
                palette.color(QPalette::Window),
                match_highlight,
                match_highlight,
                palette.color(QPalette::PlaceholderText),
                {},
                {},
                {},
                {},
                {},
                {},
                {},
                QColor(),
                {QColor(0xf1, 0x4c, 0x4c), QColor(0xcc, 0xa7, 0x00), QColor(0x59, 0xa4, 0xf9),
                 QColor(0xee, 0xee, 0xee, 0xb3), QColor(), 2.0 / 3},
                QColor(0x4e, 0x94, 0xce)};
    }
    // The theme's color for a key, or for the key it follows.
    const auto themed = [this](std::string_view key, std::string_view followed = {}) {
        if (colors_->is_themed(key)) {
            return colors_->color(key);
        }
        return !followed.empty() && colors_->is_themed(followed) ? colors_->color(followed)
                                                                 : QColor();
    };
    const QColor foreground = colors_->color("editor.foreground");
    // Selected text keeps its colors over a theme's selection, unless the theme gives it one.
    QColor selected_text;
    if (colors_->is_themed("editor.selectionForeground")) {
        selected_text = colors_->color("editor.selectionForeground");
    } else if (!colors_->is_themed("editor.selectionBackground")) {
        selected_text = palette().color(QPalette::HighlightedText);
    }
    // A level counts only when both of its colors can be seen, as in VS Code.
    std::vector<Colors::Guide> guides;
    for (int level = 1; level <= 6; ++level) {
        const std::string number = std::to_string(level);
        const QColor plain = themed("editorIndentGuide.background" + number);
        const QColor active = themed("editorIndentGuide.activeBackground" + number);
        if (plain.isValid() && plain.alpha() > 0 && active.isValid() && active.alpha() > 0) {
            guides.push_back({plain, active});
        }
    }
    return {
        colors_->color("editor.background"),
        foreground,
        colors_->color("editor.selectionBackground"),
        selected_text,
        colors_->color("editor.lineHighlightBackground"),
        colors_->color("editorLineNumber.foreground"),
        colors_->color("editorLineNumber.activeForeground"),
        colors_->color("editorCursor.foreground"),
        colors_->color("editorGutter.background"),
        colors_->color("editor.findMatchBackground"),
        colors_->color("editor.findMatchHighlightBackground"),
        colors_->color("editorWhitespace.foreground"),
        {themed("editorBracketMatch.background"), themed("editorBracketMatch.border")},
        {themed("editor.selectionHighlightBackground"), themed("editor.selectionHighlightBorder")},
        {themed("editor.wordHighlightTextBackground", "editor.wordHighlightBackground"),
         themed("editor.wordHighlightTextBorder", "editor.wordHighlightBorder")},
        {themed("editor.findRangeHighlightBackground"), themed("editor.findRangeHighlightBorder")},
        {themed("editor.snippetTabstopHighlightBackground"),
         themed("editor.snippetTabstopHighlightBorder")},
        {themed("editor.snippetFinalTabstopHighlightBackground"),
         themed("editor.snippetFinalTabstopHighlightBorder")},
        std::move(guides),
        themed("scrollbar.shadow"),
        {colors_->color("editorError.foreground"), colors_->color("editorWarning.foreground"),
         colors_->color("editorInfo.foreground"), themed("editorHint.foreground"),
         themed("editorUnnecessaryCode.border"),
         // Only the strength of the color counts: it is how much of the text is left.
         themed("editorUnnecessaryCode.opacity").isValid()
             ? themed("editorUnnecessaryCode.opacity").alphaF()
             : 1.0},
        colors_->color("editorLink.activeForeground")};
}

void EditorView::draw_whitespace(QPainter& painter, ShownLine& line, std::size_t row,
                                 std::span<const core::ColumnRange> selected,
                                 std::pair<std::size_t, std::size_t> shown, qreal origin_x, int y,
                                 const QColor& color) const {
    const QString& text = line.text.text();
    const std::u16string_view units(reinterpret_cast<const char16_t*>(text.utf16()),
                                    static_cast<std::size_t>(text.size()));
    const std::vector<std::size_t> columns =
        core::whitespace_columns(units, render_whitespace_, selected, shown.first, shown.second);
    ChunkedLine& part = line.text.row(row);
    const std::size_t begin = line.text.begin(row);
    const auto x_of = [&](std::size_t column) {
        return static_cast<int>(origin_x + part.x_of(column - begin));
    };
    // The columns are in the order of their x, so the first visible one is found by bisection.
    const int left = gutter_width();
    const auto first =
        std::lower_bound(columns.begin(), columns.end(), left,
                         [&](std::size_t column, int edge) { return x_of(column + 1) <= edge; });
    painter.setPen(color);
    for (auto column = first; column != columns.end(); ++column) {
        const int x = x_of(*column);
        if (x >= viewport()->width()) {
            break;
        }
        const QChar mark = units[*column] == u'\t' ? QChar(0x2192) : QChar(0xB7);
        painter.drawText(QRect(x, y, char_width_, line_height_), Qt::AlignCenter, QString(mark));
    }
}

EditorView::Marks EditorView::current_marks() const {
    Marks marks;
    const core::Text& text = document_->text();
    const core::SelectionSet& selections = document_->selections();
    if (hasFocus() && match_brackets_ != core::MatchBrackets::never) {
        // Asking the highlighter about lines takes long enough to repaint with the same answer
        // only when something that it depends on has changed.
        const BracketMarksKey key{document_.get(),
                                  document_->version(),
                                  selections,
                                  offset_at(QPoint(0, 0)),
                                  offset_at(QPoint(viewport()->width(), viewport()->height())),
                                  match_brackets_,
                                  highlighter_.get(),
                                  highlighter_ ? highlighter_->version() : 0};
        if (!bracket_marks_ || bracket_marks_->key != key) {
            bracket_marks_ =
                BracketMarks{key, core::matched_brackets(text, key.begin, key.end, selections.all(),
                                                         match_brackets_, highlighter_.get())};
        }
        marks.brackets = bracket_marks_->brackets;
    }
    const auto compiled = [](const std::optional<core::Query>& query) {
        std::optional<core::Search> search;
        if (query) {
            if (auto made = core::Search::create(*query)) {
                search = std::move(*made);
            }
        }
        return search;
    };
    if (selection_highlight_) {
        const FindState find = find_state_source_ ? find_state_source_() : FindState{};
        // The search that Ctrl+D is going by wins over the options of the find bar.
        const bool adding = occurrence_session_ && selections == occurrence_session_->selections;
        const auto query = core::selection_highlight_query(
            text, selections,
            adding ? occurrence_session_->search.query().match_case : find.match_case,
            adding ? occurrence_session_->search.query().whole_word : find.whole_word);
        // The find bar marks its own matches, so the same search is not marked twice.
        const auto folded = [&find](const std::string& pattern) {
            const QString word = QString::fromStdString(pattern);
            return find.match_case ? word : word.toLower();
        };
        const bool found_already =
            query && find.shown && !find.regex && query->match_case == find.match_case &&
            query->whole_word == find.whole_word && folded(query->pattern) == folded(find.pattern);
        if (!found_already) {
            marks.selection = compiled(query);
        }
    }
    if (occurrences_highlight_ && hasFocus() && !typed_since_move_) {
        marks.word = compiled(core::word_highlight_query(text, selections.primary()));
    }
    return marks;
}

EditorView::Guides EditorView::current_guides(std::size_t first_line, std::size_t last_line) const {
    Guides guides{.first_line = first_line, .levels = {}, .active = {}};
    if (!indent_guides_) {
        return guides;
    }
    const core::Text& text = document_->text();
    const bool off_side = off_side_source_ && off_side_source_();
    guides.levels = core::indent_guide_levels(text, first_line, last_line, tab_size_, off_side);
    if (highlight_active_indent_guide_) {
        const std::size_t caret = text.position_at(document_->selections().primary().active).line;
        guides.active =
            core::active_indent_guide(text, caret, first_line, last_line, tab_size_, off_side);
    }
    return guides;
}

void EditorView::draw_scroll_shadow(QPainter& painter, const QColor& color) const {
    QLinearGradient fade(0, 0, 0, shadow_height_);
    // The falloff of VS Code's blurred inset shadow.
    for (const auto& [at, strength] : {std::pair{0.0, 0.5}, std::pair{1.0 / 3, 0.25},
                                       std::pair{2.0 / 3, 0.09}, std::pair{1.0, 0.0}}) {
        QColor stop = color;
        stop.setAlphaF(static_cast<float>(color.alphaF() * strength));
        fade.setColorAt(at, stop);
    }
    painter.fillRect(QRect(0, 0, viewport()->width(), shadow_height_), fade);
}

void EditorView::paintEvent(QPaintEvent*) {
    QPainter painter(viewport());
    const Colors colors = current_colors();
    painter.fillRect(viewport()->rect(), colors.background);
    if (!document_) {
        return;
    }

    sync_rows();
    const core::Text& text = document_->text();
    const auto& selections = document_->selections().all();
    const int scroll_y = verticalScrollBar()->value();
    const std::size_t first = static_cast<std::size_t>(scroll_y / line_height_);
    const std::size_t last =
        std::min(row_count(),
                 static_cast<std::size_t>((scroll_y + viewport()->height()) / line_height_) + 1);
    const std::size_t active_line = text.position_at(document_->selections().primary().active).line;
    const int origin_x = text_origin_x();
    const QColor selection_background = colors.selection_background;
    const QColor selection_foreground = colors.selection_foreground;
    const core::Selection primary = document_->selections().primary();
    int widest = max_line_width_;
    const Marks marks = current_marks();
    const std::vector<core::SnippetSession::Place> snippet_places =
        controller_ ? controller_->snippet_places() : std::vector<core::SnippetSession::Place>{};
    const Guides guides = colors.guides.empty() || first >= last
                              ? Guides{}
                              : current_guides(line_of_row(first), line_of_row(last - 1));
    // The width of a level of indentation, which is that of its spaces.
    const qreal level_width =
        QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * static_cast<qreal>(tab_size_);

    std::vector<core::DiagnosticMark> diagnostics;
    if (diagnostic_marks_ && first < last) {
        diagnostics = diagnostic_marks_->in(text.line_start(line_of_row(first)),
                                            text.line_end(line_of_row(last - 1)));
    }

    std::optional<std::pair<std::size_t, std::size_t>> scope_lines;
    if (find_scope_) {
        scope_lines = {text.position_at(find_scope_->begin).line,
                       text.position_at(find_scope_->end).line};
    }

    painter.setFont(font());
    for (std::size_t row = first; row < last; ++row) {
        const std::size_t line = line_of_row(row);
        const int y = static_cast<int>(row) * line_height_ - scroll_y;
        if (line == active_line && selections.size() == 1 && selections[0].empty()) {
            painter.fillRect(QRect(0, y, viewport()->width(), line_height_), colors.line_highlight);
        }
        if (scope_lines && line >= scope_lines->first && line <= scope_lines->second) {
            const QRect area(gutter_width(), y, viewport()->width() - gutter_width(), line_height_);
            if (colors.find_scope.background.isValid()) {
                painter.fillRect(area, colors.find_scope.background);
            }
            if (colors.find_scope.border.isValid() && colors.find_scope.border.alpha() > 0) {
                painter.setPen(colors.find_scope.border);
                painter.drawRect(area.adjusted(0, 0, -1, -1));
            }
        }

        const auto layout = layout_line(line);
        const std::size_t part = row - first_row(line);
        ChunkedLine& chunks = layout->text.row(part);
        const std::size_t begin = layout->text.begin(part);
        const qreal indent = layout->text.left(part);
        const qreal left = origin_x + indent;
        const std::size_t line_begin = text.line_start(line);
        const std::size_t line_end = text.line_end(line);
        const std::size_t line_units = text.utf16_offset(line_begin);
        // The part of the row that is on screen, which is all that formats are made for.
        const qreal from_x = -left;
        const qreal to_x = viewport()->width() - left;
        const auto in_row = chunks.columns_between(from_x, to_x);
        const std::pair<std::size_t, std::size_t> shown{begin + in_row.first,
                                                        begin + in_row.second};
        const std::size_t shown_begin = text.offset_at({line, shown.first});
        const std::size_t shown_end = text.offset_at({line, shown.second});

        // The marks go below the find matches and the selections.
        const auto draw_box = [&](const QRect& area, const Colors::Box& box) {
            if (box.background.isValid()) {
                painter.fillRect(area, box.background);
            }
            if (box.border.isValid() && box.border.alpha() > 0) {
                painter.setPen(box.border);
                painter.drawRect(area.adjusted(0, 0, -1, -1));
            }
        };
        const auto mark = [&](std::size_t from, std::size_t to, const Colors::Box& box) {
            from = std::max(from, shown_begin);
            to = std::min(to, shown_end);
            if (from >= to) {
                return;
            }
            const qreal first_x = chunks.x_of(text.utf16_offset(from) - line_units - begin);
            const qreal last_x = chunks.x_of(text.utf16_offset(to) - line_units - begin);
            draw_box(QRectF(left + std::min(first_x, last_x), y, std::abs(last_x - first_x),
                            line_height_)
                         .toAlignedRect(),
                     box);
        };
        // The matches of a search in the shown part of the row. A long line is searched from near
        // there, not from its start.
        const auto for_each_match = [&](const core::Search& search, const auto& use) {
            constexpr std::size_t short_line = 10'000;
            const std::size_t reach = search.query().pattern.size() * 4 + 4;
            const std::size_t from = shown_begin - line_begin <= short_line
                                         ? line_begin
                                         : shown_begin - std::min(shown_begin, reach);
            const auto found =
                search.find_all(text, from, std::min(line_end, shown_end + reach), short_line);
            if (found) {
                std::ranges::for_each(found->matches, use);
            }
        };
        if (marks.word) {
            for_each_match(*marks.word, [&](const core::Match& match) {
                mark(match.begin, match.end, colors.word);
            });
        }
        if (marks.selection) {
            // The selections in the order of the text, none overlapping another.
            const auto selected = [&](const core::Match& match) {
                const auto after = std::partition_point(selections.begin(), selections.end(),
                                                        [&](const core::Selection& selection) {
                                                            return selection.end() <= match.begin;
                                                        });
                return after != selections.end() && !after->empty() && after->start() < match.end;
            };
            QColor background = colors.selection_match.background;
            // Without the focus, the matches are half as strong.
            if (!hasFocus() && background.isValid()) {
                background.setAlphaF(background.alphaF() / 2);
            }
            const Colors::Box box{background,
                                  hasFocus() ? colors.selection_match.border : QColor()};
            for_each_match(*marks.selection, [&](const core::Match& match) {
                if (!selected(match)) {
                    mark(match.begin, match.end, box);
                }
            });
        }
        for (auto bracket = std::ranges::lower_bound(marks.brackets, shown_begin);
             bracket != marks.brackets.end() && *bracket < shown_end; ++bracket) {
            mark(*bracket, *bracket + 1, colors.bracket);
        }
        for (const core::SnippetSession::Place& place : snippet_places) {
            const Colors::Box& box = place.final_stop ? colors.snippet_final : colors.snippet_stop;
            if (place.begin != place.end) {
                mark(place.begin, place.end, box);
            } else if (place.begin >= line_begin && place.begin <= line_end) {
                // A tab stop without text shows as a sliver.
                const std::size_t column = text.utf16_offset(place.begin) - line_units;
                if (caret_part(*layout, column, place.begin) == part && column >= shown.first &&
                    column <= shown.second) {
                    draw_box(QRect(static_cast<int>(left + chunks.x_of(column - begin)), y,
                                   caret_width, line_height_),
                             box);
                }
            }
        }

        QList<QTextLayout::FormatRange> formats;
        for (auto column =
                 std::ranges::lower_bound(layout->control_columns, static_cast<int>(shown.first));
             column != layout->control_columns.end() &&
             static_cast<std::size_t>(*column) < shown.second;
             ++column) {
            QTextCharFormat format;
            format.setBackground(control_background);
            format.setForeground(Qt::white);
            formats.push_back({*column, 1, format});
        }
        // Highlights go first so that a selection over a highlighted match is drawn on top.
        auto highlight = std::lower_bound(
            highlights_.begin(), highlights_.end(), shown_begin,
            [](const core::Match& match, std::size_t offset) { return match.end <= offset; });
        for (; highlight != highlights_.end() && highlight->begin <= shown_end; ++highlight) {
            const std::size_t from = std::max(highlight->begin, shown_begin);
            const std::size_t to = std::min(highlight->end, shown_end);
            if (from < to) {
                QTextCharFormat format;
                // The match the selection is on is the current one.
                const bool current =
                    highlight->begin == primary.start() && highlight->end == primary.end();
                format.setBackground(current ? colors.find_match : colors.find_highlight);
                const int start_column = static_cast<int>(text.utf16_offset(from) - line_units);
                const int end_column = static_cast<int>(text.utf16_offset(to) - line_units);
                formats.push_back({start_column, end_column - start_column, format});
            }
        }
        // The link of Go to Definition is in the color of links, and underlined below.
        std::vector<QRectF> linked;
        if (definition_link_ && definition_link_version_ == document_->version()) {
            const std::size_t from = std::max(definition_link_->first, shown_begin);
            const std::size_t to = std::min(definition_link_->second, shown_end);
            if (from < to) {
                QTextCharFormat format;
                format.setForeground(colors.link);
                const int start_column = static_cast<int>(text.utf16_offset(from) - line_units);
                const int end_column = static_cast<int>(text.utf16_offset(to) - line_units);
                formats.push_back({start_column, end_column - start_column, format});
                const qreal first_x = chunks.x_of(static_cast<std::size_t>(start_column) - begin);
                const qreal last_x = chunks.x_of(static_cast<std::size_t>(end_column) - begin);
                linked.emplace_back(left + std::min(first_x, last_x), y, std::abs(last_x - first_x),
                                    line_height_);
            }
        }
        // Where the selected text takes a color of its own.
        std::vector<QRect> recolored;
        for (const core::Selection& selection : selections) {
            const std::size_t from = std::max(selection.start(), shown_begin);
            const std::size_t to = std::min(selection.end(), shown_end);
            if (from < to) {
                QTextCharFormat format;
                format.setBackground(selection_background);
                const int start_column = static_cast<int>(text.utf16_offset(from) - line_units);
                const int end_column = static_cast<int>(text.utf16_offset(to) - line_units);
                formats.push_back({start_column, end_column - start_column, format});
                if (selection_foreground.isValid()) {
                    const qreal first_x =
                        chunks.x_of(static_cast<std::size_t>(start_column) - begin);
                    const qreal last_x = chunks.x_of(static_cast<std::size_t>(end_column) - begin);
                    recolored.push_back(QRectF(left + std::min(first_x, last_x), y,
                                               std::abs(last_x - first_x), line_height_)
                                            .toAlignedRect());
                }
            }
            // A selection that continues past the line break shows a small block after the text.
            if (part + 1 == layout->text.row_count() && selection.start() <= line_end &&
                selection.end() > line_end && line + 1 < text.line_count()) {
                const int x = static_cast<int>(left + chunks.width());
                painter.fillRect(QRect(x, y, char_width_ / 2 + 2, line_height_),
                                 selection_background);
            }
        }

        // A background fills its line, which is higher than the text that a layout would color.
        // The layout is given only the colors of text: it redraws what it has a format for inside
        // the height of the text, which cuts off underscores that a font draws below it.
        QList<QTextLayout::FormatRange> text_colors;
        for (QTextLayout::FormatRange& format : formats) {
            format.start -= static_cast<int>(begin);
            if (format.format.hasProperty(QTextFormat::BackgroundBrush)) {
                const auto column = static_cast<std::size_t>(format.start);
                const qreal first = chunks.x_of(column);
                const qreal last = chunks.x_of(column + static_cast<std::size_t>(format.length));
                painter.fillRect(
                    QRectF(left + std::min(first, last), y, std::abs(last - first), line_height_),
                    format.format.background());
            }
            if (format.format.hasProperty(QTextFormat::ForegroundBrush)) {
                text_colors.push_back(format);
            }
        }
        // Indent guides go over the backgrounds and under the text. A wrapped row that is not
        // indented has none, since they would cross its text.
        if (line >= guides.first_line && line - guides.first_line < guides.levels.size() &&
            (part == 0 || indent > 0)) {
            const std::size_t count = guides.levels[line - guides.first_line];
            const bool in_block =
                line >= guides.active.first_line && line <= guides.active.last_line;
            // Those scrolled away to the left are skipped without being looked at.
            const auto hidden = static_cast<std::size_t>(
                std::max<qreal>(0, (gutter_width() - origin_x) / level_width));
            for (std::size_t level = hidden + 1; level <= count; ++level) {
                const int x = static_cast<int>(
                    std::floor(origin_x + static_cast<qreal>(level - 1) * level_width));
                if (x >= viewport()->width()) {
                    break;
                }
                const Colors::Guide& color = colors.guides[(level - 1) % colors.guides.size()];
                painter.fillRect(QRect(x, y, guide_width, line_height_),
                                 in_block && level == guides.active.level ? color.active
                                                                          : color.plain);
            }
        }
        // The marks of diagnostics go under the text.
        QRegion faded;
        std::vector<QRectF> struck;
        for (const core::DiagnosticMark& found : diagnostics) {
            qreal start_x = 0;
            qreal width = 0;
            if (found.begin == found.end) {
                if (found.begin < line_begin || found.begin > line_end) {
                    continue;
                }
                const std::size_t column = text.utf16_offset(found.begin) - line_units;
                if (caret_part(*layout, column, found.begin) != part || column < shown.first ||
                    column > shown.second) {
                    continue;
                }
                start_x = left + chunks.x_of(column - begin);
                width = char_width_;
            } else {
                const std::size_t from = std::max(found.begin, shown_begin);
                const std::size_t to = std::min(found.end, shown_end);
                if (from >= to) {
                    continue;
                }
                const qreal first_x = chunks.x_of(text.utf16_offset(from) - line_units - begin);
                const qreal last_x = chunks.x_of(text.utf16_offset(to) - line_units - begin);
                start_x = left + std::min(first_x, last_x);
                width = std::abs(last_x - first_x);
                // As in VS Code, code that is both deprecated and unused is only struck through.
                if (found.deprecated) {
                    struck.emplace_back(start_x, y, width, line_height_);
                } else if (found.unnecessary && colors.diagnostics.unnecessary_opacity < 1) {
                    faded += QRectF(start_x, y, width, line_height_).toAlignedRect();
                }
            }
            const qreal bottom = y + line_height_;
            switch (found.severity) {
            case core::DiagnosticSeverity::error:
                draw_squiggle(painter, start_x, start_x + width, bottom, colors.diagnostics.error,
                              false);
                break;
            case core::DiagnosticSeverity::warning:
                draw_squiggle(painter, start_x, start_x + width, bottom, colors.diagnostics.warning,
                              false);
                break;
            case core::DiagnosticSeverity::information:
                draw_squiggle(painter, start_x, start_x + width, bottom,
                              colors.diagnostics.information, false);
                break;
            case core::DiagnosticSeverity::hint:
                if (found.deprecated) {
                    break;
                }
                if (!found.unnecessary) {
                    if (colors.diagnostics.hint.isValid()) {
                        draw_squiggle(painter, start_x, start_x + width, bottom,
                                      colors.diagnostics.hint, true);
                    }
                } else if (colors.diagnostics.unnecessary_border.isValid()) {
                    painter.save();
                    painter.setPen(QPen(colors.diagnostics.unnecessary_border,
                                        2 * diagnostic_scale_, Qt::DashLine));
                    painter.drawLine(QPointF(start_x, bottom - diagnostic_scale_),
                                     QPointF(start_x + width, bottom - diagnostic_scale_));
                    painter.restore();
                }
                break;
            }
        }

        QRegion selected_text;
        for (const QRect& area : recolored) {
            selected_text += area;
        }
        const QPointF origin(left, y + text_top_);
        painter.save();
        if (!selected_text.isEmpty() || !faded.isEmpty()) {
            painter.setClipRegion(QRegion(viewport()->rect()) - selected_text - faded);
        }
        painter.setPen(colors.foreground);
        chunks.draw(painter, origin, text_colors, from_x, to_x);
        if (const QRegion area = faded - selected_text; !area.isEmpty()) {
            painter.setClipRegion(area);
            painter.setOpacity(colors.diagnostics.unnecessary_opacity);
            chunks.draw(painter, origin, text_colors, from_x, to_x);
        }
        const auto draw_selected = [&](const QRegion& area, qreal opacity) {
            if (!area.isEmpty()) {
                painter.setClipRegion(area);
                painter.setOpacity(opacity);
                chunks.draw_in(painter, origin, selection_foreground, from_x, to_x);
            }
        };
        draw_selected(selected_text - faded, 1);
        draw_selected(selected_text & faded, colors.diagnostics.unnecessary_opacity);
        painter.restore();
        const QFontMetricsF metrics(font());
        for (const QRectF& area : struck) {
            painter.fillRect(QRectF(area.x(),
                                    y + text_top_ + metrics.ascent() - metrics.strikeOutPos(),
                                    area.width(), std::max<qreal>(1, metrics.lineWidth())),
                             colors.foreground);
        }
        for (const QRectF& area : linked) {
            painter.fillRect(QRectF(area.x(),
                                    y + text_top_ + metrics.ascent() + metrics.underlinePos(),
                                    area.width(), std::max<qreal>(1, metrics.lineWidth())),
                             colors.link);
        }
        if (render_whitespace_ != core::RenderWhitespace::none) {
            std::vector<core::ColumnRange> selected;
            if (render_whitespace_ == core::RenderWhitespace::selection) {
                for (const core::Selection& selection : selections) {
                    const std::size_t from = std::max(selection.start(), line_begin);
                    const std::size_t to = std::min(selection.end(), line_end);
                    if (from < to) {
                        selected.push_back({text.utf16_offset(from) - line_units,
                                            text.utf16_offset(to) - line_units});
                    }
                }
            }
            draw_whitespace(painter, *layout, part, selected, shown, left, y, colors.whitespace);
        }
        widest = std::max(widest, scroll_width(indent + chunks.width()));

        if (caret_visible_ && hasFocus()) {
            for (const core::Selection& selection : selections) {
                if (selection.active < line_begin || selection.active > line_end) {
                    continue;
                }
                const std::size_t column = text.utf16_offset(selection.active) - line_units;
                // A caret off screen would only have the part it is in laid out for nothing.
                if (caret_part(*layout, column, selection.active) != part || column < shown.first ||
                    column > shown.second) {
                    continue;
                }
                const int x = static_cast<int>(left + chunks.x_of(column - begin));
                painter.fillRect(QRect(x, y, caret_width, line_height_), colors.cursor);
                if (!preedit_.isEmpty() &&
                    selection.active == document_->selections().primary().active) {
                    QFont underlined = font();
                    underlined.setUnderline(true);
                    painter.setFont(underlined);
                    painter.drawText(QPoint(x + 2, y + text_top_ + QFontMetrics(font()).ascent()),
                                     preedit_);
                    painter.setFont(font());
                }
            }
        }
    }

    // The gutter covers the horizontally scrolled text and carries the line numbers.
    const int gutter = gutter_width();
    painter.fillRect(QRect(0, 0, gutter, viewport()->height()), colors.gutter_background);
    for (std::size_t row = first; row < last; ++row) {
        const std::size_t line = line_of_row(row);
        if (row != first_row(line)) {
            continue;
        }
        const int y = static_cast<int>(row) * line_height_ - scroll_y;
        painter.setPen(line == active_line ? colors.line_number_active : colors.line_number);
        // From the top, like the text, so that numbers and text stand on one baseline.
        painter.drawText(QRect(0, y + text_top_, gutter - gutter_padding_, line_height_),
                         Qt::AlignRight | Qt::AlignTop, QString::number(line + 1));
    }

    if (scroll_y > 0 && colors.shadow.isValid()) {
        draw_scroll_shadow(painter, colors.shadow);
    }

    if (widest != max_line_width_) {
        const_cast<EditorView*>(this)->max_line_width_ = widest;
        const_cast<EditorView*>(this)->update_scroll_bars();
    }
}

} // namespace anvil::ui
