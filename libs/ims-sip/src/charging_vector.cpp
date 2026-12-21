#include "ims_sip/charging_vector.hpp"

#include <algorithm>
#include <resip/stack/ParameterTypes.hxx>
#include <string_view>

namespace ims_sip {
namespace {

constexpr std::string_view kIcidPrefix = "icid-value=";

std::optional<std::string> unquote(std::string_view text) {
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = text.substr(1, text.size() - 2);
    }
    return text.empty() ? std::nullopt : std::optional<std::string>(text);
}

// Visible ASCII without the quote and the backslash.
bool is_plain(const std::string& text) {
    return std::ranges::all_of(
        text, [](char c) { return c > 0x20 && c < 0x7f && c != '"' && c != '\\'; });
}

} // namespace

std::optional<std::string> icid_value(const resip::Token& charging_vector) {
    const resip::Data& first = charging_vector.value();
    const std::string_view text(first.data(), first.size());
    if (text.size() > kIcidPrefix.size() &&
        std::ranges::equal(text.substr(0, kIcidPrefix.size()), kIcidPrefix, [](char a, char b) {
            return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
        })) {
        return unquote(text.substr(kIcidPrefix.size()));
    }
    if (charging_vector.exists(resip::p_icidValue)) {
        const resip::Data& value = charging_vector.param(resip::p_icidValue);
        return unquote(std::string_view(value.data(), value.size()));
    }
    return std::nullopt;
}

std::optional<resip::Token> make_charging_vector(const std::string& icid,
                                                 const std::string& generated_at,
                                                 const std::string& orig_ioi) {
    if (icid.empty() || !is_plain(icid) || !is_plain(generated_at) || !is_plain(orig_ioi)) {
        return std::nullopt;
    }
    resip::Token vector;
    vector.value() = resip::Data(std::string(kIcidPrefix) + "\"" + icid + "\"");
    if (!generated_at.empty()) {
        vector.param(resip::p_icidGeneratedAt) = resip::Data(generated_at);
    }
    if (!orig_ioi.empty()) {
        vector.param(resip::p_origIoi) = resip::Data(orig_ioi);
    }
    return vector;
}

} // namespace ims_sip
