#include "anvil/exthost/extension_completion_provider.hpp"

#include "anvil/exthost/vscode_types.hpp"

namespace anvil::exthost {
namespace {

using nlohmann::json;

void release(const std::shared_ptr<ProviderLink>& link, int handle, int id) {
    if (Session* session = link->session()) {
        const json args = json::array({handle, id});
        session->call(ProxyId::ExtHostLanguageFeatures, "$releaseCompletionItems", args.dump(),
                      [](CallResult) {});
    }
}

// What a list holds in the extension host: it is freed with the last copy of the list.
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

std::optional<int> cache_id_of(const json& reply) {
    if (reply.is_object() && reply.contains("x") && reply["x"].is_number_integer()) {
        return reply["x"].get<int>();
    }
    return std::nullopt;
}

} // namespace

core::RequestHandle ExtensionCompletionProvider::provide_completion_items(
    const core::DocumentPosition& at, const core::CompletionContext& context,
    core::RequestCallback<core::CompletionList> done) {
    json json_context = {{"triggerKind", static_cast<int>(context.trigger)}};
    if (context.trigger == core::CompletionContext::Trigger::trigger_character) {
        json_context["triggerCharacter"] = context.trigger_character;
    }
    const json args = json::array(
        {handle_, uri_to_json(at.resource), position_to_json(at.position), json_context});
    auto read = [link = link_, handle = handle_](
                    const json& reply) -> std::expected<core::CompletionList, std::string> {
        if (!reply.is_object() || !reply.contains("a") || !reply.contains("b") ||
            !reply["b"].is_array()) {
            return std::unexpected("malformed completions");
        }
        core::CompletionList list;
        // What the list holds is freed even when its items cannot be read.
        if (const auto id = cache_id_of(reply)) {
            list.lease = std::make_shared<Lease>(link, handle, *id);
        }
        const auto ranges = completion_ranges_from_json(reply["a"]);
        if (!ranges) {
            return std::unexpected(ranges.error().message);
        }
        list.items.reserve(reply["b"].size());
        for (const json& entry : reply["b"]) {
            auto item = completion_item_from_json(entry, *ranges);
            if (!item) {
                return std::unexpected(item.error().message);
            }
            list.items.push_back(std::move(*item));
        }
        list.incomplete = reply.contains("c") && reply["c"] == true;
        return list;
    };
    auto late = [link = link_, handle = handle_](const json& reply) {
        if (const auto id = cache_id_of(reply)) {
            release(link, handle, *id);
        }
    };
    return call_provider<core::CompletionList>(link_, "$provideCompletionItems", args.dump(),
                                               std::move(read), std::move(done), std::move(late));
}

} // namespace anvil::exthost
