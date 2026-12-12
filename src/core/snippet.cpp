// A port of `SnippetParser` of VS Code (`snippetParser.ts`, MIT). The tree is of shared nodes
// because filling in the mirrors of a tab stop reads the default that earlier filling changed.

#include "anvil/core/snippet.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <utility>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

namespace anvil::core {
namespace {

// Bounds on what VS Code leaves unbounded, far above any snippet that a person writes: how deep
// the constructs nest, and how much the mirrors of the tab stops can multiply.
constexpr std::size_t max_depth = 64;
constexpr std::size_t max_filled = 1 << 20;
constexpr std::uint64_t max_number = 1'000'000'000'000'000;

struct Marker;
using MarkerPtr = std::shared_ptr<Marker>;

struct Marker {
    enum class Kind { snippet, text, placeholder, choice, variable };

    Kind kind = Kind::text;
    // The text, or the name of a variable.
    std::string text = {};
    std::uint64_t index = 0;
    std::vector<std::string> options = {};
    std::vector<MarkerPtr> children = {};
    std::optional<SnippetTransform> transform = {};
    Marker* parent = nullptr;
};

MarkerPtr make_text(std::string text) {
    return std::make_shared<Marker>(Marker{.text = std::move(text)});
}

void append(Marker& parent, const MarkerPtr& child) {
    if (child->kind == Marker::Kind::text && !parent.children.empty() &&
        parent.children.back()->kind == Marker::Kind::text) {
        parent.children.back()->text += child->text;
        return;
    }
    child->parent = &parent;
    parent.children.push_back(child);
}

MarkerPtr clone(const Marker& marker) {
    auto copy = std::make_shared<Marker>(marker);
    copy->parent = nullptr;
    if (copy->transform) {
        // `Transform.clone` keeps these two options only.
        std::string options;
        for (const char option : {'i', 'g'}) {
            if (copy->transform->options.find(option) != std::string::npos) {
                options += option;
            }
        }
        copy->transform->options = options;
    }
    for (MarkerPtr& child : copy->children) {
        child = clone(*child);
        child->parent = copy.get();
    }
    return copy;
}

std::size_t size_of(const Marker& marker) {
    std::size_t size = 1 + marker.text.size();
    for (const std::string& option : marker.options) {
        size += option.size();
    }
    for (const MarkerPtr& child : marker.children) {
        size += size_of(*child);
    }
    return size;
}

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

bool starts_name(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

enum class TokenType {
    dollar,
    colon,
    comma,
    curly_open,
    curly_close,
    backslash,
    slash,
    pipe,
    plus,
    dash,
    question,
    number,
    name,
    other,
    end,
};

struct Token {
    TokenType type = TokenType::end;
    std::size_t pos = 0;
    std::size_t len = 0;
};

std::optional<TokenType> punctuation(char c) {
    switch (c) {
    case '$':
        return TokenType::dollar;
    case ':':
        return TokenType::colon;
    case ',':
        return TokenType::comma;
    case '{':
        return TokenType::curly_open;
    case '}':
        return TokenType::curly_close;
    case '\\':
        return TokenType::backslash;
    case '/':
        return TokenType::slash;
    case '|':
        return TokenType::pipe;
    case '+':
        return TokenType::plus;
    case '-':
        return TokenType::dash;
    case '?':
        return TokenType::question;
    default:
        return std::nullopt;
    }
}

// Whether JavaScript's `new RegExp` takes the pattern and the options, as far as PCRE2 tells.
bool is_regular_expression(const std::string& pattern, const std::string& options) {
    std::set<char> seen;
    for (const char option : options) {
        if (std::string_view("dgimsuvy").find(option) == std::string_view::npos ||
            !seen.insert(option).second) {
            return false;
        }
    }
    if (seen.contains('u') && seen.contains('v')) {
        return false;
    }
    int error = 0;
    PCRE2_SIZE offset = 0;
    pcre2_code* code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()), pattern.size(),
                                     PCRE2_UTF | PCRE2_ALT_BSUX | PCRE2_ALLOW_EMPTY_CLASS |
                                         PCRE2_MATCH_UNSET_BACKREF,
                                     &error, &offset, nullptr);
    pcre2_code_free(code);
    return code != nullptr;
}

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {
        token_ = scan();
    }

