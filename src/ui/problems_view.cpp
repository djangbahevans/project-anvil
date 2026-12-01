#include "anvil/ui/problems_view.hpp"

#include "anvil/ui/codicons.hpp"
#include "anvil/ui/scroll_bar.hpp"
#include "anvil/ui/seti_icons.hpp"

#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QStackedLayout>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <algorithm>
#include <tuple>

namespace anvil::ui {
namespace {

constexpr int row_height = 22;
constexpr int font_pixels = 13;
constexpr int icon_pixels = 16;
constexpr int indent = 8;
constexpr int part_gap = 6;
constexpr int twistie_size = 16;
constexpr int badge_padding = 6;
constexpr int badge_height = 18;
constexpr int message_margin = 20;

// What a row holds, besides the text that assistive technology reads.
enum Role {
    NameRole = Qt::UserRole + 1,
    // The directory of a file, or the source and code of a problem.
    DetailRole,
    // The number of problems of a file, or the place of a problem.
    SuffixRole,
    // The severity of a problem; absent for a file.
    SeverityRole,
};

QString from_utf8(const std::string& text) {
    return QString::fromStdString(text);
}

std::string first_line(const std::string& message) {
    return message.substr(0, message.find_first_of("\r\n"));
}

// VS Code's `source(code)`, either of which can be missing.
std::string origin_of(const core::Diagnostic& diagnostic) {
    return diagnostic.code.empty() ? diagnostic.source
                                   : diagnostic.source + "(" + diagnostic.code + ")";
}

QString place_of(const core::Diagnostic& diagnostic) {
    return QStringLiteral("[Ln %1, Col %2]")
        .arg(diagnostic.range.start.line + 1)
        .arg(diagnostic.range.start.column + 1);
}

QString packed(std::size_t count) {
    if (count > 9999) {
        return QStringLiteral("10K+");
    }
    const QString digits = QString::number(count);
    return count > 999 ? digits.left(1) + QLatin1Char('K') : digits;
}

} // namespace

QString problem_counts_text(const core::DiagnosticStore::Counts& counts) {
    QString text = QStringLiteral("$(error) %1 $(warning) %2")
                       .arg(packed(counts.errors), packed(counts.warnings));
    if (counts.information > 0) {
        text += QStringLiteral(" $(info) %1").arg(packed(counts.information));
    }
    return text;
}

QString problem_counts_tooltip(const core::DiagnosticStore::Counts& counts) {
    QStringList titles;
    if (counts.errors > 0) {
        titles.push_back(ProblemsView::tr("Errors: %1").arg(counts.errors));
    }
    if (counts.warnings > 0) {
        titles.push_back(ProblemsView::tr("Warnings: %1").arg(counts.warnings));
    }
    if (counts.information > 0) {
        titles.push_back(ProblemsView::tr("Infos: %1").arg(counts.information));
    }
    return titles.isEmpty() ? ProblemsView::tr("No Problems") : titles.join(QStringLiteral(", "));
}

class ProblemsView::Delegate : public QStyledItemDelegate {
public:
    Delegate(const WorkbenchColors& colors, const QTreeView& view, QObject* parent)
        : QStyledItemDelegate(parent), colors_(colors), view_(view) {}

    void set_zoom(const Zoom* zoom) {
        zoom_ = zoom;
    }

