#include "anvil/core/markdown.hpp"

#include "anvil/core/links.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <utility>

namespace anvil::core {
namespace {

using Inline = MarkdownInline;
using Block = MarkdownBlock;
using Inlines = std::vector<Inline>;
using Lines = std::vector<std::string>;

constexpr int max_depth = 16;
constexpr std::size_t tab_width = 4;

bool is_punctuation(char c) {
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') ||
           (c >= '{' && c <= '~');
}

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

bool is_alphanumeric(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

void append_utf8(std::string& out, char32_t code) {
    if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
        code = 0xFFFD;
    }
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

// The character that `&...;` at the start of `s` stands for, and the length of the reference.
std::optional<std::pair<std::string, std::size_t>> entity_at(std::string_view s) {
    const std::size_t semicolon = s.find(';');
    if (s.empty() || s[0] != '&' || semicolon == std::string_view::npos || semicolon > 10 ||
        semicolon < 2) {
        return std::nullopt;
    }
    const std::string_view name = s.substr(1, semicolon - 1);
    std::string text;
    if (name == "amp") {
        text = "&";
    } else if (name == "lt") {
        text = "<";
    } else if (name == "gt") {
        text = ">";
    } else if (name == "quot") {
        text = "\"";
    } else if (name == "apos") {
        text = "'";
    } else if (name == "nbsp") {
        append_utf8(text, 0xA0);
    } else if (name[0] == '#' && name.size() > 1) {
        const bool hex = name[1] == 'x' || name[1] == 'X';
        const std::string_view digits = name.substr(hex ? 2 : 1);
        if (digits.empty() || digits.size() > 7) {
            return std::nullopt;
        }
        char32_t code = 0;
        for (const char digit : digits) {
            int value = 0;
            if (digit >= '0' && digit <= '9') {
                value = digit - '0';
            } else if (hex && digit >= 'a' && digit <= 'f') {
                value = digit - 'a' + 10;
            } else if (hex && digit >= 'A' && digit <= 'F') {
                value = digit - 'A' + 10;
            } else {
                return std::nullopt;
            }
            code = code * (hex ? 16 : 10) + static_cast<char32_t>(value);
        }
        append_utf8(text, code);
    } else {
        return std::nullopt;
    }
    return std::pair{std::move(text), semicolon + 1};
}

// What a delimiter run of `*`, `_` or `~` is, and what is left of it.
struct Token {
    Inline node = {};
    bool delimiter = false;
    char mark = 0;
    std::size_t original = 0;
    std::size_t count = 0;
    bool can_open = false;
    bool can_close = false;
    // The spans that the run opens, from the outermost, and closes, from the innermost.
    std::vector<Inline::Kind> starts = {};
    std::vector<Inline::Kind> ends = {};
};

class InlineParser {
public:
    InlineParser(std::string_view text, bool links_allowed)
        : s_(text), links_allowed_(links_allowed) {}

    Inlines run() {
        while (pos_ < s_.size()) {
            step();
        }
        flush();
        match_delimiters();
        return build();
    }

private:
    void step() {
        const char c = s_[pos_];
        switch (c) {
        case '\\':
            escape();
            return;
        case '`':
            code_span();
            return;
        case '*':
        case '_':
        case '~':
            delimiter_run();
            return;
        case '[':
            if (links_allowed_ && link(false)) {
                return;
            }
            break;
        case '!':
            if (links_allowed_ && pos_ + 1 < s_.size() && s_[pos_ + 1] == '[' && link(true)) {
                return;
            }
            break;
        case '<':
            if (autolink()) {
                return;
            }
            break;
        case '&':
            if (const auto entity = entity_at(s_.substr(pos_))) {
                text_ += entity->first;
                pos_ += entity->second;
                return;
            }
            break;
        case '\n':
            line_break();
            return;
        case 'h':
            if (links_allowed_ && bare_link()) {
                return;
            }
            break;
        default:
            break;
        }
        text_.push_back(c);
        ++pos_;
    }

    void flush() {
        if (!text_.empty()) {
            tokens_.push_back({.node = {.kind = Inline::Kind::text, .text = std::move(text_)}});
            text_.clear();
        }
    }

    void push(Inline node) {
        flush();
        tokens_.push_back({.node = std::move(node)});
    }

    void escape() {
        if (pos_ + 1 < s_.size() && s_[pos_ + 1] == '\n') {
            push({.kind = Inline::Kind::line_break});
            pos_ += 2;
            skip_spaces();
        } else if (pos_ + 1 < s_.size() && is_punctuation(s_[pos_ + 1])) {
            text_.push_back(s_[pos_ + 1]);
            pos_ += 2;
        } else {
            text_.push_back('\\');
            ++pos_;
        }
    }

    void skip_spaces() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t')) {
            ++pos_;
        }
    }