    void parse(Marker& snippet) {
        while (parse_into(snippet)) {
        }
    }

private:
    Token scan() {
        if (pos_ >= input_.size()) {
            return {TokenType::end, pos_, 0};
        }
        const std::size_t start = pos_;
        const char c = input_[start];
        TokenType type = TokenType::other;
        if (const auto found = punctuation(c)) {
            ++pos_;
            return {*found, start, 1};
        }
        if (is_digit(c)) {
            type = TokenType::number;
            while (pos_ < input_.size() && is_digit(input_[pos_])) {
                ++pos_;
            }
        } else if (starts_name(c)) {
            type = TokenType::name;
            while (pos_ < input_.size() && (starts_name(input_[pos_]) || is_digit(input_[pos_]))) {
                ++pos_;
            }
        } else {
            while (pos_ < input_.size() && !punctuation(input_[pos_]) && !is_digit(input_[pos_]) &&
                   !starts_name(input_[pos_])) {
                ++pos_;
            }
        }
        return {type, start, pos_ - start};
    }

    std::string_view text_of(const Token& token) const {
        return input_.substr(token.pos, token.len);
    }

    std::optional<std::string_view> take() {
        const std::string_view text = text_of(token_);
        token_ = scan();
        return text;
    }

    std::optional<std::string_view> take(TokenType type) {
        if (token_.type != type) {
            return std::nullopt;
        }
        return take();
    }

    bool accept(TokenType type) {
        return take(type).has_value();
    }

    bool back_to(const Token& token) {
        pos_ = token.pos + token.len;
        token_ = token;
        return false;
    }

    static std::uint64_t number_of(std::string_view digits) {
        std::uint64_t value = 0;
        for (const char digit : digits) {
            value = std::min(value * 10 + static_cast<std::uint64_t>(digit - '0'), max_number);
        }
        return value;
    }

    bool parse_into(Marker& parent) {
        return escaped(parent) || stop_or_variable(parent) || complex_placeholder(parent) ||
               complex_variable(parent) || anything(parent);
    }

    bool escaped(Marker& parent) {
        auto value = take(TokenType::backslash);
        if (!value) {
            return false;
        }
        for (const TokenType type :
             {TokenType::dollar, TokenType::curly_close, TokenType::backslash}) {
            if (const auto next = take(type)) {
                value = next;
                break;
            }
        }
        append(parent, make_text(std::string(*value)));
        return true;
    }

    bool stop_or_variable(Marker& parent) {
        const Token start = token_;
        if (!accept(TokenType::dollar)) {
            return back_to(start);
        }
        if (const auto name = take(TokenType::name)) {
            append(parent, std::make_shared<Marker>(
                               Marker{.kind = Marker::Kind::variable, .text = std::string(*name)}));
            return true;
        }
        if (const auto digits = take(TokenType::number)) {
            append(parent, std::make_shared<Marker>(Marker{.kind = Marker::Kind::placeholder,
                                                           .index = number_of(*digits)}));
            return true;
        }
        return back_to(start);
    }

    // The children of a default up to its `}`. A default that is not closed leaves its start as
    // text before what was read of it.
    bool default_of(Marker& parent, const MarkerPtr& marker, std::string opening) {
        ++depth_;
        while (true) {
            if (accept(TokenType::curly_close)) {
                append(parent, marker);
                break;
            }
            if (!parse_into(*marker)) {
                append(parent, make_text(std::move(opening)));
                for (const MarkerPtr& child : marker->children) {
                    append(parent, child);
                }
                break;
            }
        }
        --depth_;
        return true;
    }

