#include "anvil/core/diagnostics.hpp"

#include <set>

namespace anvil::core {

void DiagnosticStore::report(const std::string& reporter, const std::string& owner,
                             std::vector<Report> reports) {
    const Key key{reporter, owner};
    std::vector<Uri> changed;
    std::set<Uri> seen;
    for (Report& report : reports) {
        auto resource = resources_.find(report.resource);
        const std::vector<Diagnostic>* before = nullptr;
        if (resource != resources_.end()) {
            if (const auto found = resource->second.find(key); found != resource->second.end()) {
                before = &found->second.diagnostics;
            }
        }
        if (!before && report.diagnostics.empty()) {
            continue;
        }
        if (before) {
            count(*before, false);
        }
        count(report.diagnostics, true);
        if (seen.insert(report.resource).second) {
            changed.push_back(report.resource);
        }
        if (!report.diagnostics.empty()) {
            resources_[report.resource][key] = {++revision_, std::move(report.diagnostics)};
        } else {
            resource->second.erase(key);
            if (resource->second.empty()) {
                resources_.erase(resource);
            }
        }
    }
    notify(changed);
}

template <class Matches> void DiagnosticStore::remove_if(Matches matches) {
    std::vector<Uri> changed;
    for (auto resource = resources_.begin(); resource != resources_.end();) {
        auto& owners = resource->second;
        const std::size_t before = owners.size();
        for (auto owner = owners.begin(); owner != owners.end();) {
            if (matches(owner->first)) {
                count(owner->second.diagnostics, false);
                owner = owners.erase(owner);
            } else {
                ++owner;
            }
        }
        if (owners.size() != before) {
            changed.push_back(resource->first);
        }
        resource = owners.empty() ? resources_.erase(resource) : std::next(resource);
    }
    notify(changed);
}

void DiagnosticStore::clear(const std::string& reporter, const std::string& owner) {
    remove_if([&](const Key& key) { return key.first == reporter && key.second == owner; });
}

void DiagnosticStore::clear(const std::string& reporter) {
    remove_if([&](const Key& key) { return key.first == reporter; });
}

std::vector<Diagnostic> DiagnosticStore::of(const Uri& resource) const {
    std::vector<Diagnostic> result;
    if (const auto found = resources_.find(resource); found != resources_.end()) {
        for (const auto& [key, held] : found->second) {
            result.insert(result.end(), held.diagnostics.begin(), held.diagnostics.end());
        }
    }
    return result;
}

std::vector<Uri> DiagnosticStore::resources() const {
    std::vector<Uri> result;
    result.reserve(resources_.size());
    for (const auto& entry : resources_) {
        result.push_back(entry.first);
    }
    return result;
}

std::vector<DiagnosticStore::Group> DiagnosticStore::groups(const Uri& resource) const {
    std::vector<Group> result;
    if (const auto found = resources_.find(resource); found != resources_.end()) {
        for (const auto& [key, held] : found->second) {
            result.push_back({key.first, key.second, held.revision, &held.diagnostics});
        }
    }
    return result;
}

void DiagnosticStore::count(const std::vector<Diagnostic>& diagnostics, bool add) {
    for (const Diagnostic& diagnostic : diagnostics) {
        std::size_t* counter = nullptr;
        if (diagnostic.severity == DiagnosticSeverity::error) {
            counter = &counts_.errors;
        } else if (diagnostic.severity == DiagnosticSeverity::warning) {
            counter = &counts_.warnings;
        } else if (diagnostic.severity == DiagnosticSeverity::information) {
            counter = &counts_.information;
        }
        if (counter) {
            *counter = add ? *counter + 1 : *counter - 1;
        }
    }
}

void DiagnosticStore::notify(const std::vector<Uri>& changed) const {
    if (changed.empty()) {
        return;
    }
    for (const Listener& listener : listeners_) {
        listener(changed);
    }
}

} // namespace anvil::core
