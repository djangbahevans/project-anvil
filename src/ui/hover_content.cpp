#include "anvil/ui/hover_content.hpp"

#include "anvil/core/links.hpp"
#include "anvil/core/markdown.hpp"

namespace anvil::ui {
namespace {

using core::MarkdownBlock;
using core::MarkdownInline;

QString escaped(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())).toHtmlEscaped();
}

// Text whose line breaks are kept.
QString escaped_lines(std::string_view text) {
    return escaped(text).replace(QLatin1Char('\n'), QStringLiteral("<br>"));
}

class Writer {
public:
    Writer(const WorkbenchColors& colors, const QFont& code_font)
        : code_family_(code_font.family().toHtmlEscaped()),
          link_(colors.color("textLink.foreground").name()),
          code_background_(colors.color("textPreformat.background").name(QColor::HexArgb)),
          code_foreground_(colors.color("textPreformat.foreground").name()),
          block_background_(colors.color("textCodeBlock.background").name(QColor::HexArgb)),
          quote_background_(colors.color("textBlockQuote.background").name(QColor::HexArgb)) {}

    QString blocks(const std::vector<MarkdownBlock>& blocks, bool tight) {
        QString html;
        for (const MarkdownBlock& block : blocks) {
            html += this->block(block, tight);
        }
        return html;
    }

private:
    QString inlines(const std::vector<MarkdownInline>& nodes) {
        QString html;
        for (const MarkdownInline& node : nodes) {
            switch (node.kind) {
            case MarkdownInline::Kind::text:
                html += escaped(node.text);
                break;
            case MarkdownInline::Kind::code:
                html +=
                    QStringLiteral("<code style=\"font-family:'%1'; color:%2; "
                                   "background-color:%3\">%4</code>")
                        .arg(code_family_, code_foreground_, code_background_, escaped(node.text));
                break;
            case MarkdownInline::Kind::emphasis:
                html += QStringLiteral("<i>%1</i>").arg(inlines(node.children));
                break;
            case MarkdownInline::Kind::strong:
                html += QStringLiteral("<b>%1</b>").arg(inlines(node.children));
                break;
            case MarkdownInline::Kind::strikethrough:
                html += QStringLiteral("<s>%1</s>").arg(inlines(node.children));
                break;
            case MarkdownInline::Kind::link:
                if (core::is_openable_link(node.url)) {
                    html += QStringLiteral("<a href=\"%1\" style=\"color:%2\">%3</a>")
                                .arg(escaped(node.url), link_, inlines(node.children));
                } else {
                    html += inlines(node.children);
                }
                break;
            case MarkdownInline::Kind::soft_break:
                html += QLatin1Char(' ');
                break;
            case MarkdownInline::Kind::line_break:
                html += QStringLiteral("<br>");
                break;
            }
        }
        return html;
    }

    QString block(const MarkdownBlock& block, bool tight) {
        switch (block.kind) {
        case MarkdownBlock::Kind::paragraph:
            return tight ? inlines(block.inlines)
                         : QStringLiteral("<p>%1</p>").arg(inlines(block.inlines));
        case MarkdownBlock::Kind::heading:
            return QStringLiteral("<p><b>%1</b></p>").arg(inlines(block.inlines));
        case MarkdownBlock::Kind::code_block:
            return QStringLiteral("<pre style=\"font-family:'%1'; background-color:%2\">%3</pre>")
                .arg(code_family_, block_background_, escaped(block.text));
        case MarkdownBlock::Kind::block_quote:
            return QStringLiteral("<blockquote style=\"background-color:%1\">%2</blockquote>")
                .arg(quote_background_, blocks(block.children, false));
        case MarkdownBlock::Kind::list: {
            QString html = block.ordered ? QStringLiteral("<ol start=\"%1\">").arg(block.start)
                                         : QStringLiteral("<ul>");
            for (const auto& item : block.items) {
                // An item that is one paragraph is the text of the item itself.
                const bool plain =
                    item.size() == 1 && item.front().kind == MarkdownBlock::Kind::paragraph;
                html += QStringLiteral("<li>%1</li>").arg(blocks(item, plain));
            }
            return html + (block.ordered ? QStringLiteral("</ol>") : QStringLiteral("</ul>"));
        }
        case MarkdownBlock::Kind::rule:
            return QStringLiteral("<hr>");
        }
        return {};
    }

    QString code_family_;
    QString link_;
    QString code_background_;
    QString code_foreground_;
    QString block_background_;
    QString quote_background_;
};

QString severity_color(core::DiagnosticSeverity severity, const WorkbenchColors& colors) {
    switch (severity) {
    case core::DiagnosticSeverity::error:
        return colors.color("editorError.foreground").name();
    case core::DiagnosticSeverity::warning:
        return colors.color("editorWarning.foreground").name();
    case core::DiagnosticSeverity::information:
        return colors.color("editorInfo.foreground").name();
    case core::DiagnosticSeverity::hint:
        return colors.color("editorHint.foreground").name();
    }
    return {};
}

QString diagnostic_html(const HoverDiagnostic& diagnostic, const WorkbenchColors& colors) {
    QString html =
        QStringLiteral("<p><span style=\"color:%1\">&#9679;</span> %2")
            .arg(severity_color(diagnostic.severity, colors), escaped_lines(diagnostic.message));
    const QString quiet = colors.color("descriptionForeground").name();
    if (!diagnostic.source.empty() || !diagnostic.code.empty()) {
        html += QStringLiteral("<br><span style=\"color:%1\">%2")
                    .arg(quiet, escaped(diagnostic.source));
        if (!diagnostic.code.empty()) {
            const QString code = escaped(diagnostic.code);
            const QString shown =
                !diagnostic.code_target.empty() && core::is_openable_link(diagnostic.code_target)
                    ? QStringLiteral("<a href=\"%1\" style=\"color:%2\">%3</a>")
                          .arg(escaped(diagnostic.code_target),
                               colors.color("textLink.foreground").name(), code)
                    : code;
            html += QStringLiteral("%1(%2)").arg(
                diagnostic.source.empty() ? QString() : QStringLiteral(" "), shown);
        }
        html += QStringLiteral("</span>");
    }
    return html + QStringLiteral("</p>");
}

} // namespace

QString hover_html(const HoverContent& content, const WorkbenchColors& colors,
                   const QFont& code_font) {
    const QString rule = QStringLiteral("<hr>");
    QStringList parts;
    for (const HoverDiagnostic& diagnostic : content.diagnostics) {
        parts.push_back(diagnostic_html(diagnostic, colors));
    }
    Writer writer(colors, code_font);
    for (const std::string& markdown : content.markdown) {
        parts.push_back(writer.blocks(core::parse_markdown(markdown), false));
    }
    return QStringLiteral("<body>%1</body>").arg(parts.join(rule));
}

} // namespace anvil::ui
