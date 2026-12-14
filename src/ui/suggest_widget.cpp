#include "anvil/ui/suggest_widget.hpp"

#include "anvil/core/document.hpp"
#include "anvil/ui/codicons.hpp"
#include "anvil/ui/completion_icons.hpp"
#include "anvil/ui/editor_view.hpp"
#include "anvil/ui/scroll_bar.hpp"

#include <QAbstractListModel>
#include <QApplication>
#include <QListView>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <algorithm>
#include <memory>
#include <utility>

namespace anvil::ui {
namespace {

// The sizes at zoom level 0; the list reads them through its zoom.
constexpr int border_px = 1;
constexpr int corner_radius_px = 4;
constexpr int icon_size_px = 16;
// The icon box starts this far from the left edge of a row, and the label this far.
constexpr int icon_left_px = 2;
constexpr int label_left_px = 22;
constexpr int row_right_px = 10;
constexpr int detail_gap_px = 12;
constexpr int window_margin_px = 4;
// The size of the text of a detail as a share of the size of the text of a label.
constexpr int detail_font_percent = 85;
// A detail takes this share of a row at most, so that the label stays readable.
constexpr int detail_max_percent = 50;
constexpr int minimum_width_px = 120;

QFont scaled_font(const QFont& font, int percent) {
    QFont scaled = font;
    if (font.pixelSize() > 0) {
        scaled.setPixelSize(std::max(1, font.pixelSize() * percent / 100));
    } else if (font.pointSizeF() > 0) {
        scaled.setPointSizeF(font.pointSizeF() * percent / 100.0);
    }
    return scaled;
}

// The ranges of the characters at `positions`, which ascend.
std::vector<core::MatchRange> ranges_of(const std::vector<std::size_t>& positions) {
    std::vector<core::MatchRange> ranges;
    for (const std::size_t position : positions) {
        if (!ranges.empty() && ranges.back().end == position) {
            ++ranges.back().end;
        } else {
            ranges.push_back({position, position + 1});
        }
    }
    return ranges;
}

} // namespace

class SuggestWidget::Model : public QAbstractListModel {
public:
    struct Row {
        std::size_t suggestion = 0;
        std::vector<core::MatchRange> label_ranges;
    };

    using QAbstractListModel::QAbstractListModel;

    void reset(std::vector<Row> rows) {
        beginResetModel();
        rows_ = std::move(rows);
        endResetModel();
    }
    const std::vector<Row>& rows() const {
        return rows_;
    }
    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : static_cast<int>(rows_.size());
    }
    QVariant data(const QModelIndex&, int) const override {
        return {};
    }

private:
    std::vector<Row> rows_;
};

class SuggestWidget::Delegate : public QStyledItemDelegate {
public:
    Delegate(const SuggestWidget& widget, QObject* parent)
        : QStyledItemDelegate(parent), widget_(widget) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return {0, widget_.row_size()};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const WorkbenchColors& colors = widget_.colors_;
        const Model::Row& row = widget_.model_->rows()[static_cast<std::size_t>(index.row())];
        const Suggestion& suggestion = widget_.suggestions_[row.suggestion];
        const bool selected = option.state & QStyle::State_Selected;
        const QRect rect = option.rect;

        painter->save();
        painter->setClipRect(rect);
        if (selected) {
            painter->fillRect(rect, colors.color("editorSuggestWidget.selectedBackground"));
        }
        const QColor text = colors.color(selected ? "editorSuggestWidget.selectedForeground"
                                                  : "editorSuggestWidget.foreground");
        const QColor accent = colors.color(selected ? "editorSuggestWidget.focusHighlightForeground"
                                                    : "editorSuggestWidget.highlightForeground");

        const std::string_view icon_key = completion_color_key(suggestion.item.kind);
        QColor icon_color = text;
        if (selected) {
            icon_color = colors.color("editorSuggestWidget.selectedIconForeground");
        } else if (!icon_key.empty()) {
            icon_color = colors.color(icon_key);
        }
        const QString family = codicon_font_family();
        if (!family.isEmpty()) {
            QFont icon_font(family);
            icon_font.setPixelSize(widget_.zoomed(icon_size_px));
            painter->setFont(icon_font);
            painter->setPen(icon_color);
            painter->drawText(QRect(rect.left() + widget_.zoomed(icon_left_px), rect.top(),
                                    widget_.zoomed(icon_size_px), rect.height()),
                              Qt::AlignCenter,
                              QString(QChar(completion_glyph(suggestion.item.kind))));
        }

