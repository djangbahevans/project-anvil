// VS Code's indentation rules: `onEnter.ts`, `enterAction.ts`, `autoIndent.ts`,
// `indentationLineProcessor.ts`, `electricCharacter.ts` and the parts of
// `cursorTypeEditOperations.ts` that decide an indentation.

#include "anvil/core/indent_rules.hpp"

#include "anvil/core/auto_closing.hpp"
#include "anvil/core/visible_column.hpp"

#define PCRE2_CODE_UNIT_WIDTH 8
#include <algorithm>
#include <pcre2.h>

namespace anvil::core {
namespace {

// In a JavaScript character class, a `-` beside a class escape such as `\w` stands for itself,
// which PCRE2 refuses as a range.
std::string for_pcre(std::string_view pattern) {
    constexpr std::string_view class_escapes = "dDwWsS";
    std::string result;
    bool in_class = false;
    bool after_escape = false;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (c == '\\' && i + 1 < pattern.size()) {
            result += pattern.substr(i, 2);
            ++i;
            after_escape = class_escapes.find(pattern[i]) != std::string_view::npos;
            continue;
        }
        const bool before_escape = i + 2 < pattern.size() && pattern[i + 1] == '\\' &&
                                   class_escapes.find(pattern[i + 2]) != std::string_view::npos;
        if (in_class && c == '-' && (after_escape || before_escape)) {
            result += '\\';
        }
        if (c == '[' && !in_class) {
            in_class = true;
        } else if (c == ']') {
            in_class = false;
        }
        result += c;
        after_escape = false;
    }
    return result;
}

// A compiled JavaScript regular expression, as far as the ones of language configurations go.
class Expression {
public:
    static std::optional<Expression> compile(const RegExpSource& source) {
        std::uint32_t options = PCRE2_UTF | PCRE2_DOLLAR_ENDONLY;
        if (source.flags.find('i') != std::string::npos) {
            options |= PCRE2_CASELESS;
        }
        const std::string pattern = for_pcre(source.pattern);
        int error = 0;
        PCRE2_SIZE offset = 0;
        pcre2_code* code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()),
                                         pattern.size(), options, &error, &offset, nullptr);
        if (!code) {
            return std::nullopt;
        }
        return Expression(code);
    }

    // Whether it matches anywhere in `text`. A match that would take too long is none.
    bool matches(std::string_view text) const {
        const std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> data(
            pcre2_match_data_create_from_pattern(code_.get(), nullptr), pcre2_match_data_free);
        const std::unique_ptr<pcre2_match_context, decltype(&pcre2_match_context_free)> context(
            pcre2_match_context_create(nullptr), pcre2_match_context_free);
        pcre2_set_match_limit(context.get(), 1'000'000);
        return pcre2_match(code_.get(), reinterpret_cast<PCRE2_SPTR>(text.data()), text.size(), 0,
                           0, data.get(), context.get()) >= 0;
    }

private:
    explicit Expression(pcre2_code* code) : code_(code, pcre2_code_free) {}

    std::shared_ptr<pcre2_code> code_;
};

struct Rules {
    Expression increase;
    Expression decrease;
    std::optional<Expression> indent_next_line;
    std::optional<Expression> unindented_line;
};

struct EnterRule {
    Expression before_text;
    std::optional<Expression> after_text;
    std::optional<Expression> previous_line_text;
    IndentAction action;
    std::string append_text;
    std::size_t remove_text;
};

constexpr std::string_view blanks = " \t";

std::string_view leading_blanks(std::string_view line) {
    return line.substr(0, std::min(line.find_first_not_of(blanks), line.size()));
}

bool all_space(std::string_view line) {
    return line.find_first_not_of(" \t\v\f\r") == std::string_view::npos;
}

bool is_word_byte(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

std::size_t width_of(std::string_view indentation, Indentation style) {
    return visible_column(indentation, indentation.size(), style.tab_size);
}

std::string indentation_of_width(std::size_t width, Indentation style) {
    return style.insert_spaces ? std::string(width, ' ')
                               : std::string(width / style.tab_size, '\t');
}

// VS Code's `ShiftCommand.shiftIndent` and `unshiftIndent`: the next and the previous tab stop.
std::string shift(std::string_view indentation, Indentation style) {
    const std::size_t width = width_of(indentation, style);
    return indentation_of_width(width + style.tab_size - width % style.tab_size, style);
}

std::string unshift(std::string_view indentation, Indentation style) {
    const std::size_t width = width_of(indentation, style);
    return indentation_of_width(width == 0 ? 0 : (width - 1) / style.tab_size * style.tab_size,
                                style);
}

} // namespace

