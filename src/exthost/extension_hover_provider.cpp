#include "anvil/exthost/extension_hover_provider.hpp"

#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

void release(const std::shared_ptr<ProviderLink>& link, int handle, int id) {
    if (Session* session = link->session()) {
        const json args = json::array({handle, id});
        session->call(ProxyId::ExtHostLanguageFeatures, "$releaseHover", args.dump(),
                      [](CallResult) {});
    }
}

// What a hover holds in the extension host: it is freed with the last copy of the hover.
class Lease {
public:
    Lease(std::shared_ptr<ProviderLink> link, int handle, int id)
        : link_(std::move(link)), handle_(handle), id_(id) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() {
        release(link_, handle_, id_);
    }

private:
    std::shared_ptr<ProviderLink> link_;
    int handle_;
    int id_;
};

std::optional<int> id_of(const json& reply) {
    if (reply.is_object() && reply.contains("id") && reply["id"].is_number_integer()) {
        return reply["id"].get<int>();
    }
    return std::nullopt;
}

} // namespace

core::RequestHandle ExtensionHoverProvider::provide_hover(const core::DocumentPosition& at,
                                                          core::RequestCallback<core::Hover> done) {
    const json args =
        json::array({handle_, uri_to_json(at.resource), position_to_json(at.position), nullptr});
    auto read = [link = link_,
                 handle = handle_](const json& reply) -> std::expected<core::Hover, std::string> {
        // What the hover holds is freed even when its contents cannot be read.
        std::shared_ptr<void> lease;
        if (const auto id = id_of(reply)) {
            lease = std::make_shared<Lease>(link, handle, *id);
        }
        auto hover = hover_from_json(reply);
        if (!hover) {
            return std::unexpected(hover.error().message);
        }
        hover->lease = std::move(lease);
        return std::move(*hover);
    };
    auto late = [link = link_, handle = handle_](const json& reply) {
        if (const auto id = id_of(reply)) {
            release(link, handle, *id);
        }
    };
    return call_provider<core::Hover>(link_, "$provideHover", args.dump(), std::move(read),
                                      std::move(done), std::move(late));
}

} // namespace anvil::exthost
