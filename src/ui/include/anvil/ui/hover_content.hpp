#pragma once

#include "anvil/core/diagnostics.hpp"
#include "anvil/ui/workbench_colors.hpp"

#include <QFont>
#include <QString>
#include <string>
#include <vector>

namespace anvil::ui {

// What a hover shows for a diagnostic.
struct HoverDiagnostic {
    core::DiagnosticSeverity severity = core::DiagnosticSeverity::error;
    std::string message = {};
    std::string source = {};
    std::string code = {};
    // Where the code leads to, which the code is a link to when the editor opens it.
    std::string code_target = {};
};

// What a hover shows: the diagnostics at the position, and then the Markdown of each part of the
// hovers of the providers.
struct HoverContent {
    std::vector<HoverDiagnostic> diagnostics = {};
    std::vector<std::string> markdown = {};

    bool empty() const {
        return diagnostics.empty() && markdown.empty();
    }
};

// The rich text of a hover as the document of a text browser draws it, in the colors of the theme.
// Each diagnostic and each part of the Markdown is a block of its own, set apart by a rule. A link
// is an anchor only where the editor opens the address (`core::is_openable_link`), and any other
// address, such as a command, is the text of the link; HTML in the Markdown is shown as the text
// that it is.
QString hover_html(const HoverContent& content, const WorkbenchColors& colors,
                   const QFont& code_font);

} // namespace anvil::ui
