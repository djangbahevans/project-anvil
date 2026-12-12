// Based on VS Code's snippetVariables.ts (MIT).
// Copyright (c) Microsoft Corporation. All rights reserved.
#include "anvil/core/snippet_variables.hpp"

#include "anvil/core/char_class.hpp"
#include "anvil/core/search.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace anvil::core {
namespace {

std::optional<std::string> nonempty(std::string value) {
    return value.empty() ? std::nullopt : std::optional(std::move(value));
}

bool is_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0d) || c == 0x20 || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f ||
           c == 0x205f || c == 0x3000 || c == 0xfeff;
}

bool blank(std::string_view value) {
    for (std::size_t at = 0; at < value.size();) {
        if (!is_whitespace(decode_code_point(value, at))) {
            return false;
        }
        const auto byte = static_cast<unsigned char>(value[at]);
        at += byte < 0x80 ? 1 : byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
    }
    return true;
}

std::size_t last_separator(std::string_view path) {
    const bool windows = (path.size() > 1 && path[1] == ':') || path.starts_with("\\\\");
    return path.find_last_of(windows ? "/\\" : "/");
}

std::string basename(std::string_view path) {
    const auto slash = last_separator(path);
    return std::string(path.substr(slash == std::string_view::npos ? 0 : slash + 1));
}

std::string dirname(std::string_view path) {
    const auto slash = last_separator(path);
    if (slash == std::string_view::npos) {
        return {};
    }
    if (slash == 0 || (slash == 2 && path[1] == ':')) {
        return std::string(path.substr(0, slash + 1));
    }
    return std::string(path.substr(0, slash));
}

} // namespace

