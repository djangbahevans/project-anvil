#include "anvil/core/snippet.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace anvil::core {
namespace {

struct Node {
    enum class Kind { text, tab_stop, variable };

    Kind kind = Kind::text;
    // The text, or the name of a variable.
    std::string text = {};
    int index = 0;
    // What a tab stop or a variable has as its default.
    std::vector<Node> children = {};
};

// Deeper than any snippet is written, and what keeps `${1:${1:...}}` from running away.
constexpr int max_depth = 32;

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

bool starts_name(char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool continues_name(char c) {
    return starts_name(c) || is_digit(c);
}

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    std::vector<Node> parse() {
        return sequence(false, 0);
    }

private:
    bool done() const {
        return pos_ >= input_.size();
    }
    char peek() const {
        return input_[pos_];
    }

    // The nodes up to the end of the input, or in a default up to the `}` that closes it.
    std::vector<Node> sequence(bool in_default, int depth) {
        std::vector<Node> nodes;
        std::string text;
        const auto flush = [&] {
            if (!text.empty()) {
                nodes.push_back({.kind = Node::Kind::text, .text = std::move(text)});
                text.clear();
            }
        };
        while (!done()) {
            const char c = peek();
            if (in_default && c == '}') {
                break;
            }
            if (c == '\\' && pos_ + 1 < input_.size() &&
                (input_[pos_ + 1] == '$' || input_[pos_ + 1] == '}' || input_[pos_ + 1] == '\\')) {
                text += input_[pos_ + 1];
                pos_ += 2;
                continue;
            }
            if (c == '$') {
                if (auto node = dollar(depth)) {
                    flush();
                    nodes.push_back(std::move(*node));
                    continue;
                }
                text += c;
                ++pos_;
                continue;
            }
            text += c;
            ++pos_;
        }
        flush();
        return nodes;
    }

    std::optional<std::size_t> number() {
        if (done() || !is_digit(peek())) {
            return std::nullopt;
        }
        std::size_t value = 0;
        while (!done() && is_digit(peek())) {
            value = std::min<std::size_t>(value * 10 + static_cast<std::size_t>(peek() - '0'),
                                          1'000'000);
            ++pos_;
        }
        return value;
    }

    std::optional<std::string> name() {
        if (done() || !starts_name(peek())) {
            return std::nullopt;
        }
        const std::size_t start = pos_;
        while (!done() && continues_name(peek())) {
            ++pos_;
        }
        return std::string(input_.substr(start, pos_ - start));
    }

    // At a `$`: a tab stop, a placeholder, a choice or a variable, or nothing, which leaves the
    // position where it was.
    std::optional<Node> dollar(int depth) {
        const std::size_t start = pos_;
        ++pos_;
        if (const auto index = number()) {
            return Node{.kind = Node::Kind::tab_stop, .index = static_cast<int>(*index)};
        }
        if (const auto variable = name()) {
            return Node{.kind = Node::Kind::variable, .text = *variable};
        }
        if (done() || peek() != '{') {
            pos_ = start;
            return std::nullopt;
        }
        ++pos_;
        Node node;
        if (const auto index = number()) {
            node.kind = Node::Kind::tab_stop;
            node.index = static_cast<int>(*index);
        } else if (const auto variable = name()) {
            node.kind = Node::Kind::variable;
            node.text = *variable;
        } else {
            pos_ = start;
            return std::nullopt;
        }
        if (done()) {
            pos_ = start;
            return std::nullopt;
        }
        switch (peek()) {
        case '}':
            ++pos_;
            return node;
        case ':':
            ++pos_;
            if (depth >= max_depth) {
                skip_to_close();
                return node;
            }
            node.children = sequence(true, depth + 1);
            if (done()) {
                pos_ = start;
                return std::nullopt;
            }
            ++pos_;
            return node;
        case '|':
            if (node.kind != Node::Kind::tab_stop) {
                break;
            }
            ++pos_;
            node.children = choice();
            return node;
        case '/':
            skip_to_close();
            return node;
        default:
            break;
        }
        pos_ = start;
        return std::nullopt;
    }

    // The first of the choices, with the position after the closing `|}`.
    std::vector<Node> choice() {
        std::string first;
        bool in_first = true;
        while (!done()) {
            const char c = peek();
            if (c == '\\' && pos_ + 1 < input_.size()) {
                if (in_first) {
                    first += input_[pos_ + 1];
                }
                pos_ += 2;
                continue;
            }
            if (c == '|' && pos_ + 1 < input_.size() && input_[pos_ + 1] == '}') {
                pos_ += 2;
                break;
            }
            if (c == ',') {
                in_first = false;
            } else if (in_first) {
                first += c;
            }
            ++pos_;
        }
        std::vector<Node> nodes;
        nodes.push_back({.kind = Node::Kind::text, .text = std::move(first)});
        return nodes;
    }

    // To the `}` that closes what is open, past any that is escaped and any that closes a
    // construct of its own inside.
    void skip_to_close() {
        int open = 1;
        while (!done()) {
            const char c = peek();
            if (c == '\\' && pos_ + 1 < input_.size()) {
                pos_ += 2;
                continue;
            }
            ++pos_;
            if (c == '{') {
                ++open;
            } else if (c == '}' && --open == 0) {
                return;
            }
        }
    }

    std::string_view input_;
    std::size_t pos_ = 0;
};

// The first default that is given for each tab stop, and the order in which they are written.
void collect_defaults(const std::vector<Node>& nodes, std::map<int, const Node*>& defaults,
                      int depth) {
    if (depth > max_depth) {
        return;
    }
    for (const Node& node : nodes) {
        if (node.kind == Node::Kind::tab_stop && !node.children.empty() &&
            !defaults.contains(node.index)) {
            defaults[node.index] = &node;
        }
        collect_defaults(node.children, defaults, depth + 1);
    }
}

struct Writer {
    const std::map<int, const Node*>& defaults;
    std::string text;
    // Where each tab stop was written first.
    std::map<int, std::pair<std::size_t, std::size_t>> places;
    // The tab stops whose default is being written, which show their own default when they come
    // up inside it.
    std::set<int> open;