    bool complex_placeholder(Marker& parent) {
        const Token start = token_;
        if (depth_ >= max_depth || !accept(TokenType::dollar) || !accept(TokenType::curly_open)) {
            return back_to(start);
        }
        const auto digits = take(TokenType::number);
        if (!digits) {
            return back_to(start);
        }
        const auto placeholder = std::make_shared<Marker>(
            Marker{.kind = Marker::Kind::placeholder, .index = number_of(*digits)});

        if (accept(TokenType::colon)) {
            return default_of(parent, placeholder, "${" + std::string(*digits) + ":");
        }
        if (placeholder->index > 0 && accept(TokenType::pipe)) {
            const auto choice = std::make_shared<Marker>(Marker{.kind = Marker::Kind::choice});
            while (choice_element(*choice)) {
                if (accept(TokenType::comma)) {
                    continue;
                }
                if (accept(TokenType::pipe) && accept(TokenType::curly_close)) {
                    append(*placeholder, choice);
                    append(parent, placeholder);
                    return true;
                }
                break;
            }
            return back_to(start);
        }
        if (accept(TokenType::slash)) {
            if (transform(*placeholder)) {
                append(parent, placeholder);
                return true;
            }
            return back_to(start);
        }
        if (accept(TokenType::curly_close)) {
            append(parent, placeholder);
            return true;
        }
        return back_to(start);
    }

    bool choice_element(Marker& choice) {
        const Token start = token_;
        std::string value;
        while (token_.type != TokenType::comma && token_.type != TokenType::pipe) {
            std::string_view part;
            if (const auto backslash = take(TokenType::backslash)) {
                part = *backslash;
                for (const TokenType type :
                     {TokenType::comma, TokenType::pipe, TokenType::backslash}) {
                    if (const auto next = take(type)) {
                        part = *next;
                        break;
                    }
                }
            } else {
                part = *take();
            }
            if (part.empty()) {
                return back_to(start);
            }
            value += part;
        }
        if (value.empty()) {
            return back_to(start);
        }
        choice.options.push_back(std::move(value));
        return true;
    }

    bool complex_variable(Marker& parent) {
        const Token start = token_;
        if (depth_ >= max_depth || !accept(TokenType::dollar) || !accept(TokenType::curly_open)) {
            return back_to(start);
        }
        const auto name = take(TokenType::name);
        if (!name) {
            return back_to(start);
        }
        const auto variable = std::make_shared<Marker>(
            Marker{.kind = Marker::Kind::variable, .text = std::string(*name)});

        if (accept(TokenType::colon)) {
            return default_of(parent, variable, "${" + std::string(*name) + ":");
        }
        if (accept(TokenType::slash)) {
            if (transform(*variable)) {
                append(parent, variable);
                return true;
            }
            return back_to(start);
        }
        if (accept(TokenType::curly_close)) {
            append(parent, variable);
            return true;
        }
        return back_to(start);
    }

    bool transform(Marker& marker) {
        SnippetTransform result;
        const auto add_text = [&result](std::string_view text) {
            if (!result.format.empty()) {
                if (auto* last = std::get_if<std::string>(&result.format.back())) {
                    *last += text;
                    return;
                }
            }
            result.format.emplace_back(std::string(text));
        };

        while (!accept(TokenType::slash)) {
            if (const auto backslash = take(TokenType::backslash)) {
                const auto slash = take(TokenType::slash);
                result.pattern += slash ? *slash : *backslash;
                continue;
            }
            if (token_.type == TokenType::end) {
                return false;
            }
            result.pattern += *take();
        }

        while (!accept(TokenType::slash)) {
            if (auto value = take(TokenType::backslash)) {
                for (const TokenType type : {TokenType::backslash, TokenType::slash}) {
                    if (const auto next = take(type)) {
                        value = next;
                        break;
                    }
                }
                add_text(*value);
                continue;
            }
            if (auto format = format_string()) {
                result.format.emplace_back(std::move(*format));
                continue;
            }
            if (token_.type == TokenType::end) {
                return false;
            }
            add_text(*take());
        }

        while (!accept(TokenType::curly_close)) {
            if (token_.type == TokenType::end) {
                return false;
            }
            result.options += *take();
        }

        if (!is_regular_expression(result.pattern, result.options)) {
            return false;
        }
        marker.transform = std::move(result);
        return true;
    }