std::optional<std::string> resolve_snippet_variable(std::string_view name,
                                                    const SnippetVariables& variables,
                                                    const SnippetSelection& context,
                                                    std::optional<std::string_view> indentation) {
    const Text& text = context.text;
    const Selection& selection = context.selection;
    const auto position = text.position_at(selection.active);
    if (name == "SELECTION" || name == "TM_SELECTED_TEXT") {
        std::string value = text.slice(selection.start(), selection.end() - selection.start());
        if (value.find('\n') != std::string::npos && indentation) {
            const auto start = text.position_at(selection.start());
            const std::string prefix = text.slice(text.line_start(start.line),
                                                  selection.start() - text.line_start(start.line));
            const std::string leading = prefix.substr(0, prefix.find_first_not_of(" \t"));
            std::size_t common = 0;
            while (common < leading.size() && common < indentation->size() &&
                   leading[common] == (*indentation)[common]) {
                ++common;
            }
            const std::string extra(indentation->substr(common));
            if (!extra.empty()) {
                std::string indented;
                for (const char character : value) {
                    indented += character;
                    if (character == '\n') {
                        indented += extra;
                    }
                }
                value = std::move(indented);
            }
        }
        return nonempty(std::move(value));
    }
    if (name == "TM_CURRENT_LINE") {
        return text.line(position.line);
    }
    if (name == "TM_CURRENT_WORD") {
        // VS Code's default word expression includes decimal numbers as one word.
        static const auto words = Search::create(
            {.pattern =
                 R"word((-?[0-9]*\.[0-9][a-zA-Z0-9_]*)|([^`~!@#$%^&*()\-=+\[{}\]\\|;:'",.<>/?\s\x{00a0}\x{1680}\x{2000}-\x{200a}\x{2028}\x{2029}\x{202f}\x{205f}\x{3000}\x{feff}]+))word",
             .match_case = true,
             .regex = true});
        const auto begin = text.line_start(position.line);
        const auto length = text.line(position.line).size();
        const auto matches = words->find_all(text, begin, begin + length, length);
        if (matches) {
            for (const auto& match : matches->matches) {
                if (match.begin <= selection.active && selection.active <= match.end) {
                    return text.slice(match.begin, match.end - match.begin);
                }
            }
        }
        return std::nullopt;
    }
    if (name == "TM_LINE_INDEX" || name == "TM_LINE_NUMBER") {
        return std::to_string(position.line + (name == "TM_LINE_NUMBER" ? 1 : 0));
    }
    if (name == "CURSOR_INDEX" || name == "CURSOR_NUMBER") {
        return std::to_string(context.cursor_index + (name == "CURSOR_NUMBER" ? 1 : 0));
    }
    if (variables.file_path.empty() &&
        (name == "TM_FILENAME" || name == "TM_FILENAME_BASE" || name == "TM_DIRECTORY" ||
         name == "TM_DIRECTORY_BASE" || name == "TM_FILEPATH" ||
         (name == "RELATIVE_FILEPATH" && !variables.relative_file_path))) {
        return std::nullopt;
    }
    if (name == "TM_FILENAME" || name == "TM_FILENAME_BASE") {
        std::string file = basename(variables.file_path);
        const auto dot = file.find_last_of('.');
        if (name == "TM_FILENAME_BASE" && dot != std::string::npos && dot > 0) {
            file.resize(dot);
        }
        return file;
    }
    if (name == "TM_DIRECTORY" || name == "TM_DIRECTORY_BASE") {
        const auto directory = dirname(variables.file_path);
        return name == "TM_DIRECTORY" ? directory : basename(directory);
    }
    if (name == "TM_FILEPATH") {
        return variables.file_path;
    }
    if (name == "RELATIVE_FILEPATH") {
        return variables.relative_file_path.value_or(variables.file_path);
    }
    if (name == "WORKSPACE_NAME") {
        return variables.workspace_name;
    }
    if (name == "WORKSPACE_FOLDER") {
        return variables.workspace_folder;
    }
    if (name == "LINE_COMMENT") {
        return variables.comments.line ? nonempty(*variables.comments.line) : std::nullopt;
    }
    if (name == "BLOCK_COMMENT_START" || name == "BLOCK_COMMENT_END") {
        if (variables.comments.block) {
            return nonempty(name == "BLOCK_COMMENT_START" ? variables.comments.block->open
                                                          : variables.comments.block->close);
        }
        return std::nullopt;
    }
    if (name == "CLIPBOARD") {
        if (variables.spread_clipboard) {
            const std::string normalized = normalize_line_endings(variables.clipboard);
            std::vector<std::string> lines;
            for (std::size_t from = 0; from <= normalized.size();) {
                const auto end = normalized.find('\n', from);
                std::string line = normalized.substr(from, end - from);
                if (!blank(line)) {
                    lines.push_back(std::move(line));
                }
                if (end == std::string::npos) {
                    break;
                }
                from = end + 1;
            }
            if (lines.size() == context.cursor_count && context.cursor_index < lines.size()) {
                return lines[context.cursor_index];
            }
        }
        return nonempty(variables.clipboard);
    }
    if (name == "RANDOM" || name == "RANDOM_HEX" || name == "UUID") {
        return variables.random ? std::optional(variables.random(name)) : std::nullopt;
    }
    static constexpr std::array time_names = {"CURRENT_YEAR",
                                              "CURRENT_YEAR_SHORT",
                                              "CURRENT_MONTH",
                                              "CURRENT_DATE",
                                              "CURRENT_HOUR",
                                              "CURRENT_MINUTE",
                                              "CURRENT_SECOND",
                                              "CURRENT_MILLISECOND",
                                              "CURRENT_DAY_NAME",
                                              "CURRENT_DAY_NAME_SHORT",
                                              "CURRENT_MONTH_NAME",
                                              "CURRENT_MONTH_NAME_SHORT",
                                              "CURRENT_SECONDS_UNIX",
                                              "CURRENT_MILLISECONDS_UNIX",
                                              "CURRENT_TIMEZONE_OFFSET",
                                              "CURRENT_TIMEZONE_NAME"};
    if (std::ranges::find(time_names, name) != time_names.end()) {
        const auto found = variables.time.find(name);
        if (found != variables.time.end()) {
            return found->second;
        }
    }
    return std::nullopt;
}

} // namespace anvil::core