    void write(const std::vector<Node>& nodes, int depth) {
        for (const Node& node : nodes) {
            switch (node.kind) {
            case Node::Kind::text:
                text += node.text;
                break;
            case Node::Kind::variable:
                if (node.children.empty()) {
                    text += node.text;
                } else if (depth < max_depth) {
                    write(node.children, depth + 1);
                }
                break;
            case Node::Kind::tab_stop: {
                const std::size_t start = text.size();
                const auto found = defaults.find(node.index);
                if (depth < max_depth) {
                    if (open.contains(node.index)) {
                        write(node.children, depth + 1);
                    } else if (found != defaults.end()) {
                        open.insert(node.index);
                        write(found->second->children, depth + 1);
                        open.erase(node.index);
                    }
                }
                places.try_emplace(node.index, start, text.size());
                break;
            }
            }
        }
    }
};

} // namespace

SnippetExpansion expand_snippet(std::string_view snippet) {
    const std::vector<Node> nodes = Parser(snippet).parse();
    std::map<int, const Node*> defaults;
    collect_defaults(nodes, defaults, 0);
    Writer writer{defaults, {}, {}, {}};
    writer.write(nodes, 0);

    SnippetExpansion result;
    result.text = std::move(writer.text);
    const auto first =
        std::ranges::find_if(writer.places, [](const auto& place) { return place.first > 0; });
    if (first != writer.places.end()) {
        result.select_start = first->second.first;
        result.select_end = first->second.second;
    } else if (const auto last = writer.places.find(0); last != writer.places.end()) {
        result.select_start = result.select_end = last->second.first;
    } else {
        result.select_start = result.select_end = result.text.size();
    }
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