    void line_break() {
        std::size_t spaces = 0;
        while (spaces < text_.size() && text_[text_.size() - 1 - spaces] == ' ') {
            ++spaces;
        }
        text_.resize(text_.size() - spaces);
        push({.kind = spaces >= 2 ? Inline::Kind::line_break : Inline::Kind::soft_break});
        ++pos_;
        skip_spaces();
    }

    // The end of the run of backticks that starts at `from`.
    std::size_t run_end(std::size_t from) const {
        std::size_t end = from;
        while (end < s_.size() && s_[end] == '`') {
            ++end;
        }
        return end;
    }

    // Where the closing run of `length` backticks starts, searching from `from`.
    std::optional<std::size_t> closing_ticks(std::size_t from, std::size_t length) const {
        std::size_t at = from;
        while (at < s_.size()) {
            at = s_.find('`', at);
            if (at == std::string_view::npos) {
                return std::nullopt;
            }
            const std::size_t end = run_end(at);
            if (end - at == length) {
                return at;
            }
            at = end;
        }
        return std::nullopt;
    }

    void code_span() {
        const std::size_t open_end = run_end(pos_);
        const std::size_t length = open_end - pos_;
        const auto close = closing_ticks(open_end, length);
        if (!close) {
            text_.append(length, '`');
            pos_ = open_end;
            return;
        }
        std::string code(s_.substr(open_end, *close - open_end));
        std::ranges::replace(code, '\n', ' ');
        const bool blank = std::ranges::all_of(code, [](char c) { return c == ' '; });
        if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ' && !blank) {
            code = code.substr(1, code.size() - 2);
        }
        push({.kind = Inline::Kind::code, .text = std::move(code)});
        pos_ = *close + length;
    }

    void delimiter_run() {
        const char mark = s_[pos_];
        std::size_t end = pos_;
        while (end < s_.size() && s_[end] == mark) {
            ++end;
        }
        const std::size_t count = end - pos_;
        if (mark == '~' && count != 2) {
            text_.append(count, mark);
            pos_ = end;
            return;
        }
        const char before = pos_ > 0 ? s_[pos_ - 1] : ' ';
        const char after = end < s_.size() ? s_[end] : ' ';
        const bool before_space = is_space(before);
        const bool after_space = is_space(after);
        const bool before_punctuation = is_punctuation(before);
        const bool after_punctuation = is_punctuation(after);
        const bool left =
            !after_space && (!after_punctuation || before_space || before_punctuation);
        const bool right =
            !before_space && (!before_punctuation || after_space || after_punctuation);
        Token token;
        token.delimiter = true;
        token.mark = mark;
        token.original = count;
        token.count = count;
        if (mark == '_') {
            token.can_open = left && (!right || before_punctuation);
            token.can_close = right && (!left || after_punctuation);
        } else {
            token.can_open = left;
            token.can_close = right;
        }
        flush();
        tokens_.push_back(std::move(token));
        pos_ = end;
    }

    // The matching `]` of the `[` at `open`, skipping what the brackets of code and escapes hide.
    std::optional<std::size_t> closing_bracket(std::size_t open) const {
        int depth = 0;
        for (std::size_t at = open; at < s_.size(); ++at) {
            const char c = s_[at];
            if (c == '\\') {
                ++at;
            } else if (c == '`') {
                const std::size_t end = run_end(at);
                if (const auto close = closing_ticks(end, end - at)) {
                    at = *close + (end - at) - 1;
                } else {
                    at = end - 1;
                }
            } else if (c == '[') {
                ++depth;
            } else if (c == ']' && --depth == 0) {
                return at;
            }
        }
        return std::nullopt;
    }