    QColor text_color(const QModelIndex& index) const {
        if (view_.selectionModel()->isSelected(index)) {
            return colors_.color(view_.hasFocus() ? "list.activeSelectionForeground"
                                                  : "list.inactiveSelectionForeground");
        }
        return colors_.color("foreground");
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        painter->save();
        painter->setFont(option.font);
        const QFontMetrics metrics(option.font);
        const bool selected = view_.selectionModel()->isSelected(index);
        const QColor text = text_color(index);
        const QColor dim = selected ? text : colors_.color("descriptionForeground");
        const int gap = scaled_by(zoom_, part_gap);
        QRect area = option.rect.adjusted(0, 0, -gap, 0);

        const int icon = scaled_by(zoom_, icon_pixels);
        draw_icon(*painter, QRect(area.left(), area.top(), icon, area.height()), index);
        area.setLeft(area.left() + icon + gap);

        const auto draw = [&](const QString& part, const QColor& color) {
            if (part.isEmpty() || area.width() <= 0) {
                return;
            }
            const QString shown = metrics.elidedText(part, Qt::ElideRight, area.width());
            painter->setPen(color);
            painter->drawText(area, Qt::AlignVCenter | Qt::AlignLeft, shown);
            area.setLeft(area.left() + metrics.horizontalAdvance(shown) + gap);
        };
        draw(index.data(NameRole).toString(), text);
        draw(index.data(DetailRole).toString(), dim);
        if (index.data(SeverityRole).isValid()) {
            draw(index.data(SuffixRole).toString(), dim);
        } else if (area.width() > 0) {
            const QString count = index.data(SuffixRole).toString();
            const int height = scaled_by(zoom_, badge_height);
            const int width = std::max(height, metrics.horizontalAdvance(count) +
                                                   2 * scaled_by(zoom_, badge_padding));
            const QRect badge(area.left(), area.center().y() - height / 2, width, height);
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(colors_.color("badge.background"));
            painter->drawRoundedRect(badge, height / 2.0, height / 2.0);
            painter->setPen(colors_.color("badge.foreground"));
            painter->drawText(badge, Qt::AlignCenter, count);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
        return {option.rect.width(), scaled_by(zoom_, row_height)};
    }

private:
    // The severity of a problem, or the icon of a file.
    void draw_icon(QPainter& painter, const QRect& area, const QModelIndex& index) const {
        QString family;
        QChar glyph;
        QColor color;
        int scaled_pixels = scaled_by(zoom_, icon_pixels);
        if (const QVariant severity = index.data(SeverityRole); severity.isValid()) {
            const auto level = static_cast<core::DiagnosticSeverity>(severity.toInt());
            const char* name = "info";
            const char* key = "problemsInfoIcon.foreground";
            if (level == core::DiagnosticSeverity::error) {
                name = "error";
                key = "problemsErrorIcon.foreground";
            } else if (level == core::DiagnosticSeverity::warning) {
                name = "warning";
                key = "problemsWarningIcon.foreground";
            }
            const auto code = codicon(name);
            if (!code) {
                return;
            }
            family = codicon_font_family();
            glyph = QChar(*code);
            color = colors_.color(key);
        } else {
            const SetiIcon icon = seti_file_icon(index.data(NameRole).toString().toStdString(), {});
            const SetiGlyph& shown =
                colors_.kind() == core::ThemeKind::light ? icon.light : icon.dark;
            family = seti_font_family();
            glyph = QChar(shown.code);
            color = shown.color == 0 ? text_color(index) : QColor::fromRgb(shown.color);
            scaled_pixels = scaled_pixels * seti_font_percent / 100;
        }
        if (family.isEmpty()) {
            return;
        }
        painter.save();
        QFont font(family);
        font.setPixelSize(scaled_pixels);
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(area, Qt::AlignCenter, QString(glyph));
        painter.restore();
    }

    const WorkbenchColors& colors_;
    const QTreeView& view_;
    const Zoom* zoom_ = nullptr;
};

class ProblemsView::Tree : public QTreeView {
public:
    Tree(const WorkbenchColors& colors, QWidget* parent) : QTreeView(parent), colors_(colors) {
        setHeaderHidden(true);
        setUniformRowHeights(true);
        setExpandsOnDoubleClick(false);
        setEditTriggers(NoEditTriggers);
        setFrameShape(NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* bar = new ScrollBar(Qt::Vertical, ScrollBar::list_width, "panel.background");
        bar->set_colors(&colors);
        setVerticalScrollBar(bar);
        setVerticalScrollMode(ScrollPerPixel);
        setMouseTracking(true);
    }

    void apply_zoom(const Zoom* zoom) {
        zoom_ = zoom;
        setIndentation(scaled_by(zoom, twistie_size) + scaled_by(zoom, indent));
        static_cast<ScrollBar*>(verticalScrollBar())->set_zoom_level(zoom ? zoom->level() : 0);
        doItemsLayout();
        viewport()->update();
    }

protected:
    void mouseMoveEvent(QMouseEvent* event) override {
        const QModelIndex index = indexAt(event->position().toPoint());
        if (index != hovered_) {
            hovered_ = index;
            viewport()->update();
        }
        QTreeView::mouseMoveEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        hovered_ = QModelIndex();
        viewport()->update();
        QTreeView::leaveEvent(event);
    }

    void drawRow(QPainter* painter, const QStyleOptionViewItem& option,
                 const QModelIndex& index) const override {
        const QRect row(0, option.rect.top(), viewport()->width(), option.rect.height());
        if (selectionModel()->isSelected(index)) {
            painter->fillRect(row, colors_.color(hasFocus() ? "list.activeSelectionBackground"
                                                            : "list.inactiveSelectionBackground"));
        } else if (index == hovered_) {
            painter->fillRect(row, colors_.color("list.hoverBackground"));
        }
        QTreeView::drawRow(painter, option, index);
    }

    void drawBranches(QPainter* painter, const QRect& rect,
                      const QModelIndex& index) const override {
        if (!model()->hasChildren(index)) {
            return;
        }
        const auto glyph = codicon(isExpanded(index) ? "chevron-down" : "chevron-right");
        const QString family = codicon_font_family();
        if (!glyph || family.isEmpty()) {
            return;
        }
        painter->save();
        QFont font(family);
        const int scaled_size = scaled_by(zoom_, twistie_size);
        font.setPixelSize(scaled_size);
        painter->setFont(font);
        painter->setPen(static_cast<const Delegate*>(itemDelegate())->text_color(index));
        painter->drawText(QRect(rect.right() - scaled_size, rect.top(), scaled_size, rect.height()),
                          Qt::AlignCenter, QString(QChar(*glyph)));
        painter->restore();
    }

private:
    const WorkbenchColors& colors_;
    const Zoom* zoom_ = nullptr;
    QPersistentModelIndex hovered_;
};

ProblemsView::ProblemsView(const core::DiagnosticStore& store, const WorkbenchColors& colors,
                           QWidget* parent)
    : QWidget(parent), store_(store), colors_(colors) {
    pages_ = new QStackedLayout(this);
    tree_ = new Tree(colors_, this);
    model_ = new QStandardItemModel(this);
    tree_->setModel(model_);
    delegate_ = new Delegate(colors_, *tree_, this);
    tree_->setItemDelegate(delegate_);
    tree_->setAccessibleName(tr("Problems"));
    tree_->installEventFilter(this);
    setFocusProxy(tree_);
    message_ = new QLabel(tr("No problems have been detected in the workspace."), this);
    message_->setWordWrap(true);
    message_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    message_->setAutoFillBackground(true);
    pages_->addWidget(message_);
    pages_->addWidget(tree_);

    connect(tree_, &QTreeView::clicked, this,
            [this](const QModelIndex& index) { activate(index, true); });
    connect(tree_, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        if (index.parent().isValid()) {
            activate(index, false);
        }
    });
    const auto remember = [this](const QModelIndex& index, bool folded) {
        if (!index.parent().isValid()) {
            files_[static_cast<std::size_t>(index.row())].folded = folded;
        }
    };
    connect(tree_, &QTreeView::collapsed, this,
            [remember](const QModelIndex& index) { remember(index, true); });
    connect(tree_, &QTreeView::expanded, this,
            [remember](const QModelIndex& index) { remember(index, false); });
    connect(&colors_, &WorkbenchColors::changed, this, [this] { apply_colors(); });