struct IndentSupport::Compiled {
    // The brackets of the configuration, and those that Enter goes by, which are the usual three
    // when it has none.
    std::vector<CharacterPair> brackets;
    std::vector<CharacterPair> enter_brackets;
    std::optional<Rules> rules;
    std::vector<EnterRule> on_enter;
    // Whether Enter looks at brackets and rules at all.
    bool enters = false;
};

IndentSupport IndentSupport::create(const std::vector<CharacterPair>& brackets,
                                    const LanguageIndentation& indentation,
                                    std::vector<std::string>* problems) {
    const auto compile = [&](const RegExpSource& source) {
        std::optional<Expression> expression = Expression::compile(source);
        if (!expression && problems) {
            problems->push_back("an expression does not compile: " + source.pattern);
        }
        return expression;
    };
    const auto compile_optional = [&](const std::optional<RegExpSource>& source) {
        return source ? compile(*source) : std::optional<Expression>{};
    };

    auto compiled = std::make_shared<Compiled>();
    for (const CharacterPair& pair : brackets) {
        if (!pair.open.empty() && !pair.close.empty()) {
            compiled->brackets.push_back(pair);
        }
    }
    compiled->enter_brackets = compiled->brackets;
    if (brackets.empty()) {
        compiled->enter_brackets = {{"(", ")"}, {"{", "}"}, {"[", "]"}};
    }
    if (indentation.rules) {
        auto increase = compile(indentation.rules->increase);
        auto decrease = compile(indentation.rules->decrease);
        if (increase && decrease) {
            compiled->rules = Rules{std::move(*increase), std::move(*decrease),
                                    compile_optional(indentation.rules->indent_next_line),
                                    compile_optional(indentation.rules->unindented_line)};
        }
    }
    if (indentation.on_enter) {
        for (const OnEnterRule& rule : *indentation.on_enter) {
            if (auto before = compile(rule.before_text)) {
                compiled->on_enter.push_back({std::move(*before), compile_optional(rule.after_text),
                                              compile_optional(rule.previous_line_text),
                                              rule.action, rule.append_text, rule.remove_text});
            }
        }
    }
    compiled->enters = !brackets.empty() || compiled->rules || indentation.on_enter;
    return IndentSupport(std::move(compiled));
}

namespace {

using Compiled = IndentSupport::Compiled;

// The lines of the text as the rules see them: without the brackets that are in strings, comments
// and regular expressions.
class Lines {
public:
    explicit Lines(const IndentContext& context) : context_(context) {}

    // The lines with the text of `line` being `text`.
    Lines(const IndentContext& context, std::size_t line, std::string text)
        : context_(context), replaced_(std::pair{line, std::move(text)}) {}

    std::string raw(std::size_t line) const {
        return replaced_ && replaced_->first == line ? replaced_->second : context_.text.line(line);
    }

    std::string processed(std::size_t line) const {
        if (replaced_ && replaced_->first == line) {
            return replaced_->second;
        }
        const std::string text = context_.text.line(line);
        return processed_part(line, text, 0, text.size());
    }

    // The bytes [from, to) of `text`, which is the line `line`.
    std::string processed_part(std::size_t line, const std::string& text, std::size_t from,
                               std::size_t to) const {
        std::string part = text.substr(from, to - from);
        if (!context_.highlighter || !has_bracket(part)) {
            return part;
        }
        const std::size_t line_start = context_.text.line_start(line);
        const auto byte_of = [&](std::size_t column) {
            return context_.text.offset_at({line, column}) - line_start;
        };
        std::string result;
        std::size_t copied = from;
        for (const HighlightSpan& span : context_.highlighter->spans(line)) {
            if (token_type_of(span.scope) == TokenType::other) {
                continue;
            }
            const std::size_t begin = std::clamp(byte_of(span.begin), copied, to);
            const std::size_t end = std::clamp(byte_of(span.end), begin, to);
            result += text.substr(copied, begin - copied);
            result += without_brackets(text.substr(begin, end - begin));
            copied = end;
        }
        return result + text.substr(copied, to - copied);
    }

private:
    bool has_bracket(std::string_view text) const {
        const auto& brackets = context_.support->compiled().brackets;
        return std::ranges::any_of(brackets, [text](const CharacterPair& pair) {
            return text.find(pair.open) != std::string_view::npos ||
                   text.find(pair.close) != std::string_view::npos;
        });
    }