        QFont bold = option.font;
        bold.setBold(true);
        const QFontMetrics plain_metrics(option.font);
        const QFontMetrics bold_metrics(bold);
        const int right = rect.right() - widget_.zoomed(row_right_px);
        int label_limit = right;

        if (selected && !suggestion.detail.isEmpty()) {
            const QFont small = scaled_font(option.font, detail_font_percent);
            const QFontMetrics small_metrics(small);
            const int room = (rect.width() * detail_max_percent) / 100;
            const QString detail =
                small_metrics.elidedText(suggestion.detail, Qt::ElideRight, room);
            const int width = small_metrics.horizontalAdvance(detail);
            painter->setFont(small);
            painter->setPen(text);
            painter->drawText(QRect(right - width, rect.top(), width, rect.height()),
                              Qt::AlignVCenter | Qt::AlignRight, detail);
            label_limit = right - width - widget_.zoomed(detail_gap_px);
        }

        const int x_start = rect.left() + widget_.zoomed(label_left_px);
        const QString label = QString::fromStdString(suggestion.item.label);
        const QString shown =
            plain_metrics.elidedText(label, Qt::ElideRight, std::max(0, label_limit - x_start));
        const qsizetype kept =
            shown == label ? label.size() : std::max<qsizetype>(0, shown.size() - 1);
        const int baseline =
            rect.top() + (rect.height() - plain_metrics.height()) / 2 + plain_metrics.ascent();
        int x = x_start;
        qsizetype position = 0;
        const auto draw = [&](qsizetype from, qsizetype to, bool highlighted) {
            if (from >= to) {
                return;
            }
            const QString part = shown.mid(from, to - from);
            painter->setFont(highlighted ? bold : option.font);
            painter->setPen(highlighted ? accent : text);
            painter->drawText(x, baseline, part);
            x += (highlighted ? bold_metrics : plain_metrics).horizontalAdvance(part);
        };
        const auto clamp = [&](std::size_t offset) {
            return static_cast<qsizetype>(std::min(offset, static_cast<std::size_t>(kept)));
        };
        for (const core::MatchRange& range : row.label_ranges) {
            const qsizetype start = clamp(range.start);
            const qsizetype end = clamp(range.end);
            draw(position, start, false);
            draw(start, end, true);
            position = std::max(position, end);
        }
        draw(position, shown.size(), false);
        painter->restore();
    }

private:
    const SuggestWidget& widget_;
};

SuggestWidget::SuggestWidget(QWidget* window, const WorkbenchColors& colors)
    : QFrame(window), colors_(colors), window_(window) {
    hide();
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_TranslucentBackground);

    list_ = new QListView(this);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setUniformItemSizes(true);
    list_->setAutoFillBackground(false);
    list_->viewport()->setAutoFillBackground(false);
    auto* bar =
        new ScrollBar(Qt::Vertical, ScrollBar::list_width, "editorSuggestWidget.background");
    bar->set_colors(&colors_);
    list_->setVerticalScrollBar(bar);
    list_->setItemDelegate(new Delegate(*this, list_));
    model_ = new Model(this);
    list_->setModel(model_);

    connect(list_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& current) {
                if (current.isValid()) {
                    emit selection_changed(
                        model_->rows()[static_cast<std::size_t>(current.row())].suggestion);
                }
            });
    connect(list_, &QListView::clicked, this, [this](const QModelIndex& index) {
        select_row(static_cast<std::size_t>(index.row()));
        accept();
    });
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* now) { on_focus_changed(now); });
    connect(&colors_, &WorkbenchColors::changed, this, [this] {
        update();
        list_->viewport()->update();
    });
}

SuggestWidget::~SuggestWidget() = default;

void SuggestWidget::set_zoom(const Zoom* zoom) {
    if (zoom_) {
        disconnect(zoom_, &Zoom::changed, this, nullptr);
    }
    zoom_ = zoom;
    if (zoom_) {
        connect(zoom_, &Zoom::changed, this, &SuggestWidget::apply_zoom);
    }
    apply_zoom();
}

void SuggestWidget::apply_zoom() {
    static_cast<ScrollBar*>(list_->verticalScrollBar())->set_zoom_level(zoom_ ? zoom_->level() : 0);
    if (is_open()) {
        place();
    }
}

int SuggestWidget::row_size() const {
    return view_ ? std::max(1, view_->line_height()) : zoomed(19);
}

int SuggestWidget::visible_rows() const {
    return rows_;
}

