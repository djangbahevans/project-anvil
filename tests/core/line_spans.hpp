#pragma once

#include "anvil/core/highlighter.hpp"

#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace anvil::core::fixtures {

// A highlighter that gives the spans it is told for each line, for what depends on tokens.
class LineSpans final : public Highlighter {
public:
    std::map<std::size_t, std::vector<HighlightSpan>> lines;
    mutable std::size_t asked = 0;

    std::vector<HighlightSpan> spans(std::size_t line) const override {
        ++asked;
        const auto found = lines.find(line);
        return found == lines.end() ? std::vector<HighlightSpan>{} : found->second;
    }
    std::string_view root_scope() const override {
        return "source.test";
    }
    std::uint64_t version() const override {
        return 1;
    }
};

} // namespace anvil::core::fixtures