    std::string without_brackets(std::string text) const {
        std::vector<std::string_view> pieces;
        for (const CharacterPair& pair : context_.support->compiled().brackets) {
            pieces.push_back(pair.open);
            pieces.push_back(pair.close);
        }
        std::string result;
        for (std::size_t at = 0; at < text.size();) {
            const std::string_view rest = std::string_view(text).substr(at);
            const auto found = std::ranges::find_if(pieces, [&](std::string_view piece) {
                if (!rest.starts_with(piece)) {
                    return false;
                }
                // A bracket that is a word, such as `begin`, is one only as a word of its own.
                const bool word =
                    std::ranges::all_of(piece, [](char c) { return is_word_byte(c) || c == ' '; });
                return !word ||
                       ((at == 0 || !is_word_byte(text[at - 1])) &&
                        (rest.size() == piece.size() || !is_word_byte(rest[piece.size()])));
            });
            if (found != pieces.end()) {
                at += found->size();
            } else {
                result += text[at++];
            }
        }
        return result;
    }

    const IndentContext& context_;
    std::optional<std::pair<std::size_t, std::string>> replaced_;
};

struct Place {
    std::size_t line = 0;
    std::size_t column = 0;
};

Place place_of(const Text& text, std::size_t offset) {
    const std::size_t line = text.position_at(offset).line;
    return {line, offset - text.line_start(line)};
}

// The processed texts before the start of a selection and after its end.
struct Around {
    std::string before;
    std::string after;
};

Around around(const Lines& lines, Place start, Place end) {
    const std::string first = lines.raw(start.line);
    const std::string last = lines.raw(end.line);
    return {lines.processed_part(start.line, first, 0, start.column),
            lines.processed_part(end.line, last, end.column, last.size())};
}

// VS Code's `OnEnterSupport`.
struct Action {
    IndentAction indent = IndentAction::none;
    std::string append_text;
    std::size_t remove_text = 0;
};

bool ends_with_opener(std::string_view text, std::string_view open) {
    const std::size_t last = text.find_last_not_of(" \t\v\f\r");
    text = text.substr(0, last == std::string_view::npos ? 0 : last + 1);
    return text.ends_with(open) && (!is_word_byte(open.front()) || text.size() == open.size() ||
                                    !is_word_byte(text[text.size() - open.size() - 1]));
}

bool starts_with_closer(std::string_view text, std::string_view close) {
    const std::size_t first = text.find_first_not_of(" \t\v\f\r");
    text = text.substr(std::min(first, text.size()));
    return text.starts_with(close) && (!is_word_byte(close.back()) || text.size() == close.size() ||
                                       !is_word_byte(text[close.size()]));
}

std::optional<Action> on_enter(const IndentContext& context, std::string_view previous,
                               std::string_view before, std::string_view after) {
    const Compiled& compiled = context.support->compiled();
    if (!compiled.enters) {
        return std::nullopt;
    }
    if (context.level >= AutoIndent::advanced) {
        for (const EnterRule& rule : compiled.on_enter) {
            if (rule.before_text.matches(before) &&
                (!rule.after_text || rule.after_text->matches(after)) &&
                (!rule.previous_line_text || rule.previous_line_text->matches(previous))) {
                return Action{rule.action, rule.append_text, rule.remove_text};
            }
        }
    }
    if (context.level < AutoIndent::brackets || before.empty()) {
        return std::nullopt;
    }
    for (const CharacterPair& pair : compiled.enter_brackets) {
        if (!after.empty() && ends_with_opener(before, pair.open) &&
            starts_with_closer(after, pair.close)) {
            return Action{IndentAction::indent_outdent, {}, 0};
        }
    }
    for (const CharacterPair& pair : compiled.enter_brackets) {
        if (ends_with_opener(before, pair.open)) {
            return Action{IndentAction::indent, {}, 0};
        }
    }
    return std::nullopt;
}

// VS Code's `getEnterAction`.
struct CompleteAction {
    IndentAction indent = IndentAction::none;
    std::string append_text;
    std::size_t remove_text = 0;
    std::string indentation;
};

std::optional<CompleteAction> enter_action(const IndentContext& context, Place start, Place end) {
    if (!context.support) {
        return std::nullopt;
    }
    const Lines lines(context);
    const std::string previous = start.line > 0 ? lines.processed(start.line - 1) : std::string();
    const Around texts = around(lines, start, end);
    std::optional<Action> action = on_enter(context, previous, texts.before, texts.after);
    if (!action) {
        return std::nullopt;
    }
    std::string append = std::move(action->append_text);
    if (append.empty()) {
        if (action->indent == IndentAction::indent ||
            action->indent == IndentAction::indent_outdent) {
            append = "\t";
        }
    } else if (action->indent == IndentAction::indent) {
        append = "\t" + append;
    }
    const std::string line = lines.raw(start.line);
    std::string indentation(leading_blanks(line).substr(0, start.column));
    indentation.resize(indentation.size() - std::min(indentation.size(), action->remove_text));
    return CompleteAction{action->indent, std::move(append), action->remove_text,
                          std::move(indentation)};
}

// What the lines above say about the indentation of a line.
struct Inherited {
    std::string indentation;
    // Whether that is one level less than the line's.
    bool indent = false;
    // The line that said so.
    std::optional<std::size_t> line;
};

// VS Code's `getInheritIndentForLine`; `line` can be the number of lines, for a line to come.
std::optional<Inherited> inherited_indent(const IndentContext& context, const Lines& lines,
                                          std::size_t line, bool honor_intentional) {
    if (context.level < AutoIndent::full || !context.support ||
        !context.support->compiled().rules) {
        return std::nullopt;
    }
    const Rules& rules = *context.support->compiled().rules;
    const auto increases = [&](std::size_t at) {
        return rules.increase.matches(lines.processed(at));
    };
    const auto decreases = [&](std::size_t at) {
        return rules.decrease.matches(lines.processed(at));
    };
    const auto indents_next = [&](std::size_t at) {
        return rules.indent_next_line && rules.indent_next_line->matches(lines.processed(at));
    };
    const auto ignored = [&](std::size_t at) {
        return rules.unindented_line && rules.unindented_line->matches(lines.processed(at));
    };
    const auto indentation_of = [&](std::size_t at) {
        const std::string text = lines.raw(at);
        return std::string(leading_blanks(text));
    };
    const auto result = [&](std::size_t at, bool indent) {
        return Inherited{indentation_of(at), indent, at};
    };

    // The first line with text gets none.
    std::size_t above = line;
    while (above > 0 && lines.raw(above - 1).empty()) {
        --above;
    }
    if (above == 0) {
        return Inherited{};
    }
    std::optional<std::size_t> preceding;
    for (std::size_t at = line; at > 0;) {
        --at;
        const std::string text = lines.raw(at);
        if (!ignored(at) && !all_space(text)) {
            preceding = at;
            break;
        }
    }
    if (!preceding) {
        return std::nullopt;
    }
    const std::size_t from = *preceding;
    if (increases(from) || indents_next(from)) {
        return result(from, true);
    }
    if (decreases(from) || from == 0) {
        return result(from, false);
    }
    // After the one line that a line without braces indents, the indentation goes back.
    const std::string before = lines.raw(from - 1);
    if (!rules.increase.matches(before) && !rules.decrease.matches(before) &&
        rules.indent_next_line && rules.indent_next_line->matches(before)) {
        std::size_t first = from - 1;
        while (first > 0 && indents_next(first - 1)) {
            --first;
        }
        return result(first, false);
    }
    if (honor_intentional) {
        return result(from, false);
    }
    for (std::size_t at = from + 1; at > 0;) {
        --at;
        if (increases(at)) {
            return result(at, true);
        }
        if (indents_next(at)) {
            return result(0, false);
        }
        if (decreases(at)) {
            return result(at, false);
        }
    }
    return result(0, false);
}

// VS Code's `getIndentForEnter`: the indentation of the line that Enter makes.
std::optional<std::string> indent_after_enter(const IndentContext& context, Place start,
                                              Place end) {
    if (context.level < AutoIndent::full || !context.support ||
        !context.support->compiled().rules) {
        return std::nullopt;
    }
    const Around texts = around(Lines(context), start, end);
    const Lines lines(context, start.line, texts.before);
    const std::optional<Inherited> inherited =
        inherited_indent(context, lines, start.line + 1, true);
    if (!inherited) {
        return std::string(leading_blanks(texts.before));
    }
    std::string indentation = inherited->indentation;
    if (inherited->indent) {
        indentation = shift(indentation, context.style);
    }
    if (context.support->compiled().rules->decrease.matches(texts.after)) {
        indentation = unshift(indentation, context.style);
    }
    return indentation;
}

bool cheap(const Text& text, std::size_t line) {
    return text.line_end(line) - text.line_start(line) <= max_highlighted_line_units;
}

// The line of the bracket that `closer` pairs with at `position`, parsing the lines from the first
// one as VS Code's bracket pairs do: a closing bracket closes the nearest open one that it can,
// and leaves those inside that one open for good. A closer that ends or starts at the position is
// the one it is at. `content_of` gives the text of a line, or nothing to stop.
template <typename Content>
std::optional<std::size_t>
line_of_opener(const Text& text, const std::vector<CharacterPair>& brackets, Place position,
               std::string_view closer, const Content& content_of) {
    struct Open {
        std::string_view bracket;
        std::size_t line;
    };
    const auto closes = [&brackets](std::string_view open, std::string_view close) {
        return std::ranges::any_of(brackets, [&](const CharacterPair& pair) {
            return pair.open == open && pair.close == close;
        });
    };
    std::vector<Open> open;
    std::optional<std::size_t> ending;
    std::optional<std::size_t> starting;
    const std::size_t end = std::min(position.line, text.line_count() - 1);
    for (std::size_t number = 0; number <= end; ++number) {
        const std::optional<std::string> content = content_of(number);
        if (!content) {
            return std::nullopt;
        }
        for (std::size_t at = 0; at < content->size();) {
            if (number == position.line && at > position.column) {
                break;
            }
            const std::string_view rest = std::string_view(*content).substr(at);
            std::string_view opening;
            std::string_view closing;
            for (const CharacterPair& pair : brackets) {
                if (pair.open.size() > opening.size() && rest.starts_with(pair.open)) {
                    opening = pair.open;
                }
                if (pair.close.size() > closing.size() && rest.starts_with(pair.close)) {
                    closing = pair.close;
                }
            }
            const bool here = number == position.line && at == position.column;
            if (!opening.empty() && opening.size() >= closing.size()) {
                if (here) {
                    break;
                }
                open.push_back({opening, number});
                at += opening.size();
                continue;
            }
            if (closing.empty()) {
                ++at;
                continue;
            }
            at += closing.size();
            const auto found = std::find_if(open.rbegin(), open.rend(), [&](const Open& entry) {
                return closes(entry.bracket, closing);
            });
            if (found == open.rend()) {
                continue;
            }
            if (here) {
                if (closing == closer) {
                    starting = found->line;
                }
                break;
            }
            if (number == position.line && at == position.column && closing == closer) {
                ending = found->line;
            }
            open.erase(std::prev(found.base()), open.end());
        }
    }
    if (ending || starting) {
        return ending ? ending : starting;
    }
    const auto found = std::find_if(open.rbegin(), open.rend(), [&](const Open& entry) {
        return closes(entry.bracket, closer);
    });
    return found == open.rend() ? std::nullopt : std::optional(found->line);
}

} // namespace

