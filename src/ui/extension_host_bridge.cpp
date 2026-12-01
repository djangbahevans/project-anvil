#include "anvil/ui/extension_host_bridge.hpp"

namespace anvil::ui {

ExtensionHostBridge::ExtensionHostBridge(QObject* parent) : QObject(parent), timer_(this) {
    timer_.setInterval(10);
    connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
}

ExtensionHostBridge::~ExtensionHostBridge() = default;

std::expected<void, Error> ExtensionHostBridge::start(const Config& config,
                                                      std::shared_ptr<core::Logger> logger,
                                                      Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
    config_ = config;
    logger_ = std::move(logger);
    return launch();
}

std::expected<void, Error> ExtensionHostBridge::restart(std::optional<core::Workspace> workspace) {
    timer_.stop();
    if (host_) {
        host_->abandon("the extension host restarted");
        host_.reset();
        if (callbacks_.diagnostics_withdrawn) {
            callbacks_.diagnostics_withdrawn();
        }
    }
    contributions_ = {};
    config_.workspace = std::move(workspace);
    return launch();
}

std::expected<void, Error> ExtensionHostBridge::launch() {
    core::NullLogger discarded;
    exthost::Contributions contributions =
        exthost::read_contributions(config_.extension_dirs, logger_ ? *logger_ : discarded);
    auto started = exthost::ExtensionHost::start(exthost::ExtensionHostOptions{
        .node_executable = config_.node_executable,
        .vscode_dir = config_.vscode_dir,
        .extension_dirs = config_.extension_dirs,
        .storage_dir = config_.storage_dir,
        .logger = logger_,
        .workspace = config_.workspace,
        .search = config_.search,
        .configuration = {.editor_defaults = config_.editor_defaults,
                          .contributed = contributions.configuration,
                          .user = config_.user_settings},
    });
    if (!started) {
        return std::unexpected(std::move(started.error()));
    }
    host_ = std::move(*started);
    contributions_ = std::move(contributions);

    exthost::DocumentsService::Observer observer;
    observer.edited = [this](const core::Uri& uri, const core::DocumentChange& change) {
        if (callbacks_.edited) {
            callbacks_.edited(uri, change);
        }
    };
    observer.show_requested = [this](const core::Uri& uri) {
        if (callbacks_.show_requested) {
            callbacks_.show_requested(uri);
        }
    };
    observer.saved = [this](const core::Uri& uri) {
        if (callbacks_.saved) {
            callbacks_.saved(uri);
        }
    };
    observer.renamed = [this](const core::Uri& from, const core::Uri& to) {
        if (callbacks_.renamed) {
            callbacks_.renamed(from, to);
        }
    };
    observer.deleted = [this](const core::Uri& uri) {
        if (callbacks_.deleted) {
            callbacks_.deleted(uri);
        }
    };
    host_->documents().set_observer(std::move(observer));
    host_->diagnostics().set_observer(
        {.changed =
             [this](const std::string& owner, std::vector<core::DiagnosticStore::Report> reports) {
                 if (callbacks_.diagnosed) {
                     callbacks_.diagnosed(owner, std::move(reports));
                 }
             },
         .cleared =
             [this](const std::string& owner) {
                 if (callbacks_.diagnostics_cleared) {
                     callbacks_.diagnostics_cleared(owner);
                 }
             }});
    host_->language_features().set_observer(
        {.registered =
             [this](const exthost::LanguageProviderRegistration& registration) {
                 if (callbacks_.language_provider_registered) {
                     callbacks_.language_provider_registered(registration);
                 }
             },
         .unregistered =
             [this](int handle) {
                 if (callbacks_.language_provider_withdrawn) {
                     callbacks_.language_provider_withdrawn(handle);
                 }
             }});
    if (language_resolver_) {
        host_->documents().set_language_resolver(language_resolver_);
    }
    timer_.start();
    return {};
}

void ExtensionHostBridge::set_settings(const core::Settings& user) {
    config_.user_settings = user;
    if (host_) {
        host_->configuration().settings_changed(user);
    }
}

void ExtensionHostBridge::tick() {
    const auto pumped = host_->pump(std::chrono::milliseconds(0));
    if (pumped && *pumped) {
        return;
    }
    timer_.stop();
    std::string reason = pumped ? "the extension host exited" : pumped.error().message;
    if (host_->state() == exthost::HostState::failed) {
        reason = host_->failure();
    }
    host_->language_features().clear();
    host_.reset();
    if (callbacks_.diagnostics_withdrawn) {
        callbacks_.diagnostics_withdrawn();
    }
    if (callbacks_.stopped) {
        callbacks_.stopped(reason);
    }
}

std::shared_ptr<core::Document> ExtensionHostBridge::find(const core::Uri& uri) const {
    return host_ ? host_->documents().find(uri) : nullptr;
}

void ExtensionHostBridge::add_document(const core::Uri& uri,
                                       std::shared_ptr<core::Document> document,
                                       std::optional<std::string> language) {
    if (!host_) {
        return;
    }
    const auto added =
        host_->documents().add_document(uri, std::move(document), std::move(language));
    if (!added && logger_) {
        logger_->log(core::LogLevel::warning, "extensions",
                     "Extensions do not see a document: " + added.error().message);
    }
}

void ExtensionHostBridge::set_language_resolver(
    exthost::DocumentsService::LanguageResolver resolver) {
    language_resolver_ = std::move(resolver);
    if (host_) {
        host_->documents().set_language_resolver(language_resolver_);
    }
}

std::optional<std::string> ExtensionHostBridge::language_of(const core::Uri& uri) const {
    return host_ ? host_->documents().language_of(uri) : std::nullopt;
}

bool ExtensionHostBridge::language_is_fixed(const core::Uri& uri) const {
    return host_ && host_->documents().language_is_fixed(uri);
}

void ExtensionHostBridge::language_changed(const core::Uri& uri, std::string language_id) {
    if (host_) {
        host_->documents().language_changed(uri, std::move(language_id));
    }
}

void ExtensionHostBridge::remove_document(const core::Uri& uri) {
    if (host_) {
        host_->documents().remove_document(uri);
    }
}

void ExtensionHostBridge::files_renamed(const std::filesystem::path& from,
                                        const std::filesystem::path& to) {
    if (host_) {
        host_->documents().files_renamed(from, to);
    }
}

void ExtensionHostBridge::files_deleted(const std::filesystem::path& path) {
    if (host_) {
        host_->documents().files_deleted(path);
    }
}

void ExtensionHostBridge::show(const core::Uri& uri) {
    if (!host_) {
        return;
    }
    auto& documents = host_->documents();
    // An editor per document: reuse the one that exists.
    if (const auto editor = documents.editor_for(uri)) {
        documents.set_active_editor(*editor);
    } else if (auto added = documents.add_editor(uri)) {
        documents.set_active_editor(*added);
    }
}

void ExtensionHostBridge::show_none() {
    if (host_) {
        host_->documents().set_active_editor({});
    }
}

void ExtensionHostBridge::set_editor_options(exthost::DocumentsService::EditorOptions options) {
    if (host_) {
        host_->documents().set_editor_options(options);
    }
}

void ExtensionHostBridge::set_overwrite_changed_files(bool overwrite) {
    if (host_) {
        host_->documents().set_overwrite_changed_files(overwrite);
    }
}

void ExtensionHostBridge::set_save_participants(core::SaveParticipants participants) {
    if (host_) {
        host_->documents().set_save_participants(participants);
    }
}

void ExtensionHostBridge::text_changed(const core::Uri& uri, const core::DocumentChange& change) {
    if (host_) {
        host_->documents().document_changed(uri, change);
    }
}

void ExtensionHostBridge::selections_changed(const core::Uri& uri) {
    if (host_) {
        host_->documents().selections_changed(uri);
    }
}

void ExtensionHostBridge::saved(const core::Uri& uri) {
    if (host_) {
        host_->documents().document_saved(uri);
    }
}

} // namespace anvil::ui
