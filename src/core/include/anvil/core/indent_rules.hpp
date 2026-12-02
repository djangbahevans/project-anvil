#pragma once

#include "anvil/core/highlighter.hpp"
#include "anvil/core/indentation.hpp"
#include "anvil/core/language_indentation.hpp"
#include "anvil/core/language_pairs.hpp"
#include "anvil/core/selection.hpp"
#include "anvil/core/text.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::core {

// `editor.autoIndent`, from the least to the most: each does what the ones before it do.
enum class AutoIndent { none, keep, brackets, advanced, full };

// The brackets and rules of a language, with its regular expressions compiled. Copying shares
// them.
class IndentSupport {
public:
    // `brackets` are those of the language's configuration, none when it has none. A rule whose
    // expression does not compile is left out, and said in `problems`.
    static IndentSupport create(const std::vector<CharacterPair>& brackets,
                                const LanguageIndentation& indentation,
                                std::vector<std::string>* problems = nullptr);

    struct Compiled;
    const Compiled& compiled() const {
        return *compiled_;
    }

private:
    explicit IndentSupport(std::shared_ptr<const Compiled> compiled)
        : compiled_(std::move(compiled)) {}

    std::shared_ptr<const Compiled> compiled_;
};

// What the indentation rules look at.
struct IndentContext {
    const Text& text;
    // Tells which brackets are in strings and comments; null counts them all.
    const Highlighter* highlighter = nullptr;
    // Null for a language without brackets or rules.
    const IndentSupport* support = nullptr;
    Indentation style{};
    AutoIndent level = AutoIndent::full;
};

// The white space that `text` starts with written as `style` says, followed by the rest of it,
// as VS Code's `normalizeIndentation` does.
std::string normalize_indentation(std::string_view text, Indentation style);

// What Enter does with a selection: `text` takes the place of [start, end), and the caret goes
// `caret` bytes into it.
struct EnterEdit {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string text;
    std::size_t caret = 0;
};

EnterEdit enter_edit(const IndentContext& context, const Selection& selection);

// The indentation that the line of a selection gets because typing `character` there makes it one
// that the rules outdent, or nothing when it stays as it is.
std::optional<std::string> indentation_for_typed(const IndentContext& context,
                                                 const Selection& selection,
                                                 std::string_view character,
                                                 const PairRules& pairs);

// The line of the bracket that `character`, typed at `caret`, closes, when it is the first thing
// on its own line and the other one is on an earlier line.
std::optional<std::size_t> matching_line_of_closer(const IndentContext& context, std::size_t caret,
                                                   std::string_view character);

// The indentation that Tab gives the blank line `line`.
std::string blank_line_indentation(const IndentContext& context, std::size_t line);

// What Enter at the end of a line adds to the indentation of the next one and how many characters
// it takes off its end, as VS Code's `getEnterAction` gives it.
struct EnterAppend {
    std::string append_text;
    std::size_t remove_text = 0;
};

// What Enter at the end of `line` does, or nothing when the language has no rules for it or the
// line is too long to parse.
std::optional<EnterAppend> enter_append(const IndentContext& context, std::size_t line);

} // namespace anvil::core