void SuggestWidget::open(EditorView& view, std::vector<Suggestion> suggestions, bool choices) {
    dismiss();
    const std::shared_ptr<core::Document>& document = view.document();
    if (!document || suggestions.empty()) {
        return;
    }
    const core::Selection& caret = document->selections().primary();
    const core::Text& text = document->text();
    const core::Position position = text.position_at(caret.active);

    choices_ = choices;
    suggestions_ = std::move(suggestions);
    std::vector<core::SuggestionItem> items;
    items.reserve(suggestions_.size());
    first_range_start_ = suggestions_.front().item.range_start;
    for (const Suggestion& suggestion : suggestions_) {
        items.push_back(suggestion.item);
        first_range_start_ = std::min(first_range_start_, suggestion.item.range_start);
    }
    filter_.emplace(std::move(items), position.column);
    document_ = document.get();
    line_ = position.line;
    leading_line_.clear();

    view_ = &view;
    view_guard_ = &view;
    connect_view(view);
    refresh();
}

void SuggestWidget::connect_view(EditorView& view) {
    connect(&view, &EditorView::text_changed, this, [this] { refresh(); });
    connect(&view, &EditorView::selections_changed, this, [this] { refresh(); });
    connect(&view, &EditorView::content_changed, this, [this] { refresh(); });
    connect(view.verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { place(); });
    connect(view.horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { place(); });
    connect(&view, &QObject::destroyed, this, [this] {
        view_guard_.clear();
        view_ = nullptr;
        window_->removeEventFilter(this);
        reset_state();
        emit dismissed();
    });
    view.installEventFilter(this);
    window_->installEventFilter(this);
}

void SuggestWidget::disconnect_view() {
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
        disconnect(view_->verticalScrollBar(), nullptr, this, nullptr);
        disconnect(view_->horizontalScrollBar(), nullptr, this, nullptr);
        view_->removeEventFilter(this);
    }
    window_->removeEventFilter(this);
}

void SuggestWidget::reset_state() {
    filter_.reset();
    suggestions_.clear();
    document_ = nullptr;
    model_->reset({});
    hide();
}

void SuggestWidget::dismiss() {
    if (!is_open()) {
        return;
    }
    disconnect_view();
    view_guard_.clear();
    view_ = nullptr;
    reset_state();
    emit dismissed();
}

void SuggestWidget::refresh() {
    if (!is_open()) {
        return;
    }
    const std::shared_ptr<core::Document>& document = view_->document();
    if (!document || document.get() != document_) {
        dismiss();
        return;
    }
    if (choices_) {
        const auto choice = view_->snippet_choice();
        if (!choice) {
            dismiss();
            return;
        }
        const auto& range = choice->ranges.front();
        const auto position = document->text().position_at(range.start());
        line_ = position.line;
        first_range_start_ = position.column;
        if (model_->rowCount() == 0) {
            std::vector<Model::Row> rows;
            for (std::size_t i = 0; i < suggestions_.size(); ++i) {
                rows.push_back({.suggestion = i, .label_ranges = {}});
            }
            model_->reset(std::move(rows));
            select_first();
        }
        place();
        return;
    }
    const core::Selection& caret = document->selections().primary();
    const core::Text& text = document->text();
    const core::Position position = text.position_at(caret.active);
    if (!caret.empty() || position.line != line_ || position.column < first_range_start_) {
        dismiss();
        return;
    }
    const std::size_t line_start = text.line_start(position.line);
    std::string leading = text.slice(line_start, caret.active - line_start);
    if (leading != leading_line_ || model_->rowCount() == 0) {
        leading_line_ = std::move(leading);
        const std::vector<core::FilteredSuggestion>& result = filter_->filter(leading_line_);
        if (result.empty()) {
            dismiss();
            return;
        }
        rebuild(result);
    }
    place();
}

void SuggestWidget::rebuild(const std::vector<core::FilteredSuggestion>& result) {
    std::vector<Model::Row> rows;
    rows.reserve(result.size());
    for (const core::FilteredSuggestion& filtered : result) {
        rows.push_back(
            {.suggestion = filtered.item, .label_ranges = ranges_of(filtered.score.positions)});
    }
    model_->reset(std::move(rows));
    select_row(std::min(filter_->preselected(), result.size() - 1));
}

