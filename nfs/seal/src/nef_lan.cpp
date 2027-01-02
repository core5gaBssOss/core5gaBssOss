#include "nef_lan.hpp"

namespace seal {

using nlohmann::json;

tl::expected<std::string, Refusal> NefLan::create(const json& params) {
    return nef_.create("subscriptions", {{"5gLanParams", params}, {"suppFeat", "0"}});
}

tl::expected<std::string, Refusal> NefLan::change(const std::string& uri, const json& params) {
    const auto changed = nef_.send("PATCH", uri, {{"5gLanParams", params}});
    if (changed.has_value()) {
        return uri;
    }
    return changed.error().status == 404 ? create(params) : tl::make_unexpected(changed.error());
}

tl::expected<void, Refusal> NefLan::remove(const std::string& uri, const json& params) {
    auto removed = nef_.send("DELETE", uri, json());
    if (!removed.has_value() && removed.error().status == 404) {
        const auto again = create(params);
        if (!again.has_value()) {
            return tl::make_unexpected(again.error());
        }
        removed = nef_.send("DELETE", *again, json());
    }
    return removed.has_value() ? tl::expected<void, Refusal>{}
                               : tl::make_unexpected(removed.error());
}

} // namespace seal
