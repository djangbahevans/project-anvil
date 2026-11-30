#include "anvil/ui/watermark.hpp"

#include "anvil/ui/codicons.hpp"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QPainter>
#include <QPushButton>
#include <algorithm>

namespace anvil::ui {
namespace {

// `editorgroupview.css`.
constexpr int row_height = 28;
constexpr int row_padding = 8;
constexpr int row_gap = 8;
constexpr int row_radius = 4;
constexpr int row_font = 13;
constexpr int icon_size = 16;
constexpr int widest = 320;
constexpr int side_margin = 24;
constexpr int hidden_up_to_height = 478;
// `keybindingLabel.css`.
constexpr int key_height = 18;
constexpr int key_font = 11;
constexpr int key_least_text = 12;
constexpr int key_padding = 5;
constexpr int key_border = 1;
constexpr int key_radius = 3;
constexpr int key_margin = 2;
constexpr int chord_gap = 6;

// The font at a size of the style sheet, which the zoom multiplies.
QFont sized(QFont font, const Zoom* zoom, int pixels) {
    font.setPixelSize(scaled_by(zoom, pixels));
    return font;
}

// A keycap, or the text between two of them.
struct Piece {
    QString text = {};
    int left = 0;
    int width = 0;
    bool key = false;
};

struct Keys {
    std::vector<Piece> pieces;
    int width = 0;
};

Keys lay_out_keys(const WatermarkEntry& entry, const QFont& font, const Zoom* zoom) {
    const QFontMetrics keycap(sized(font, zoom, key_font));
    const QFontMetrics between(sized(font, zoom, row_font));
    std::vector<Piece> pieces;
    for (std::size_t step = 0; step < entry.keys.size(); ++step) {
        if (step > 0) {
            pieces.push_back({.width = scaled_by(zoom, chord_gap)});
        }
        for (std::size_t i = 0; i < entry.keys[step].size(); ++i) {
            if (i > 0 && !entry.key_separator.isEmpty()) {
                pieces.push_back({.text = entry.key_separator,
                                  .width = between.horizontalAdvance(entry.key_separator)});
            }
            const QString& key = entry.keys[step][i];
            const int text =
                std::max(scaled_by(zoom, key_least_text), keycap.horizontalAdvance(key));
            pieces.push_back(
                {.text = key,
                 .width = text + 2 * (scaled_by(zoom, key_padding) + scaled_by(zoom, key_border)),
                 .key = true});
        }
    }
    Keys keys;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const int margin = pieces[i].key ? scaled_by(zoom, key_margin) : 0;
        keys.width += i > 0 ? margin : 0;
        pieces[i].left = keys.width;
        keys.width += pieces[i].width + (i + 1 < pieces.size() ? margin : 0);
    }
    keys.pieces = std::move(pieces);
    return keys;
}

} // namespace

QString WatermarkEntry::shortcut() const {
    QStringList steps;
    for (const std::vector<QString>& step : keys) {
        steps << QStringList(step.begin(), step.end()).join(key_separator);
    }
    return steps.join(QLatin1Char(' '));
}

class Watermark::Row : public QPushButton {
public:
    Row(Watermark& list, WatermarkEntry entry)
        : QPushButton(&list), list_(list), entry_(std::move(entry)) {
        setAccessibleName(Watermark::tr("%1 (%2)").arg(entry_.title, entry_.shortcut()));
        setToolTip(entry_.title);
        setCursor(Qt::PointingHandCursor);
        // The pointer does not take the focus from where it is.
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        connect(this, &QPushButton::clicked, &list_,
                [this] { emit list_.activated(QString::fromStdString(entry_.command)); });
    }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            click();
            return;
        }
        QPushButton::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        const Zoom* zoom = list_.zoom_;
        const WorkbenchColors& colors = list_.colors_;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        paint_frame(painter);

        const int padding = scaled_by(zoom, row_padding);
        const int gap = scaled_by(zoom, row_gap);
        const int icon = scaled_by(zoom, icon_size);
        if (const auto code = codicon(entry_.icon)) {
            painter.setFont(sized(QFont(codicon_font_family()), zoom, icon_size));
            painter.setPen(colors.color("descriptionForeground"));
            painter.drawText(QRect(padding, 0, icon, height()), Qt::AlignCenter, QChar(*code));
        }

        const Keys keys = lay_out_keys(entry_, font(), zoom);
        const int keys_left = width() - padding - keys.width;
        const int title_left = padding + icon + gap;
        const QFont title = sized(font(), zoom, row_font);
        painter.setFont(title);
        painter.setPen(colors.color("foreground"));
        const int room = std::max(0, keys_left - gap - title_left);
        painter.drawText(QRect(title_left, 0, room, height()), Qt::AlignVCenter | Qt::AlignLeft,
                         QFontMetrics(title).elidedText(entry_.title, Qt::ElideRight, room));

        paint_keys(painter, keys, keys_left);
    }