    static std::string unescaped(std::string_view text) {
        std::string result;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\\' && i + 1 < text.size() && is_punctuation(text[i + 1])) {
                ++i;
            } else if (text[i] == '&') {
                if (const auto entity = entity_at(text.substr(i))) {
                    result += entity->first;
                    i += entity->second - 1;
                    continue;
                }
            }
            result.push_back(text[i]);
        }
        return result;
    }

    // Reads `(destination "title")` that starts at `open`, and gives the destination and the end.
    std::optional<std::pair<std::string, std::size_t>> destination(std::size_t open) const {
        std::size_t at = open + 1;
        const auto skip = [&] {
            while (at < s_.size() && is_space(s_[at])) {
                ++at;
            }
        };
        skip();
        std::string address;
        if (at < s_.size() && s_[at] == '<') {
            const std::size_t begin = at + 1;
            at = begin;
            while (at < s_.size() && s_[at] != '>' && s_[at] != '\n' && s_[at] != '<') {
                at += s_[at] == '\\' ? 2 : 1;
            }
            if (at >= s_.size() || s_[at] != '>') {
                return std::nullopt;
            }
            address = unescaped(s_.substr(begin, at - begin));
            ++at;
        } else {
            const std::size_t begin = at;
            int depth = 0;
            while (at < s_.size() && !is_space(s_[at])) {
                if (s_[at] == '\\' && at + 1 < s_.size() && is_punctuation(s_[at + 1])) {
                    at += 2;
                    continue;
                }
                if (s_[at] == '(') {
                    ++depth;
                } else if (s_[at] == ')' && depth-- == 0) {
                    break;
                }
                ++at;
            }
            if (depth > 0) {
                return std::nullopt;
            }
            address = unescaped(s_.substr(begin, at - begin));
        }
        const std::size_t before_title = at;
        skip();
        if (at < s_.size() && at > before_title &&
            (s_[at] == '"' || s_[at] == '\'' || s_[at] == '(')) {
            const char closer = s_[at] == '(' ? ')' : s_[at];
            std::size_t end = at + 1;
            while (end < s_.size() && s_[end] != closer) {
                end += s_[end] == '\\' ? 2 : 1;
            }
            if (end >= s_.size()) {
                return std::nullopt;
            }
            at = end + 1;
            skip();
        }
        if (at >= s_.size() || s_[at] != ')') {
            return std::nullopt;
        }
        return std::pair{std::move(address), at + 1};
    }

    bool link(bool image) {
        const std::size_t open = image ? pos_ + 1 : pos_;
        const auto close = closing_bracket(open);
        if (!close || *close + 1 >= s_.size() || s_[*close + 1] != '(') {
            return false;
        }
        auto target = destination(*close + 1);
        if (!target) {
            return false;
        }
        const std::string_view label = s_.substr(open + 1, *close - open - 1);
        Inlines children = InlineParser(label, false).run();
        if (image) {
            flush();
            for (Inline& child : children) {
                tokens_.push_back({.node = std::move(child)});
            }
        } else {
            push({.kind = Inline::Kind::link,
                  .url = std::move(target->first),
                  .children = std::move(children)});
        }
        pos_ = target->second;
        return true;
    }

    bool autolink() {
        const std::size_t end = s_.find('>', pos_);
        if (end == std::string_view::npos) {
            return false;
        }
        const std::string_view address = s_.substr(pos_ + 1, end - pos_ - 1);
        const std::size_t colon = address.find(':');
        if (colon == std::string_view::npos || colon < 2 || colon > 32 ||
            !std::isalpha(static_cast<unsigned char>(address[0])) ||
            !std::ranges::all_of(
                address.substr(0, colon),
                [](char c) { return is_alphanumeric(c) || c == '+' || c == '.' || c == '-'; }) ||
            std::ranges::any_of(address, [](char c) { return is_space(c) || c == '<'; })) {
            return false;
        }
        if (!links_allowed_) {
            return false;
        }
        push({.kind = Inline::Kind::link,
              .url = std::string(address),
              .children = {{.kind = Inline::Kind::text, .text = std::string(address)}}});
        pos_ = end + 1;
        return true;
    }

    // An address that is written out where no word comes before it.
    bool bare_link() {
        const std::string_view rest = s_.substr(pos_);
        if (!rest.starts_with("http://") && !rest.starts_with("https://")) {
            return false;
        }
        if (pos_ > 0 && (is_alphanumeric(s_[pos_ - 1]) || s_[pos_ - 1] == '_')) {
            return false;
        }
        const std::string line(rest.substr(0, rest.find('\n')));
        const std::vector<core::Link> found = links_in_line(line);
        if (found.empty() || found.front().begin != 0) {
            return false;
        }
        push({.kind = Inline::Kind::link,
              .url = found.front().url,
              .children = {{.kind = Inline::Kind::text, .text = found.front().url}}});
        pos_ += found.front().end;
        return true;
    }

    // Pairs the delimiters that open and close a span, as CommonMark does.
    void match_delimiters() {
        // Where to stop looking back for an opener, by the closer's character, whether it can also
        // open, and its length modulo three.
        std::array<std::size_t, 18> bottoms{};
        const auto bottom_of = [](const Token& closer) -> std::size_t {
            const std::size_t mark = closer.mark == '*' ? 0 : closer.mark == '_' ? 1 : 2;
            return (mark * 2 + (closer.can_open ? 1 : 0)) * 3 + closer.original % 3;
        };
        std::size_t i = 0;
        while (i < tokens_.size()) {
            Token& closer = tokens_[i];
            if (!closer.delimiter || !closer.can_close || closer.count == 0) {
                ++i;
                continue;
            }
            std::size_t& bottom = bottoms[bottom_of(closer)];
            std::optional<std::size_t> found;
            for (std::size_t j = i; j-- > bottom;) {
                const Token& opener = tokens_[j];
                if (!opener.delimiter || !opener.can_open || opener.count == 0 ||
                    opener.mark != closer.mark) {
                    continue;
                }
                if (closer.mark == '~') {
                    if (opener.count != 2 || closer.count != 2) {
                        continue;
                    }
                } else if ((closer.can_open || opener.can_close) &&
                           (opener.original + closer.original) % 3 == 0 &&
                           !(opener.original % 3 == 0 && closer.original % 3 == 0)) {
                    continue;
                }
                found = j;
                break;
            }
            if (!found) {
                bottom = i;
                ++i;
                continue;
            }
            Token& opener = tokens_[*found];
            const std::size_t used =
                closer.mark == '~' || (closer.count >= 2 && opener.count >= 2) ? 2 : 1;
            const Inline::Kind kind = closer.mark == '~' ? Inline::Kind::strikethrough
                                      : used == 2        ? Inline::Kind::strong
                                                         : Inline::Kind::emphasis;
            opener.starts.insert(opener.starts.begin(), kind);
            closer.ends.push_back(kind);
            opener.count -= used;
            closer.count -= used;
            for (std::size_t k = *found + 1; k < i; ++k) {
                tokens_[k].can_open = false;
                tokens_[k].can_close = false;
            }
            if (closer.count == 0) {
                ++i;
            }
        }
    }

    Inlines build() {
        struct Frame {
            Inline::Kind kind;
            Inlines children;
        };
        std::vector<Frame> stack;
        stack.push_back({Inline::Kind::text, {}});
        const auto add = [&](Inline node) {
            Inlines& out = stack.back().children;
            if (node.kind == Inline::Kind::text && !out.empty() &&
                out.back().kind == Inline::Kind::text) {
                out.back().text += node.text;
            } else {
                out.push_back(std::move(node));
            }
        };
        const auto close = [&] {
            Frame frame = std::move(stack.back());
            stack.pop_back();
            add({.kind = frame.kind, .children = std::move(frame.children)});
        };
        for (Token& token : tokens_) {
            if (!token.delimiter) {
                add(std::move(token.node));
                continue;
            }
            for (std::size_t i = 0; i < token.ends.size() && stack.size() > 1; ++i) {
                close();
            }
            if (token.count > 0) {
                add({.kind = Inline::Kind::text, .text = std::string(token.count, token.mark)});
            }
            for (const Inline::Kind kind : token.starts) {
                stack.push_back({kind, {}});
            }
        }
        while (stack.size() > 1) {
            close();
        }
        return std::move(stack.front().children);
    }

    std::string_view s_;
    bool links_allowed_;
    std::size_t pos_ = 0;
    std::string text_;
    std::vector<Token> tokens_;
};