    // The text up to a token of `type`, in which only `\$`, `\}` and `\\` may be escaped.
    std::optional<std::string> until(TokenType type) {
        const Token start = token_;
        while (token_.type != type) {
            if (token_.type == TokenType::end) {
                return std::nullopt;
            }
            if (token_.type == TokenType::backslash) {
                const Token next = scan();
                if (next.type != TokenType::dollar && next.type != TokenType::curly_close &&
                    next.type != TokenType::backslash) {
                    return std::nullopt;
                }
            }
            token_ = scan();
        }
        const std::string_view raw = input_.substr(start.pos, token_.pos - start.pos);
        std::string value;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() &&
                (raw[i + 1] == '$' || raw[i + 1] == '}' || raw[i + 1] == '\\')) {
                ++i;
            }
            value += raw[i];
        }
        token_ = scan();
        return value;
    }

    std::optional<SnippetFormat> format_string() {
        const Token start = token_;
        const auto fail = [&]() -> std::optional<SnippetFormat> {
            back_to(start);
            return std::nullopt;
        };
        if (!accept(TokenType::dollar)) {
            return std::nullopt;
        }
        const bool complex = accept(TokenType::curly_open);
        const auto digits = take(TokenType::number);
        if (!digits) {
            return fail();
        }
        SnippetFormat format{.group = number_of(*digits)};
        if (!complex || accept(TokenType::curly_close)) {
            return format;
        }
        if (!accept(TokenType::colon)) {
            return fail();
        }

        if (accept(TokenType::slash)) {
            const auto shorthand = take(TokenType::name);
            if (!shorthand || !accept(TokenType::curly_close)) {
                return fail();
            }
            format.shorthand = *shorthand;
            return format;
        }
        const auto filled = [](const std::optional<std::string>& value) {
            return value && !value->empty();
        };
        if (accept(TokenType::plus)) {
            format.if_value = until(TokenType::curly_close);
            return filled(format.if_value) ? std::optional(format) : fail();
        }
        if (accept(TokenType::question)) {
            format.if_value = until(TokenType::colon);
            if (!filled(format.if_value)) {
                return fail();
            }
            format.else_value = until(TokenType::curly_close);
            return filled(format.else_value) ? std::optional(format) : fail();
        }
        accept(TokenType::dash);
        format.else_value = until(TokenType::curly_close);
        return filled(format.else_value) ? std::optional(format) : fail();
    }

    bool anything(Marker& parent) {
        if (token_.type == TokenType::end) {
            return false;
        }
        append(parent, make_text(std::string(*take())));
        return true;
    }

    std::string_view input_;
    std::size_t pos_ = 0;
    std::size_t depth_ = 0;
    Token token_;
};

template <typename Visit> void walk(const Marker& marker, Visit&& visit) {
    for (const MarkerPtr& child : marker.children) {
        visit(child);
        walk(*child, visit);
    }
}

// Gives every place of a tab stop the default that the first place with one has.
class Mirrors {
public:
    void fill(Marker& snippet) {
        std::vector<MarkerPtr> incomplete;
        walk(snippet, [&](const MarkerPtr& marker) {
            if (marker->kind != Marker::Kind::placeholder) {
                return;
            }
            if (marker->index == 0) {
                defaults_.try_emplace(0, std::nullopt);
            } else if (!defaults_.contains(marker->index) && !marker->children.empty()) {
                defaults_.emplace(marker->index, marker->children);
            } else {
                incomplete.push_back(marker);
            }
        });
        for (const MarkerPtr& placeholder : incomplete) {
            fill_in(placeholder);
        }
    }

private:
    void fill_in(const MarkerPtr& placeholder) {
        const auto found = defaults_.find(placeholder->index);
        if (found == defaults_.end() || !found->second || filled_ > max_filled) {
            return;
        }
        const auto filled = std::make_shared<Marker>(Marker{.kind = Marker::Kind::placeholder,
                                                            .index = placeholder->index,
                                                            .transform = placeholder->transform});
        for (const MarkerPtr& original : *found->second) {
            const MarkerPtr child = clone(*original);
            filled_ += size_of(*child);
            append(*filled, child);
            if (child->kind == Marker::Kind::placeholder && defaults_.contains(child->index) &&
                open_.size() < max_depth && open_.insert(child->index).second) {
                fill_in(child);
                open_.erase(child->index);
            }
        }
        replace(placeholder, filled);
    }

