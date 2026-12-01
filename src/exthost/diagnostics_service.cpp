#include "anvil/exthost/diagnostics_service.hpp"

#include "anvil/exthost/vscode_types.hpp"

#include <cmath>
#include <optional>

namespace anvil::exthost {
namespace {

using core::Diagnostic;
using core::DiagnosticSeverity;
using nlohmann::json;

// The numbers of VS Code's `MarkerSeverity`.
std::optional<DiagnosticSeverity> severity_of(const json& marker) {
    const auto found = marker.find("severity");
    if (found == marker.end() || !found->is_number_integer()) {
        return std::nullopt;
    }
    switch (found->get<long long>()) {
    case 1:
        return DiagnosticSeverity::hint;
    case 2:
        return DiagnosticSeverity::information;
    case 4:
        return DiagnosticSeverity::warning;
    case 8:
        return DiagnosticSeverity::error;
    default:
        return std::nullopt;
    }
}

// Fills `text` from `key`, which may be absent. False when it is there and not a string.
bool read_text(const json& object, const char* key, std::string& text) {
    const auto found = object.find(key);
    if (found == object.end() || found->is_null()) {
        return true;
    }
    if (!found->is_string()) {
        return false;
    }
    text = found->get<std::string>();
    return true;
}

// `code` is a string, or the code with the address that explains it.
bool read_code(const json& marker, Diagnostic& diagnostic) {
    const auto found = marker.find("code");
    if (found == marker.end() || !found->is_object()) {
        return read_text(marker, "code", diagnostic.code);
    }
    if (!read_text(*found, "value", diagnostic.code)) {
        return false;
    }
    if (const auto target = found->find("target"); target != found->end()) {
        const auto uri = uri_from_json(*target);
        if (!uri) {
            return false;
        }
        diagnostic.code_target = uri->to_string();
    }
    return true;
}

// The numbers of VS Code's `MarkerTag`; other numbers are tags that mean nothing here.
bool read_tags(const json& marker, Diagnostic& diagnostic) {
    const auto found = marker.find("tags");
    if (found == marker.end() || found->is_null()) {
        return true;
    }
    if (!found->is_array()) {
        return false;
    }
    for (const json& tag : *found) {
        diagnostic.unnecessary = diagnostic.unnecessary || tag == 1;
        diagnostic.deprecated = diagnostic.deprecated || tag == 2;
    }
    return true;
}

// A one-based line or column as a zero-based one. Extensions write `Number.MAX_VALUE` for the end
// of a line, which arrives as a number with a fraction part too large to be an integer.
std::optional<std::size_t> position_part(const json& marker, const char* key) {
    const auto found = marker.find(key);
    if (found == marker.end() || !found->is_number()) {
        return std::nullopt;
    }
    constexpr double beyond_any_text = 9007199254740992.0;
    const double value = found->get<double>();
    if (value >= beyond_any_text) {
        return core::end_of_line_column;
    }
    if (value < 1 || value != std::floor(value)) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(value) - 1;
}

std::optional<core::Range> range_of(const json& marker) {
    const auto start_line = position_part(marker, "startLineNumber");
    const auto start_column = position_part(marker, "startColumn");
    const auto end_line = position_part(marker, "endLineNumber");
    const auto end_column = position_part(marker, "endColumn");
    if (!start_line || !start_column || !end_line || !end_column) {
        return std::nullopt;
    }
    return core::Range{{*start_line, *start_column}, {*end_line, *end_column}};
}

std::optional<Diagnostic> diagnostic_from(const json& marker) {
    if (!marker.is_object()) {
        return std::nullopt;
    }
    const auto severity = severity_of(marker);
    const auto range = range_of(marker);
    const auto message = marker.find("message");
    if (!severity || !range || message == marker.end() || !message->is_string()) {
        return std::nullopt;
    }
    Diagnostic diagnostic{.range = *range, .severity = *severity, .message = *message};
    if (!read_text(marker, "source", diagnostic.source) || !read_code(marker, diagnostic) ||
        !read_tags(marker, diagnostic)) {
        return std::nullopt;
    }
    return diagnostic;
}

} // namespace

DiagnosticsService::DiagnosticsService(RequestRouter& router, std::shared_ptr<core::Logger> logger)
    : logger_(std::move(logger)) {
    router.on(ProxyId::MainThreadDiagnostics, "$changeMany",
              [this](const Request&, const json& args) -> std::optional<HandlerResult> {
                  change_many(args.at(0).get<std::string>(), args.at(1));
                  return Ok{};
              });
    router.on(ProxyId::MainThreadDiagnostics, "$clear",
              [this](const Request&, const json& args) -> std::optional<HandlerResult> {
                  const auto owner = args.at(0).get<std::string>();
                  if (observer_.cleared) {
                      observer_.cleared(owner);
                  }
                  return Ok{};
              });
}

// Each entry is `[resource, markers, isTruncated]`, with no markers for a resource that has none
// left.
void DiagnosticsService::change_many(const std::string& owner, const json& entries) {
    const auto skipped = [&](const std::string& what) {
        logger_->log(core::LogLevel::warning, "extensions", owner + ": " + what);
    };
    if (!entries.is_array()) {
        skipped("the diagnostics are not a list");
        return;
    }
    std::vector<core::DiagnosticStore::Report> reports;
    for (const json& entry : entries) {
        if (!entry.is_array() || entry.size() < 2 || !(entry[1].is_null() || entry[1].is_array())) {
            skipped("the diagnostics of a resource have the wrong shape");
            continue;
        }
        const auto resource = uri_from_json(entry[0]);
        if (!resource) {
            skipped("diagnostics have no resource");
            continue;
        }
        core::DiagnosticStore::Report report{*resource, {}};
        if (entry[1].is_array()) {
            for (const json& marker : entry[1]) {
                if (auto diagnostic = diagnostic_from(marker)) {
                    report.diagnostics.push_back(std::move(*diagnostic));
                } else {
                    skipped("a diagnostic of " + resource->to_string() + " has the wrong shape");
                }
            }
        }
        reports.push_back(std::move(report));
    }
    if (observer_.changed) {
        observer_.changed(owner, std::move(reports));
    }
}

} // namespace anvil::exthost
