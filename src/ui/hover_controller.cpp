#include "anvil/ui/hover_controller.hpp"

#include "anvil/ui/editor_view.hpp"

#include <algorithm>

namespace anvil::ui {
namespace {

std::size_t after_character(const core::Text& text, std::size_t offset) {
    if (offset >= text.size()) {
        return text.size();
    }
    do {
        ++offset;
    } while (offset < text.size() && !text.is_char_boundary(offset));
    return offset;
}

} // namespace

HoverController::HoverController(HoverWidget& widget, Hooks hooks, QObject* parent)
    : QObject(parent), widget_(widget), hooks_(std::move(hooks)) {
    rest_timer_.setSingleShot(true);
    hide_timer_.setSingleShot(true);
    hide_timer_.setInterval(hiding_delay);
    connect(&rest_timer_, &QTimer::timeout, this, [this] {
        if (view_guard_ && view_ && pending_) {
            ask(*view_, character_, false);
        }
    });
    connect(&hide_timer_, &QTimer::timeout, this, [this] {
        if (!explicit_) {
            widget_.dismiss();
        }
    });
    connect(&widget_, &HoverWidget::dismissed, this, [this] {
        held_.clear();
        explicit_ = false;
        hide_timer_.stop();
    });
    connect(&widget_, &HoverWidget::pointer_entered, this, [this] { hide_timer_.stop(); });
    connect(&widget_, &HoverWidget::pointer_left, this, [this] {
        if (widget_.is_open() && !explicit_) {
            hide_timer_.start();
        }
    });
    connect(&widget_, &HoverWidget::link_activated, this, [this](const QString& address) {
        widget_.dismiss();
        if (hooks_.follow_link) {
            hooks_.follow_link(address);
        }
    });
}

HoverController::~HoverController() {
    cancel_pending();
}

void HoverController::cancel_pending() {
    ++generation_;
    pending_ = false;
    rest_timer_.stop();
    QObject::disconnect(edits_);
    QObject::disconnect(changes_);
    const core::RequestHandle open = std::exchange(request_, {});
    open.cancel();
}

void HoverController::show_at_caret(EditorView& view) {
    const std::shared_ptr<core::Document>& document = view.document();
    if (!document) {
        return;
    }
    ask(view, document->selections().primary().active, true);
}

void HoverController::pointer_moved(EditorView& view, std::optional<std::size_t> character,
                                    bool definition_key) {
    if (widget_.is_open() && explicit_) {
        return;
    }
    const core::EditorSettings& settings = hooks_.settings();
    const bool allowed =
        settings.hover_enabled == core::HoverEnabled::on ||
        (settings.hover_enabled == core::HoverEnabled::on_keyboard_modifier && definition_key);
    if (!allowed) {
        cancel_pending();
        widget_.dismiss();
        return;
    }
    if (!character) {
        pointer_left(view);
        return;
    }
    if (widget_.view() == &view) {
        const auto [begin, end] = widget_.range();
        if (*character >= begin && *character < std::max(end, begin + 1)) {
            hide_timer_.stop();
            cancel_pending();
            return;
        }
    }
    if (pending_ && view_guard_ && view_ == &view && character_ == *character) {
        return;
    }
    cancel_pending();
    view_guard_ = &view;
    view_ = &view;
    character_ = *character;
    pending_ = true;
    rest_timer_.start(hooks_.settings().hover_delay_ms);
    if (widget_.is_open() && !hide_timer_.isActive()) {
        hide_timer_.start();
    }
}

void HoverController::pointer_left(EditorView&) {
    cancel_pending();
    if (widget_.is_open() && !explicit_ && !hide_timer_.isActive()) {
        hide_timer_.start();
    }
}

void HoverController::pointer_pressed(EditorView&) {
    cancel_pending();
    widget_.dismiss();
}

void HoverController::ask(EditorView& view, std::size_t character, bool at_caret) {
    cancel_pending();
    const std::shared_ptr<core::Document> document = view.document();
    if (!document) {
        return;
    }
    const std::optional<core::Uri> uri = hooks_.uri_of(document);
    const core::Text& text = document->text();
    const std::size_t end = at_caret ? character : after_character(text, character);
    diagnostics_.clear();
    diagnostic_ranges_.clear();
    if (const auto& marks = view.diagnostic_marks()) {
        for (const core::MarkedDiagnostic& found : marks->diagnostics_at(character, end)) {
            const core::Diagnostic& diagnostic = found.diagnostic;
            diagnostics_.push_back({diagnostic.severity, diagnostic.message, diagnostic.source,
                                    diagnostic.code, diagnostic.code_target});
            diagnostic_ranges_.emplace_back(found.mark.begin, found.mark.end);
        }
    }
    workbench::HoverProviders providers =
        uri ? hooks_.providers(*uri) : workbench::HoverProviders{};
    if (diagnostics_.empty() && providers.empty()) {
        return;
    }
    view_guard_ = &view;
    view_ = &view;
    document_ = document;
    version_ = document->version();
    character_ = character;
    at_caret_ = at_caret;
    pending_ = true;
    edits_ = connect(&view, &EditorView::text_changed, this, [this] { cancel_pending(); });
    changes_ = connect(&view, &EditorView::content_changed, this, [this] { cancel_pending(); });
    const std::uint64_t generation = generation_;
    // The request is stored after it was made, because it can answer before it returns.
    core::RequestHandle request = workbench::find_hovers(
        std::move(providers),
        {.resource = uri.value_or(core::Uri{}),
         .version = version_,
         .position = text.position_at(character)},
        [this](const core::RequestError& error) {
            if (hooks_.log) {
                hooks_.log(error.message);
            }
        },
        [this, generation](std::expected<std::vector<core::Hover>, core::RequestError> result) {
            answered(generation, std::move(result));
        });
    if (generation == generation_ && pending_) {
        request_ = std::move(request);
    }
}

void HoverController::answered(std::uint64_t generation,
                               std::expected<std::vector<core::Hover>, core::RequestError> result) {
    if (generation != generation_) {
        return;
    }
    pending_ = false;
    request_ = {};
    QObject::disconnect(edits_);
    QObject::disconnect(changes_);
    EditorView* view = view_guard_ ? view_ : nullptr;
    if (!result || !view || view->document() != document_ || document_->version() != version_) {
        return;
    }
    const core::Text& text = document_->text();
    HoverContent content;
    content.diagnostics = diagnostics_;
    std::size_t begin = character_;
    std::size_t end = at_caret_ ? character_ : after_character(text, character_);
    for (const auto& [from, to] : diagnostic_ranges_) {
        begin = std::min(begin, from);
        end = std::max(end, to);
    }
    for (const core::Hover& hover : *result) {
        content.markdown.insert(content.markdown.end(), hover.contents.begin(),
                                hover.contents.end());
        if (hover.range) {
            begin = std::min(begin, text.offset_at(hover.range->start));
            end = std::max(end, text.offset_at(hover.range->end));
        }
    }
    if (content.empty()) {
        return;
    }
    widget_.show_content(*view, begin, end, std::move(content));
    held_ = std::move(*result);
    explicit_ = at_caret_;
}

} // namespace anvil::ui
