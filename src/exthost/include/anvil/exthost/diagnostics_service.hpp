#pragma once

#include "anvil/core/diagnostics.hpp"
#include "anvil/core/log.hpp"
#include "anvil/exthost/request_router.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace anvil::exthost {

// The editor side of `languages.createDiagnosticCollection` (VS Code's MainThreadDiagnostics):
// `$changeMany` and `$clear`. A diagnostic, or an entry for a resource, that does not have the
// documented shape is logged and left out, and the others of the call apply.
//
// The router must outlive the service.
class DiagnosticsService {
public:
    // What extensions report. The owner is the collection that reports.
    struct Observer {
        std::function<void(const std::string& owner,
                           std::vector<core::DiagnosticStore::Report> reports)>
            changed;
        std::function<void(const std::string& owner)> cleared;
    };

    DiagnosticsService(RequestRouter& router, std::shared_ptr<core::Logger> logger);

    void set_observer(Observer observer) {
        observer_ = std::move(observer);
    }

private:
    void change_many(const std::string& owner, const nlohmann::json& entries);

    std::shared_ptr<core::Logger> logger_;
    Observer observer_;
};

} // namespace anvil::exthost
