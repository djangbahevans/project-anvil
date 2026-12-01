#include "anvil/core/language_selector.hpp"

#include "anvil/core/glob.hpp"

#include <algorithm>
#include <cstddef>

namespace anvil::core {
namespace {

// What VS Code calls `fsPath` of a resource, which a pattern is matched against.
std::string path_of(const Uri& resource) {
    if (resource.scheme == "file" && !resource.authority.empty() && resource.path.size() > 1) {
        return "//" + resource.authority + resource.path;
    }
    return resource.path;
}

// `path.posix.normalize`: no empty or `.` segments, `..` applied, a trailing `/` kept.
std::string normalize(const std::string& path) {
    if (path.empty()) {
        return ".";
    }
    const bool absolute = path.front() == '/';
    std::vector<std::string_view> kept;
    for (std::size_t start = 0; start <= path.size();) {
        std::size_t end = path.find('/', start);
        if (end == std::string::npos) {
            end = path.size();
        }
        const std::string_view segment = std::string_view(path).substr(start, end - start);
        start = end + 1;
        if (segment.empty() || segment == ".") {
            continue;
        }
        if (segment == ".." && !kept.empty() && kept.back() != "..") {
            kept.pop_back();
        } else if (segment != ".." || !absolute) {
            kept.push_back(segment);
        }
    }
    std::string result;
    for (const std::string_view segment : kept) {
        result += (result.empty() ? "" : "/");
        result += segment;
    }
    if (result.empty() && !absolute) {
        result = ".";
    }
    if (!result.empty() && path.back() == '/') {
        result += '/';
    }
    return absolute ? "/" + result : result;
}

// `isEqualOrParent`: `parent` is `path` or a directory that holds it.
bool is_equal_or_parent(const std::string& path, std::string parent) {
    if (path == parent) {
        return true;
    }
    if (path.empty() || parent.empty() || parent.size() > path.size()) {
        return false;
    }
    if (parent.back() != '/') {
        parent += '/';
    }
    return path.starts_with(parent);
}

// VS Code trims a pattern before it reads it.
bool matches_glob(const std::string& pattern, const std::string& path) {
    const std::size_t first = pattern.find_first_not_of(" \t\n\r\f\v");
    const std::size_t last = pattern.find_last_not_of(" \t\n\r\f\v");
    const std::string_view trimmed =
        first == std::string::npos ? std::string_view()
                                   : std::string_view(pattern).substr(first, last - first + 1);
    return glob_match_path(trimmed, path);
}

bool matches_pattern(const RelativePattern& relative, const std::string& path) {
    const std::string base = normalize(relative.base);
    if (!is_equal_or_parent(path, base)) {
        return false;
    }
    const std::size_t rest = path.find_first_not_of('/', std::min(base.size(), path.size()));
    return matches_glob(relative.pattern,
                        rest == std::string::npos ? std::string() : path.substr(rest));
}

int score_filter(const DocumentFilter& filter, const SelectorTarget& target) {
    if (!target.synchronized) {
        return 0;
    }
    int result = 0;
    if (!filter.scheme.empty()) {
        if (filter.scheme == target.resource.scheme) {
            result = 10;
        } else if (filter.scheme == "*") {
            result = 5;
        } else {
            return 0;
        }
    }
    if (!filter.language.empty()) {
        if (filter.language == target.language_id) {
            result = 10;
        } else if (filter.language == "*") {
            result = std::max(result, 5);
        } else {
            return 0;
        }
    }
    if (!filter.notebook_type.empty()) {
        return 0;
    }
    if (const auto* pattern = std::get_if<std::string>(&filter.pattern)) {
        if (!pattern->empty()) {
            const std::string path = path_of(target.resource);
            if (*pattern != path && !matches_glob(*pattern, path)) {
                return 0;
            }
            result = 10;
        }
    } else if (const auto* relative = std::get_if<RelativePattern>(&filter.pattern)) {
        if (!matches_pattern(*relative, path_of(target.resource))) {
            return 0;
        }
        result = 10;
    }
    return result;
}

} // namespace

int score_selector(const LanguageSelector& selector, const SelectorTarget& target) {
    int best = 0;
    for (const DocumentFilter& filter : selector) {
        best = std::max(best, score_filter(filter, target));
        if (best == 10) {
            break;
        }
    }
    return best;
}

bool is_exclusive(const LanguageSelector& selector) {
    return std::ranges::all_of(selector, &DocumentFilter::exclusive);
}

bool is_builtin(const LanguageSelector& selector) {
    return std::ranges::any_of(selector, &DocumentFilter::builtin);
}

} // namespace anvil::core