    apply_zoom();
    const std::vector<core::Uri> resources = store_.resources();
    update_resources(resources);
}

ProblemsView::~ProblemsView() = default;

QTreeView* ProblemsView::tree() const {
    return tree_;
}

QString ProblemsView::message() const {
    return pages_->currentWidget() == message_ ? message_->text() : QString();
}

void ProblemsView::set_zoom(const Zoom* zoom) {
    zoom_ = zoom;
    if (zoom) {
        connect(zoom, &Zoom::changed, this, [this] { apply_zoom(); });
    }
    apply_zoom();
}

void ProblemsView::apply_zoom() {
    QFont font = this->font();
    font.setPixelSize(scaled_by(zoom_, font_pixels));
    tree_->setFont(font);
    message_->setFont(font);
    const int margin = scaled_by(zoom_, message_margin);
    message_->setContentsMargins(margin, margin / 2, margin, margin / 2);
    delegate_->set_zoom(zoom_);
    tree_->apply_zoom(zoom_);
    apply_colors();
}

void ProblemsView::apply_colors() {
    QPalette palette = tree_->palette();
    palette.setColor(QPalette::Base, colors_.color("panel.background"));
    // The tree draws the selection itself; the style would paint the Highlight over the twistie
    // column.
    palette.setColor(QPalette::Highlight, Qt::transparent);
    tree_->setPalette(palette);
    QPalette message = message_->palette();
    message.setColor(QPalette::Window, colors_.color("panel.background"));
    message.setColor(QPalette::WindowText, colors_.color("foreground"));
    message_->setPalette(message);
    tree_->viewport()->update();
}

void ProblemsView::set_workspace(std::optional<std::filesystem::path> folder) {
    workspace_ = std::move(folder);
    for (std::size_t row = 0; row < files_.size(); ++row) {
        label(model_->item(static_cast<int>(row)), files_[row]);
    }
}

bool ProblemsView::before(const File& a, const File& b) {
    return std::tie(a.problems.front().severity, a.path, a.name) <
           std::tie(b.problems.front().severity, b.path, b.name);
}

void ProblemsView::update_resources(std::span<const core::Uri> resources) {
    for (const core::Uri& resource : resources) {
        update(resource);
    }
    show_page();
}

void ProblemsView::update(const core::Uri& resource) {
    std::vector<core::Diagnostic> problems = store_.of(resource);
    std::erase_if(problems, [](const core::Diagnostic& diagnostic) {
        return diagnostic.severity == core::DiagnosticSeverity::hint;
    });
    std::ranges::stable_sort(problems, [](const core::Diagnostic& a, const core::Diagnostic& b) {
        return std::tie(a.severity, a.range.start, a.range.end) <
               std::tie(b.severity, b.range.start, b.range.end);
    });

    const auto known = std::ranges::find(files_, resource, &File::resource);
    const bool shown = known != files_.end();
    const int row = static_cast<int>(known - files_.begin());
    if (shown ? known->problems == problems : problems.empty()) {
        return;
    }
    if (problems.empty()) {
        files_.erase(known);
        model_->removeRow(row);
        return;
    }

    File file{resource, {}, {}, std::move(problems), shown && known->folded};
    const std::filesystem::path path = resource.file_path().value_or(resource.path);
    file.path = path.parent_path().generic_string();
    file.name = path.filename().string();

    // Where the selection was in this file's rows, to put it back.
    std::optional<core::Diagnostic> current;
    const QModelIndex selected = tree_->currentIndex();
    if (shown && selected.parent().isValid() && selected.parent().row() == row) {
        current = known->problems[static_cast<std::size_t>(selected.row())];
    }
    const bool file_current =
        shown && !selected.parent().isValid() && selected.isValid() && selected.row() == row;

    if (shown) {
        files_.erase(known);
    }
    const auto at =
        std::ranges::find_if(files_, [&](const File& other) { return before(file, other); });
    const int target = static_cast<int>(at - files_.begin());
    files_.insert(at, file);

    QStandardItem* item = nullptr;
    if (shown && target == row) {
        item = model_->item(row);
        item->removeRows(0, item->rowCount());
        label(item, file);
        fill(item, file);
    } else {
        if (shown) {
            model_->removeRow(row);
        }
        item = file_row(file);
        model_->insertRow(target, item);
    }
    tree_->setExpanded(item->index(), !file.folded);

    if (current) {
        const auto found = std::ranges::find(file.problems, *current);
        if (found != file.problems.end()) {
            tree_->setCurrentIndex(
                item->child(static_cast<int>(found - file.problems.begin()))->index());
        }
    } else if (file_current) {
        tree_->setCurrentIndex(item->index());
    }
}

QStandardItem* ProblemsView::file_row(const File& file) const {
    auto* row = new QStandardItem;
    label(row, file);
    fill(row, file);
    return row;
}

void ProblemsView::label(QStandardItem* row, const File& file) const {
    std::filesystem::path directory = file.path;
    if (workspace_) {
        const std::filesystem::path relative = directory.lexically_relative(*workspace_);
        if (!relative.empty() && *relative.begin() != "..") {
            directory = relative == "." ? std::filesystem::path() : relative;
        }
    }
    const QString name = from_utf8(file.name);
    const QString shown = from_utf8(directory.generic_string());
    const QString count = QString::number(file.problems.size());
    row->setData(name, NameRole);
    row->setData(shown, DetailRole);
    row->setData(count, SuffixRole);
    row->setText(
        tr("%1 %2, %n problem(s)", "", static_cast<int>(file.problems.size())).arg(name, shown));
    row->setToolTip(from_utf8(file.resource.file_path() ? file.resource.file_path()->string()
                                                        : file.resource.to_string()));
}

void ProblemsView::fill(QStandardItem* row, const File& file) const {
    for (const core::Diagnostic& diagnostic : file.problems) {
        auto* child = new QStandardItem;
        child->setData(from_utf8(first_line(diagnostic.message)), NameRole);
        child->setData(from_utf8(origin_of(diagnostic)), DetailRole);
        child->setData(place_of(diagnostic), SuffixRole);
        child->setData(static_cast<int>(diagnostic.severity), SeverityRole);
        // What is read is what is drawn.
        child->setText(QStringList{child->data(NameRole).toString(),
                                   child->data(DetailRole).toString(),
                                   child->data(SuffixRole).toString()}
                           .join(QLatin1Char(' ')));
        child->setToolTip(from_utf8(diagnostic.message));
        row->appendRow(child);
    }
}

void ProblemsView::show_page() {
    pages_->setCurrentWidget(files_.empty() ? static_cast<QWidget*>(message_) : tree_);
    setFocusProxy(files_.empty() ? nullptr : tree_);
}

void ProblemsView::activate(const QModelIndex& index, bool keep_focus) {
    if (!index.isValid()) {
        return;
    }
    if (!index.parent().isValid()) {
        tree_->setExpanded(index, !tree_->isExpanded(index));
        return;
    }
    const File& file = files_[static_cast<std::size_t>(index.parent().row())];
    // Copies: showing the problem can bring new reports that replace the rows.
    const core::Uri resource = file.resource;
    const core::Range range = file.problems[static_cast<std::size_t>(index.row())].range;
    emit problem_activated(resource, range, keep_focus);
}

bool ProblemsView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == tree_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            activate(tree_->currentIndex(), false);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace anvil::ui