void SuggestWidget::place() {
    if (!is_open() || model_->rowCount() == 0) {
        return;
    }
    const core::Text& text = view_->document()->text();
    const std::size_t anchor = text.offset_at({line_, first_range_start_});
    const QRect caret = view_->cursor_rect(anchor);
    QWidget* viewport = view_->viewport();
    // A list over a line that has scrolled out of the editor is hidden, and comes back with it.
    if (!viewport->isVisible() || !viewport->rect().intersects(caret)) {
        hide();
        return;
    }

    list_->setFont(view_->font());
    const int row = row_size();
    const int border = zoomed(border_px);
    const int margin = zoomed(window_margin_px);
    const int wanted_rows =
        std::min(static_cast<int>(model_->rowCount()), static_cast<int>(max_visible_rows));
    const QPoint line_top = viewport->mapTo(window_, caret.topLeft());
    const int line_bottom = line_top.y() + caret.height();
    const int below = window_->height() - line_bottom - margin;
    const int above = line_top.y() - margin;
    const int needed = wanted_rows * row + 2 * border;
    bool put_below = needed <= below || (needed > above && below >= above);
    const int room = put_below ? below : above;
    rows_ = std::clamp((room - 2 * border) / row, 1, wanted_rows);
    const int height = rows_ * row + 2 * border;
    const int width = std::clamp(zoomed(default_width), zoomed(minimum_width_px),
                                 std::max(zoomed(minimum_width_px), window_->width() - 2 * margin));
    const int x = std::clamp(line_top.x() - zoomed(label_left_px), margin,
                             std::max(margin, window_->width() - width - margin));
    const int y = put_below ? line_bottom : line_top.y() - height;

    setGeometry(x, y, width, height);
    list_->setGeometry(border, border, width - 2 * border, height - 2 * border);
    list_->doItemsLayout();
    show();
    raise();
    if (selected_row()) {
        list_->scrollTo(model_->index(static_cast<int>(*selected_row())));
    }
}

std::vector<std::size_t> SuggestWidget::shown() const {
    std::vector<std::size_t> result;
    for (const Model::Row& row : model_->rows()) {
        result.push_back(row.suggestion);
    }
    return result;
}

std::vector<std::string> SuggestWidget::shown_labels() const {
    std::vector<std::string> labels;
    for (const Model::Row& row : model_->rows()) {
        labels.push_back(suggestions_[row.suggestion].item.label);
    }
    return labels;
}

std::optional<std::size_t> SuggestWidget::selected_row() const {
    const QModelIndex current = list_->currentIndex();
    if (!current.isValid()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(current.row());
}

std::optional<std::size_t> SuggestWidget::selected() const {
    const auto row = selected_row();
    if (!row) {
        return std::nullopt;
    }
    return model_->rows()[*row].suggestion;
}

std::vector<core::MatchRange> SuggestWidget::label_highlights(std::size_t row) const {
    return row < model_->rows().size() ? model_->rows()[row].label_ranges
                                       : std::vector<core::MatchRange>{};
}

void SuggestWidget::select_row(std::size_t row) {
    if (row >= model_->rows().size()) {
        return;
    }
    const QModelIndex index = model_->index(static_cast<int>(row));
    list_->setCurrentIndex(index);
    list_->scrollTo(index);
}

void SuggestWidget::move_selection(std::ptrdiff_t rows, bool wrap) {
    const auto count = static_cast<std::ptrdiff_t>(model_->rows().size());
    const auto row = selected_row();
    if (count == 0 || !row) {
        return;
    }
    std::ptrdiff_t target = static_cast<std::ptrdiff_t>(*row) + rows;
    if (wrap) {
        target = ((target % count) + count) % count;
    } else {
        target = std::clamp<std::ptrdiff_t>(target, 0, count - 1);
    }
    select_row(static_cast<std::size_t>(target));
}

void SuggestWidget::select_next() {
    move_selection(1, true);
}

void SuggestWidget::select_previous() {
    move_selection(-1, true);
}

void SuggestWidget::select_next_page() {
    move_selection(std::max(1, rows_ - 1), false);
}

void SuggestWidget::select_previous_page() {
    move_selection(-std::max(1, rows_ - 1), false);
}

void SuggestWidget::select_first() {
    select_row(0);
}

void SuggestWidget::select_last() {
    select_row(model_->rows().empty() ? 0 : model_->rows().size() - 1);
}

void SuggestWidget::accept() {
    const auto suggestion = selected();
    if (!suggestion) {
        return;
    }
    emit accepted(*suggestion);
    dismiss();
}

void SuggestWidget::on_focus_changed(QWidget* now) {
    if (is_open() && now && now != view_guard_ && !isAncestorOf(now)) {
        dismiss();
    }
}

bool SuggestWidget::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
    if (type == QEvent::Resize || type == QEvent::Move || type == QEvent::Show ||
        type == QEvent::Hide) {
        if (is_open()) {
            place();
        }
    }
    return QFrame::eventFilter(watched, event);
}

void SuggestWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = zoomed(corner_radius_px);
    painter.setPen(colors_.color("editorSuggestWidget.border"));
    painter.setBrush(colors_.color("editorSuggestWidget.background"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

} // namespace anvil::ui
