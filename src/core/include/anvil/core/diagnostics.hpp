#pragma once

#include "anvil/core/text.hpp"
#include "anvil/core/uri.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace anvil::core {

enum class DiagnosticSeverity { error, warning, information, hint };

// A problem that a source reports in a resource.
struct Diagnostic {
    // Lines and UTF-16 columns, counted from zero, in the text that the source looked at.
    Range range{};
    DiagnosticSeverity severity = DiagnosticSeverity::error;
    std::string message{};
    // What found it, such as "eslint"; empty when the source does not say.
    std::string source{};
    // The rule or error code, and the address that explains it; either can be empty.
    std::string code{};
    std::string code_target{};
    bool unnecessary = false;
    bool deprecated = false;

    bool operator==(const Diagnostic&) const = default;
};

// The diagnostics in force. A reporter, such as the extension host or a language server, reports
// them under owners of its own choosing, and what an owner reports for a resource replaces what it
// reported for it before. Owners of different reporters are apart even when their names agree.
class DiagnosticStore {
public:
    struct Report {
        Uri resource;
        // None removes what the owner reported for the resource.
        std::vector<Diagnostic> diagnostics;
    };
    struct Counts {
        std::size_t errors = 0;
        std::size_t warnings = 0;

        bool operator==(const Counts&) const = default;
    };
    // Receives the resources whose diagnostics changed, each once.
    using Listener = std::function<void(std::span<const Uri>)>;

    // Applies the reports in their order, and tells the listeners once.
    void report(const std::string& reporter, const std::string& owner, std::vector<Report> reports);
    // Removes what the owner reported.
    void clear(const std::string& reporter, const std::string& owner);
    // Removes what every owner of the reporter reported.
    void clear(const std::string& reporter);

    // The diagnostics of the resource: those of each owner together, in the order it gave them.
    std::vector<Diagnostic> of(const Uri& resource) const;
    // The errors and warnings of all resources.
    Counts counts() const {
        return counts_;
    }

    // Listeners are called after the store has changed, and live as long as the store.
    void add_listener(Listener listener) {
        listeners_.push_back(std::move(listener));
    }

private:
    // Reporter and owner.
    using Key = std::pair<std::string, std::string>;

    void count(const std::vector<Diagnostic>& diagnostics, bool add);
    void notify(const std::vector<Uri>& changed) const;
    template <class Matches> void remove_if(Matches matches);

    std::map<Uri, std::map<Key, std::vector<Diagnostic>>> resources_;
    Counts counts_;
    std::vector<Listener> listeners_;
};

} // namespace anvil::core