private:
    void paint_frame(QPainter& painter) {
        const WorkbenchColors& colors = list_.colors_;
        const int radius = scaled_by(list_.zoom_, row_radius);
        const QRectF inside = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (underMouse() && colors.is_themed("toolbar.hoverBackground")) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.color("toolbar.hoverBackground"));
            painter.drawRoundedRect(rect(), radius, radius);
        }
        painter.setBrush(Qt::NoBrush);
        if (hasFocus()) {
            painter.setPen(QPen(colors.color("focusBorder"), 1));
            painter.drawRoundedRect(inside, radius, radius);
        } else if (underMouse() && colors.is_themed("toolbar.hoverOutline")) {
            painter.setPen(QPen(colors.color("toolbar.hoverOutline"), 1, Qt::DashLine));
            painter.drawRoundedRect(inside, radius, radius);
        }
    }

    void paint_keys(QPainter& painter, const Keys& keys, int left) {
        const Zoom* zoom = list_.zoom_;
        const WorkbenchColors& colors = list_.colors_;
        const int cap_height = scaled_by(zoom, key_height);
        const int top = (height() - cap_height) / 2;
        const int radius = scaled_by(zoom, key_radius);
        for (const Piece& piece : keys.pieces) {
            const QRect box(left + piece.left, top, piece.width, cap_height);
            if (piece.key) {
                const QRectF cap = QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5);
                painter.setPen(QPen(colors.color("keybindingLabel.border"), 1));
                painter.setBrush(colors.color("keybindingLabel.background"));
                painter.drawRoundedRect(cap, radius, radius);
                // The shadow inside the bottom edge, and the edge in a color of its own.
                painter.setPen(QPen(colors.color("widget.shadow"), 1));
                painter.drawLine(QPointF(cap.left() + radius, cap.bottom() - 1),
                                 QPointF(cap.right() - radius, cap.bottom() - 1));
                painter.setPen(QPen(colors.color("keybindingLabel.bottomBorder"), 1));
                painter.drawLine(QPointF(cap.left() + radius, cap.bottom()),
                                 QPointF(cap.right() - radius, cap.bottom()));
            }
            painter.setFont(sized(font(), zoom, piece.key ? key_font : row_font));
            painter.setPen(colors.color("keybindingLabel.foreground"));
            painter.drawText(box, Qt::AlignCenter, piece.text);
        }
    }

    Watermark& list_;
    WatermarkEntry entry_;
};

Watermark::Watermark(const WorkbenchColors& colors, QWidget* parent)
    : QWidget(parent), colors_(colors) {
    connect(&colors_, &WorkbenchColors::changed, this, [this] {
        for (Row* row : rows_) {
            row->update();
        }
    });
    hide();
}

void Watermark::set_zoom(const Zoom* zoom) {
    zoom_ = zoom;
    if (zoom_) {
        connect(zoom_, &Zoom::changed, this, [this] {
            relayout();
            update();
        });
    }
    relayout();
}

void Watermark::set_entries(const std::vector<WatermarkEntry>& entries) {
    if (entries == entries_) {
        return;
    }
    entries_ = entries;
    for (Row* row : rows_) {
        row->hide();
        row->deleteLater();
    }
    rows_.clear();
    for (const WatermarkEntry& entry : entries_) {
        rows_.push_back(new Row(*this, entry));
        rows_.back()->show();
    }
    relayout();
}

void Watermark::place(const QRect& area, bool wanted) {
    area_ = area;
    wanted_ = wanted;
    relayout();
}

void Watermark::relayout() {
    const int row = scaled_by(zoom_, row_height);
    const int width =
        std::min(scaled_by(zoom_, widest), area_.width() - 2 * scaled_by(zoom_, side_margin));
    const int height = row * static_cast<int>(rows_.size());
    const bool shown = wanted_ && !rows_.empty() && width > 0 &&
                       area_.height() > scaled_by(zoom_, hidden_up_to_height);
    if (shown) {
        setGeometry(area_.x() + (area_.width() - width) / 2,
                    area_.y() + (area_.height() - height) / 2, width, height);
        // Tab goes from the group that holds the list to its rows, in order. The rows are made
        // after the other widgets of the window, which puts them at the end of the chain.
        QWidget* previous = parentWidget();
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            rows_[i]->setGeometry(0, row * static_cast<int>(i), width, row);
            setTabOrder(previous, rows_[i]);
            previous = rows_[i];
        }
    }
    setVisible(shown);
}

} // namespace anvil::ui
