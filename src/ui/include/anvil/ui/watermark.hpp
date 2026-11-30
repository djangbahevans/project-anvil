#pragma once

#include "anvil/ui/workbench_colors.hpp"
#include "anvil/ui/zoom.hpp"

#include <QRect>
#include <QString>
#include <QWidget>
#include <string>
#include <vector>

class QPushButton;

namespace anvil::ui {

// A command that an empty editor area offers.
struct WatermarkEntry {
    std::string command;
    QString title;
    // The name of its Codicon.
    std::string icon;
    // The keys of each step of the command's key binding, and what joins the keys of a step: `+`,
    // or nothing on macOS.
    std::vector<std::vector<QString>> keys;
    QString key_separator;

    // The binding as one text, such as `Ctrl+K Ctrl+O`.
    QString shortcut() const;

    friend bool operator==(const WatermarkEntry&, const WatermarkEntry&) = default;
};

// The list of commands in the middle of an empty editor area, as VS Code's watermark without its
// logo: a row for each command with its icon, its title and its keys as keycaps. A row is a button
// that the pointer clicks and that Tab reaches. The sizes are those of VS Code's style sheet.
class Watermark : public QWidget {
    Q_OBJECT

public:
    Watermark(const WorkbenchColors& colors, QWidget* parent);

    // The zoom that the sizes are read through, which must outlive the watermark.
    void set_zoom(const Zoom* zoom);
    void set_entries(const std::vector<WatermarkEntry>& entries);
    // Puts the list in the middle of `area` of the parent and shows it, or hides it when it is not
    // wanted, has no entry, or the area is no taller than VS Code's limit for it.
    void place(const QRect& area, bool wanted);

signals:
    void activated(const QString& command);

private:
    class Row;

    void relayout();

    const WorkbenchColors& colors_;
    const Zoom* zoom_ = nullptr;
    std::vector<WatermarkEntry> entries_;
    std::vector<Row*> rows_;
    QRect area_;
    bool wanted_ = false;
};

} // namespace anvil::ui
