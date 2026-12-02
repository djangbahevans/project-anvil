#include "anvil/ui/hover_content.hpp"

#include <QApplication>
#include <gtest/gtest.h>

using namespace anvil;

namespace {

QString html_of(const ui::HoverContent& content) {
    const ui::WorkbenchColors colors{QApplication::palette()};
    return ui::hover_html(content, colors, QFont("monospace"));
}

QString html_of(const std::string& markdown) {
    return html_of(ui::HoverContent{.diagnostics = {}, .markdown = {markdown}});
}

} // namespace

TEST(HoverContent, AWebAddressIsAnAnchorAndAnyOtherAddressIsJustItsText) {
    const QString html =
        html_of("[web](https://example.org/a) [mail](mailto:a@b.c) [command](command:quit) "
                "[file](file:///etc/passwd) [script](javascript:alert(1))");

    EXPECT_TRUE(html.contains("href=\"https://example.org/a\""));
    EXPECT_TRUE(html.contains("href=\"mailto:a@b.c\""));
    EXPECT_FALSE(html.contains("command:quit"));
    EXPECT_FALSE(html.contains("file:///"));
    EXPECT_FALSE(html.contains("javascript"));
    EXPECT_TRUE(html.contains("command"));
}

TEST(HoverContent, TextIsEscapedSoThatHtmlInItStaysText) {
    const QString html = html_of("<img src=x onerror=1> & <b>b</b> `<i>`");

    EXPECT_FALSE(html.contains("<img"));
    EXPECT_FALSE(html.contains("<b>b"));
    EXPECT_TRUE(html.contains("&lt;img src=x onerror=1&gt; &amp; &lt;b&gt;b&lt;/b&gt;"));
    EXPECT_TRUE(html.contains("&lt;i&gt;"));
}

TEST(HoverContent, AnAddressWithAQuoteCannotLeaveItsAttribute) {
    const QString html = html_of("[x](https://example.org/\"onmouseover=\"1)");

    EXPECT_FALSE(html.contains("onmouseover=\"1"));
}

TEST(HoverContent, ADiagnosticShowsItsMessageSourceAndCodeAndTheCodeLinksToItsTarget) {
    ui::HoverContent content;
    content.diagnostics.push_back({.severity = core::DiagnosticSeverity::error,
                                   .message = "bad <thing>\nsecond line",
                                   .source = "lint",
                                   .code = "E1",
                                   .code_target = "https://example.org/E1"});
    content.diagnostics.push_back({.severity = core::DiagnosticSeverity::hint,
                                   .message = "plain",
                                   .source = "",
                                   .code = "H2",
                                   .code_target = "command:run"});

    const QString html = html_of(content);

    EXPECT_TRUE(html.contains("bad &lt;thing&gt;<br>second line"));
    EXPECT_TRUE(html.contains("lint"));
    EXPECT_TRUE(html.contains(">E1</a>"));
    EXPECT_TRUE(html.contains("href=\"https://example.org/E1\""));
    EXPECT_TRUE(html.contains("H2"));
    EXPECT_FALSE(html.contains("command:run"));
}

TEST(HoverContent, EachPartIsSetApartByARule) {
    ui::HoverContent content;
    content.diagnostics.push_back({.message = "d"});
    content.markdown = {"one", "two"};

    const QString html = html_of(content);

    EXPECT_EQ(html.count("<hr>"), 2);
}

TEST(HoverContent, ACodeBlockKeepsItsTextAsItIs) {
    const QString html = html_of("```\nlet  a = 1;\n  if (a < 2) {}\n```");

    EXPECT_TRUE(html.contains("let  a = 1;\n  if (a &lt; 2) {}"));
}