Inlines parse_inlines(std::string_view text) {
    return InlineParser(text, true).run();
}

std::size_t indent_of(const std::string& line) {
    std::size_t spaces = 0;
    while (spaces < line.size() && line[spaces] == ' ') {
        ++spaces;
    }
    return spaces;
}

bool is_blank(const std::string& line) {
    return indent_of(line) == line.size();
}

std::string trimmed(std::string_view text) {
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

bool is_thematic_break(const std::string& line) {
    std::size_t marks = 0;
    char mark = 0;
    for (std::size_t i = indent_of(line); i < line.size(); ++i) {
        if (line[i] == ' ' || line[i] == '\t') {
            continue;
        }
        if (mark == 0 && (line[i] == '-' || line[i] == '*' || line[i] == '_')) {
            mark = line[i];
        }
        if (line[i] != mark) {
            return false;
        }
        ++marks;
    }
    return marks >= 3;
}

struct Fence {
    char mark = 0;
    std::size_t length = 0;
    std::string language;
};

std::optional<Fence> fence_of(const std::string& line) {
    const std::size_t indent = indent_of(line);
    if (indent >= 4 || indent >= line.size() || (line[indent] != '`' && line[indent] != '~')) {
        return std::nullopt;
    }
    const char mark = line[indent];
    std::size_t end = indent;
    while (end < line.size() && line[end] == mark) {
        ++end;
    }
    if (end - indent < 3) {
        return std::nullopt;
    }
    const std::string info = trimmed(std::string_view(line).substr(end));
    if (mark == '`' && info.find('`') != std::string::npos) {
        return std::nullopt;
    }
    return Fence{mark, end - indent, info.substr(0, info.find_first_of(" \t"))};
}

std::optional<std::pair<int, std::string>> atx_heading(const std::string& line) {
    const std::size_t indent = indent_of(line);
    if (indent >= 4) {
        return std::nullopt;
    }
    std::size_t end = indent;
    while (end < line.size() && line[end] == '#') {
        ++end;
    }
    const std::size_t level = end - indent;
    if (level == 0 || level > 6 || (end < line.size() && line[end] != ' ' && line[end] != '\t')) {
        return std::nullopt;
    }
    std::string text = trimmed(std::string_view(line).substr(end));
    std::size_t hashes = text.size();
    while (hashes > 0 && text[hashes - 1] == '#') {
        --hashes;
    }
    if (hashes == 0) {
        text.clear();
    } else if (hashes < text.size() && is_space(text[hashes - 1])) {
        text = trimmed(std::string_view(text).substr(0, hashes));
    }
    return std::pair{static_cast<int>(level), std::move(text)};
}

struct Marker {
    bool ordered = false;
    std::size_t number = 0;
    char delimiter = 0;
    // The column at which the text of the item starts.
    std::size_t content = 0;
    // Whether the text of the item starts on a later line.
    bool empty = false;
};

std::optional<Marker> list_marker(const std::string& line) {
    const std::size_t indent = indent_of(line);
    if (indent >= 4 || indent >= line.size()) {
        return std::nullopt;
    }
    Marker marker;
    std::size_t end = indent;
    if (line[indent] == '-' || line[indent] == '+' || line[indent] == '*') {
        marker.delimiter = line[indent];
        end = indent + 1;
    } else {
        while (end < line.size() && line[end] >= '0' && line[end] <= '9') {
            ++end;
        }
        if (end == indent || end - indent > 9 || end >= line.size() ||
            (line[end] != '.' && line[end] != ')')) {
            return std::nullopt;
        }
        marker.ordered = true;
        marker.number = std::stoull(line.substr(indent, end - indent));
        marker.delimiter = line[end];
        ++end;
    }
    if (end < line.size() && line[end] != ' ') {
        return std::nullopt;
    }
    std::size_t spaces = 0;
    while (end + spaces < line.size() && line[end + spaces] == ' ') {
        ++spaces;
    }
    marker.empty = end + spaces >= line.size();
    marker.content = marker.empty || spaces >= 5 ? end + 1 : end + spaces;
    return marker;
}

// Whether the line ends a paragraph that it follows.
bool interrupts_paragraph(const std::string& line, bool nesting) {
    if (indent_of(line) >= 4) {
        return false;
    }
    if (fence_of(line) || atx_heading(line) || is_thematic_break(line)) {
        return true;
    }
    const std::size_t indent = indent_of(line);
    if (nesting && indent < line.size() && line[indent] == '>') {
        return true;
    }
    if (nesting) {
        const auto marker = list_marker(line);
        return marker && !marker->empty && (!marker->ordered || marker->number == 1);
    }
    return false;
}

// `===` or `---` below a line of text.
int setext_level(const std::string& line) {
    const std::size_t indent = indent_of(line);
    if (indent >= 4 || indent >= line.size() || (line[indent] != '=' && line[indent] != '-')) {
        return 0;
    }
    const char mark = line[indent];
    std::size_t end = indent;
    while (end < line.size() && line[end] == mark) {
        ++end;
    }
    return is_blank(line.substr(end)) ? (mark == '=' ? 1 : 2) : 0;
}

std::string without_indent(const std::string& line, std::size_t spaces) {
    return line.substr(std::min(spaces, indent_of(line)));
}

std::vector<Block> parse_blocks(const Lines& lines, int depth);

Block code_block(std::string text, std::string language) {
    return {
        .kind = Block::Kind::code_block, .text = std::move(text), .language = std::move(language)};
}

std::size_t read_fenced_code(const Lines& lines, std::size_t at, const Fence& fence,
                             std::vector<Block>& blocks) {
    const std::size_t indent = indent_of(lines[at]);
    std::string code;
    std::size_t i = at + 1;
    for (; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        const std::size_t line_indent = indent_of(line);
        std::size_t end = line_indent;
        while (end < line.size() && line[end] == fence.mark) {
            ++end;
        }
        if (line_indent < 4 && end - line_indent >= fence.length && is_blank(line.substr(end))) {
            ++i;
            break;
        }
        code += without_indent(line, indent);
        code.push_back('\n');
    }
    if (!code.empty()) {
        code.pop_back();
    }
    blocks.push_back(code_block(std::move(code), fence.language));
    return i;
}

std::size_t read_indented_code(const Lines& lines, std::size_t at, std::vector<Block>& blocks) {
    std::size_t last = at;
    std::size_t i = at;
    for (; i < lines.size(); ++i) {
        if (indent_of(lines[i]) >= 4) {
            last = i;
        } else if (!is_blank(lines[i])) {
            break;
        }
    }
    std::string code;
    for (std::size_t line = at; line <= last; ++line) {
        code += is_blank(lines[line])
                    ? lines[line].substr(std::min<std::size_t>(4, lines[line].size()))
                    : lines[line].substr(4);
        code.push_back('\n');
    }
    code.pop_back();
    blocks.push_back(code_block(std::move(code), {}));
    return last + 1;
}

std::size_t read_block_quote(const Lines& lines, std::size_t at, int depth,
                             std::vector<Block>& blocks) {
    Lines inner;
    std::size_t i = at;
    for (; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        const std::size_t indent = indent_of(line);
        if (indent < 4 && indent < line.size() && line[indent] == '>') {
            const std::size_t start =
                indent + 1 < line.size() && line[indent + 1] == ' ' ? indent + 2 : indent + 1;
            inner.push_back(line.substr(start));
        } else if (!inner.empty() && !is_blank(inner.back()) && !is_blank(line) &&
                   !interrupts_paragraph(line, true)) {
            inner.push_back(line);
        } else {
            break;
        }
    }
    blocks.push_back(
        {.kind = Block::Kind::block_quote, .children = parse_blocks(inner, depth + 1)});
    return i;
}

std::size_t read_list(const Lines& lines, std::size_t at, int depth, std::vector<Block>& blocks) {
    const Marker first = *list_marker(lines[at]);
    Block list{.kind = Block::Kind::list, .ordered = first.ordered, .start = first.number};
    std::size_t i = at;
    while (i < lines.size()) {
        const auto marker = list_marker(lines[i]);
        if (!marker || marker->ordered != first.ordered || marker->delimiter != first.delimiter ||
            is_thematic_break(lines[i])) {
            break;
        }
        Lines item;
        item.push_back(marker->empty ? std::string() : lines[i].substr(marker->content));
        ++i;
        while (i < lines.size()) {
            const std::string& line = lines[i];
            if (is_blank(line)) {
                std::size_t next = i;
                while (next < lines.size() && is_blank(lines[next])) {
                    ++next;
                }
                if (next >= lines.size() || indent_of(lines[next]) < marker->content ||
                    (item.size() == 1 && item.front().empty())) {
                    break;
                }
                item.insert(item.end(), next - i, std::string());
                i = next;
                continue;
            }
            if (indent_of(line) >= marker->content) {
                item.push_back(line.substr(marker->content));
            } else if (!is_blank(item.back()) && !interrupts_paragraph(line, true) &&
                       !list_marker(line)) {
                item.push_back(line.substr(indent_of(line)));
            } else {
                break;
            }
            ++i;
        }
        list.items.push_back(parse_blocks(item, depth + 1));
        std::size_t next = i;
        while (next < lines.size() && is_blank(lines[next])) {
            ++next;
        }
        if (next < lines.size()) {
            const auto upcoming = list_marker(lines[next]);
            if (upcoming && upcoming->ordered == first.ordered &&
                upcoming->delimiter == first.delimiter && !is_thematic_break(lines[next])) {
                i = next;
            }
        }
    }
    blocks.push_back(std::move(list));
    return i;
}

std::size_t read_paragraph(const Lines& lines, std::size_t at, bool nesting,
                           std::vector<Block>& blocks) {
    std::string text;
    std::size_t i = at;
    for (; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (i > at) {
            if (const int level = setext_level(line)) {
                blocks.push_back({.kind = Block::Kind::heading,
                                  .inlines = parse_inlines(trimmed(text)),
                                  .level = level});
                return i + 1;
            }
            if (is_blank(line) || interrupts_paragraph(line, nesting)) {
                break;
            }
            text.push_back('\n');
        }
        text += line.substr(indent_of(line));
    }
    blocks.push_back({.kind = Block::Kind::paragraph, .inlines = parse_inlines(trimmed(text))});
    return i;
}

std::vector<Block> parse_blocks(const Lines& lines, int depth) {
    const bool nesting = depth < max_depth;
    std::vector<Block> blocks;
    std::size_t i = 0;
    while (i < lines.size()) {
        const std::string& line = lines[i];
        if (is_blank(line)) {
            ++i;
        } else if (indent_of(line) >= 4) {
            i = read_indented_code(lines, i, blocks);
        } else if (const auto fence = fence_of(line)) {
            i = read_fenced_code(lines, i, *fence, blocks);
        } else if (const auto heading = atx_heading(line)) {
            blocks.push_back({.kind = Block::Kind::heading,
                              .inlines = parse_inlines(heading->second),
                              .level = heading->first});
            ++i;
        } else if (is_thematic_break(line)) {
            blocks.push_back({.kind = Block::Kind::rule});
            ++i;
        } else if (nesting && line[indent_of(line)] == '>') {
            i = read_block_quote(lines, i, depth, blocks);
        } else if (nesting && list_marker(line)) {
            i = read_list(lines, i, depth, blocks);
        } else {
            i = read_paragraph(lines, i, nesting, blocks);
        }
    }
    return blocks;
}

// The text up to `markdown_limit` bytes, cut where a character ends, with the line breaks as
// "\n" and the tabs at the start of lines as spaces.
Lines prepare(std::string_view markdown) {
    if (markdown.size() > markdown_limit) {
        std::size_t end = markdown_limit;
        while (end > 0 && (static_cast<unsigned char>(markdown[end]) & 0xC0) == 0x80) {
            --end;
        }
        markdown = markdown.substr(0, end);
    }
    Lines lines;
    std::string line;
    const auto finish = [&] {
        std::string expanded;
        std::size_t at = 0;
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
            if (line[at] == '\t') {
                expanded.append(tab_width - expanded.size() % tab_width, ' ');
            } else {
                expanded.push_back(' ');
            }
            ++at;
        }
        lines.push_back(expanded + line.substr(at));
        line.clear();
    };
    for (std::size_t i = 0; i < markdown.size(); ++i) {
        const char c = markdown[i];
        if (c == '\r') {
            if (i + 1 < markdown.size() && markdown[i + 1] == '\n') {
                ++i;
            }
            finish();
        } else if (c == '\n') {
            finish();
        } else if (c == '\0') {
            line += "\xEF\xBF\xBD";
        } else {
            line.push_back(c);
        }
    }
    finish();
    return lines;
}

} // namespace

std::vector<MarkdownBlock> parse_markdown(std::string_view markdown) {
    return parse_blocks(prepare(markdown), 0);
}

} // namespace anvil::core