std::string normalize_indentation(std::string_view text, Indentation style) {
    const std::string_view indentation = leading_blanks(text);
    std::size_t width = 0;
    for (const char c : indentation) {
        width = c == '\t' ? width + style.tab_size - width % style.tab_size : width + 1;
    }
    std::string result;
    if (!style.insert_spaces) {
        result.assign(width / style.tab_size, '\t');
        width %= style.tab_size;
    }
    result.append(width, ' ');
    result += text.substr(indentation.size());
    return result;
}

EnterEdit enter_edit(const IndentContext& context, const Selection& selection) {
    const Text& text = context.text;
    const Place start = place_of(text, selection.start());
    const Place end = place_of(text, selection.end());
    EnterEdit edit{selection.start(), selection.end(), "\n", 1};
    if (context.level == AutoIndent::none) {
        return edit;
    }
    const auto type = [&](std::string_view indentation) {
        edit.text = "\n" + normalize_indentation(indentation, context.style);
        edit.caret = edit.text.size();
        return edit;
    };
    const std::string line = text.line(start.line);
    const std::string kept(leading_blanks(line).substr(0, start.column));
    if (context.level == AutoIndent::keep || !cheap(text, start.line)) {
        return type(kept);
    }
    if (const auto action = enter_action(context, start, end)) {
        switch (action->indent) {
        case IndentAction::none:
        case IndentAction::indent:
            return type(action->indentation + action->append_text);
        case IndentAction::indent_outdent: {
            const std::string normal = normalize_indentation(action->indentation, context.style);
            const std::string increased =
                normalize_indentation(action->indentation + action->append_text, context.style);
            edit.text = "\n" + increased + "\n" + normal;
            edit.caret = 1 + increased.size();
            return edit;
        }
        case IndentAction::outdent:
            return type(unshift(action->indentation, context.style) + action->append_text);
        }
    }
    const std::optional<std::string> after = indent_after_enter(context, start, end);
    if (!after) {
        return type(kept);
    }
    // The white space after the caret gives way to the indentation of the new line, and a caret
    // that was in it keeps its column, as far as the new indentation goes.
    const std::string last = text.line(end.line);
    const std::size_t first = last.find_first_not_of(blanks);
    const std::size_t line_start = text.line_start(end.line);
    edit.end = first != std::string::npos ? std::max(edit.end, line_start + first)
                                          : text.line_end(end.line);
    const std::string indentation = normalize_indentation(*after, context.style);
    edit.text = "\n" + indentation;
    edit.caret = edit.text.size();
    if (first != std::string::npos && end.column <= first) {
        std::size_t column = visible_column(last, end.column, context.style.tab_size);
        if (!context.style.insert_spaces) {
            column = (column + context.style.tab_size - 1) / context.style.tab_size;
        }
        edit.caret = 1 + std::min(column, indentation.size());
    }
    return edit;
}

