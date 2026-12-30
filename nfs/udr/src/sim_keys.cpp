#include "sim_keys.hpp"

#include <stdexcept>

namespace udr {

nlohmann::json SimKeys::at_rest(const std::string& ue_id, nlohmann::json document) const {
    if (!ring_ || !document.is_object()) {
        return document;
    }
    const auto named = document.find("protectionParameterId");
    const auto id =
        named != document.end() && named->is_string() ? named->get<std::string>() : std::string{};
    if (id == ring_->current()) {
        return document;
    }
    bool sealed_one = false;
    for (const char* name : {"encPermanentKey", "encOpcKey", "encTopcKey"}) {
        const auto value = document.find(name);
        if (value == document.end() || !value->is_string()) {
            continue;
        }
        const auto context = ue_id + "/" + name;
        const auto plain = id.empty() ? std::optional(value->get<std::string>())
                                      : ring_->open(id, value->get<std::string>(), context);
        const auto sealed = plain ? ring_->seal(*plain, context) : std::nullopt;
        if (!sealed) {
            throw std::runtime_error("the SIM keys of " + ue_id + " cannot be sealed");
        }
        *value = *sealed;
        sealed_one = true;
    }
    if (sealed_one) {
        document["protectionParameterId"] = ring_->current();
    }
    return document;
}

} // namespace udr