    static void replace(const MarkerPtr& child, const MarkerPtr& other) {
        Marker* parent = child->parent;
        const auto at = std::ranges::find(parent->children, child);
        if (at != parent->children.end()) {
            other->parent = parent;
            *at = other;
        }
    }

    // The final tab stop has no default that others take.
    std::map<std::uint64_t, std::optional<std::vector<MarkerPtr>>> defaults_;
    std::set<std::uint64_t> open_;
    std::size_t filled_ = 0;
};

void filter_text(Marker& marker, const SnippetTextFilter& filter, std::string& written) {
    for (const auto& child : marker.children) {
        if (child->kind == Marker::Kind::text) {
            child->text = filter(child->text, written.empty(), written.ends_with('\n'));
            written += child->text;
        } else if (child->kind == Marker::Kind::choice) {
            written += child->options.front();
        } else {
            filter_text(*child, filter, written);
        }
    }
}

void resolve_variables(Marker& marker, const SnippetVariableResolver& resolver,
                       std::optional<std::string>& indentation) {
    for (const auto& child : marker.children) {
        if (child->kind == Marker::Kind::variable) {
            const auto value =
                resolver(child->text, indentation ? std::optional<std::string_view>(*indentation)
                                                  : std::nullopt);
            if (value) {
                child->children.clear();
                append(*child, make_text(*value));
            }
        }
        if (child->kind == Marker::Kind::text) {
            const auto newline = child->text.find_last_of("\r\n");
            const std::string line =
                child->text.substr(newline == std::string::npos ? 0 : newline + 1);
            indentation = line.substr(0, line.find_first_not_of(" \t"));
        }
        resolve_variables(*child, resolver, indentation);
    }
}

void write(const Marker& marker, std::optional<std::size_t> enclosing, SnippetExpansion& result) {
    for (const MarkerPtr& child : marker.children) {
        switch (child->kind) {
        case Marker::Kind::text:
            result.text += child->text;
            break;
        case Marker::Kind::choice:
            result.text += child->options.front();
            break;
        case Marker::Kind::placeholder: {
            const std::size_t position = result.placeholders.size();
            SnippetPlaceholder placeholder{.index = child->index,
                                           .begin = result.text.size(),
                                           .enclosing = enclosing,
                                           .transform = child->transform};
            if (child->children.size() == 1 &&
                child->children.front()->kind == Marker::Kind::choice) {
                placeholder.choices = child->children.front()->options;
            }
            result.placeholders.push_back(std::move(placeholder));
            write(*child, position, result);
            result.placeholders[position].end = result.text.size();
            break;
        }
        case Marker::Kind::variable:
        case Marker::Kind::snippet:
            write(*child, enclosing, result);
            break;
        }
    }
}

} // namespace

SnippetExpansion expand_snippet(std::string_view snippet, const SnippetTextFilter& filter,
                                const SnippetVariableResolver& variables) {
    Marker root{.kind = Marker::Kind::snippet};
    Parser(snippet).parse(root);
    Mirrors().fill(root);

    bool has_placeholder = false;
    bool has_final = false;
    walk(root, [&](const MarkerPtr& marker) {
        if (marker->kind == Marker::Kind::placeholder) {
            has_placeholder = true;
            has_final = has_final || marker->index == 0;
        }
    });
    if (has_placeholder && !has_final) {
        append(root, std::make_shared<Marker>(Marker{.kind = Marker::Kind::placeholder}));
    }
    if (filter) {
        std::string written;
        filter_text(root, filter, written);
    }
    if (variables) {
        std::optional<std::string> indentation;
        resolve_variables(root, variables, indentation);
    }

    SnippetExpansion result;
    write(root, std::nullopt, result);

    return result;
}

std::string escape_snippet(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const char c : text) {
        if (c == '$' || c == '}' || c == '\\') {
            escaped += '\\';
        }
        escaped += c;
    }
    return escaped;
}

} // namespace anvil::core