std::optional<std::string> indentation_for_typed(const IndentContext& context,
                                                 const Selection& selection,
                                                 std::string_view character,
                                                 const PairRules& pairs) {
    if (context.level < AutoIndent::full || !context.support ||
        !context.support->compiled().rules) {
        return std::nullopt;
    }
    const Rules& rules = *context.support->compiled().rules;
    const Place start = place_of(context.text, selection.start());
    const Place end = place_of(context.text, selection.end());
    if (!cheap(context.text, end.line)) {
        return std::nullopt;
    }
    const Lines lines(context);
    const Around texts = around(lines, start, end);
    const std::string joined = texts.before + texts.after;
    const std::string with = texts.before + std::string(character) + texts.after;

    std::optional<std::string> indentation;
    // A line that the rules outdent already is left as it was put.
    if (!rules.decrease.matches(joined) && rules.decrease.matches(with)) {
        const auto inherited = inherited_indent(context, lines, start.line, false);
        if (!inherited) {
            return std::nullopt;
        }
        indentation = inherited->indent ? inherited->indentation
                                        : unshift(inherited->indentation, context.style);
    } else if (selection.empty() && start.line > 0 && rules.indent_next_line &&
               rules.indent_next_line->matches(lines.raw(start.line - 1)) &&
               rules.increase.matches(with)) {
        // The opening bracket on the line that a line without braces indents goes back.
        const auto inherited = inherited_indent(context, lines, start.line, false);
        const std::string line = lines.raw(start.line);
        const bool opens = std::ranges::any_of(pairs.closing, [&](const AutoClosingPair& pair) {
            return pair.open.ends_with(character);
        });
        if (inherited && opens && all_space(joined) &&
            shift(inherited->indentation, context.style) == leading_blanks(line)) {
            indentation = inherited->indentation;
        }
    }
    if (!indentation) {
        return std::nullopt;
    }
    const std::string line = lines.raw(start.line);
    const std::string_view current = leading_blanks(line).substr(0, start.column);
    if (*indentation == normalize_indentation(current, context.style)) {
        return std::nullopt;
    }
    return normalize_indentation(*indentation, context.style);
}

