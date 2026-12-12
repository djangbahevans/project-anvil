#pragma once

#include "anvil/core/language_comments.hpp"
#include "anvil/core/selection.hpp"
#include "anvil/core/text.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace anvil::core {

// Clock values are captured together for an insertion; the random source is called for each
// occurrence, as in VS Code's snippet variable resolvers.
struct SnippetVariables {
    std::string file_path = {};
    std::optional<std::string> relative_file_path = {};
    std::optional<std::string> workspace_name = {};
    std::optional<std::string> workspace_folder = {};
    std::string clipboard = {};
    bool spread_clipboard = true;
    LanguageComments comments = {};
    std::map<std::string, std::string, std::less<>> time = {};
    std::function<std::string(std::string_view)> random = {};
};

struct SnippetSelection {
    Text text = {};
    Selection selection = {};
    std::size_t cursor_index = 0;
    std::size_t cursor_count = 1;
};

std::optional<std::string>
resolve_snippet_variable(std::string_view name, const SnippetVariables& variables,
                         const SnippetSelection& selection,
                         std::optional<std::string_view> indentation = {});

} // namespace anvil::core