std::optional<std::size_t> matching_line_of_closer(const IndentContext& context, std::size_t caret,
                                                   std::string_view character) {
    if (!context.support) {
        return std::nullopt;
    }
    const std::vector<CharacterPair>& brackets = context.support->compiled().brackets;
    const Place place = place_of(context.text, caret);
    if (!cheap(context.text, place.line) ||
        std::ranges::none_of(
            brackets, [&](const CharacterPair& pair) { return pair.close.ends_with(character); })) {
        return std::nullopt;
    }
    const Lines lines(context);
    const std::string line = context.text.line(place.line);
    const std::string typed = line.substr(0, place.column) + std::string(character);

    // The last bracket of the typed text, which is to be a closing one with nothing but blanks
    // before it.
    std::size_t last_at = std::string::npos;
    std::string_view closer;
    for (std::size_t at = 0; at < typed.size();) {
        const std::string_view rest = std::string_view(typed).substr(at);
        std::size_t length = 0;
        std::string_view closing;
        for (const CharacterPair& pair : brackets) {
            if (rest.starts_with(pair.open)) {
                length = std::max(length, pair.open.size());
            }
            if (rest.starts_with(pair.close) && pair.close.size() > closing.size()) {
                closing = pair.close;
            }
        }
        if (length == 0 && closing.empty()) {
            ++at;
            continue;
        }
        last_at = at;
        closer = closing.size() > length ? closing : std::string_view{};
        at += std::max(length, closing.size());
    }
    if (closer.empty() || typed.find_first_not_of(" \t\v\f\r") != last_at) {
        return std::nullopt;
    }
    // Where VS Code looks for the other bracket from: the last place that the closer is in the
    // line with the character after it.
    const std::size_t position =
        std::min((line + std::string(character)).rfind(closer), line.size());
    if (context.highlighter &&
        token_type_before(*context.highlighter, context.text,
                          std::min(caret + 1, context.text.line_end(place.line))) !=
            TokenType::other) {
        return std::nullopt;
    }

    const Text& text = context.text;
    if (text.size() > max_highlighted_bytes) {
        return std::nullopt;
    }
    const std::optional<std::size_t> found =
        line_of_opener(text, brackets, {place.line, position}, closer,
                       [&](std::size_t number) { return std::optional(text.line(number)); });
    if (context.highlighter && found) {
        // As for the balance of brackets, the highlighter is asked about a limited number of
        // lines; past it the plain text answers.
        std::size_t asked = 0;
        bool gave_up = false;
        const Place from{place.line, lines.processed_part(place.line, line, 0, position).size()};
        const auto filtered = line_of_opener(text, brackets, from, closer,
                                             [&](std::size_t number) -> std::optional<std::string> {
                                                 gave_up = gave_up || ++asked > max_balance_lines;
                                                 if (gave_up) {
                                                     return std::nullopt;
                                                 }
                                                 return lines.processed(number);
                                             });
        if (!gave_up) {
            return filtered == place.line ? std::nullopt : filtered;
        }
    }
    return found == place.line ? std::nullopt : found;
}

std::string blank_line_indentation(const IndentContext& context, std::size_t line) {
    std::string indentation;
    if (cheap(context.text, line)) {
        if (const auto inherited = inherited_indent(context, Lines(context), line, false)) {
            indentation = inherited->indent ? shift(inherited->indentation, context.style)
                                            : inherited->indentation;
        } else {
            std::size_t above = line;
            while (above > 0 && context.text.line(above - 1).find_first_not_of(" \t\v\f\r") ==
                                    std::string::npos) {
                --above;
            }
            if (above > 0) {
                const std::size_t end = context.text.line(above - 1).size();
                if (const auto action = enter_action(context, {above - 1, end}, {above - 1, end})) {
                    indentation = action->indentation + action->append_text;
                }
            }
        }
    }
    return normalize_indentation(indentation.empty() ? "\t" : indentation, context.style);
}

std::optional<EnterAppend> enter_append(const IndentContext& context, std::size_t line) {
    if (!cheap(context.text, line)) {
        return std::nullopt;
    }
    const std::size_t end = context.text.line(line).size();
    if (const auto action = enter_action(context, {line, end}, {line, end})) {
        return EnterAppend{action->append_text, action->remove_text};
    }
    return std::nullopt;
}

} // namespace anvil::core
