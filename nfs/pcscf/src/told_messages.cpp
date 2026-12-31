#include "told_messages.hpp"

#include "sbi_core/told_parameters.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <rutil/BaseException.hxx>

#include "ims_sip/endpoint.hpp"
#include "ims_sip/sip_json.hpp"

namespace pcscf {

namespace {
constexpr const char* kProtocol = "SIP";
}

std::string supi_of(const std::string& impi) {
    const auto at = impi.find('@');
    const auto user = impi.substr(0, at);
    const bool derived = at != std::string::npos && impi.substr(at).starts_with("@ims.mnc") &&
                         impi.ends_with(".3gppnetwork.org") && user.size() >= 5 &&
                         user.size() <= 15 &&
                         std::ranges::all_of(user, [](char c) { return c >= '0' && c <= '9'; });
    return derived ? "imsi-" + user : std::string{};
}

void ToldMessages::from_ue(const resip::SipMessage& message) const {
    const auto source = ims_sip::source_of(message);
    this->message(message, source.ip, source.port);
}

void ToldMessages::to_ue(const resip::SipMessage& response) const {
    if (!response.exists(resip::h_Vias) || response.header(resip::h_Vias).empty()) {
        return;
    }
    const auto& via = response.header(resip::h_Vias).front();
    message(response, via.sentHost().c_str(), static_cast<std::uint16_t>(via.sentPort()));
}

void ToldMessages::to_ue(const resip::SipMessage& request, const resip::Uri& ue) const {
    message(request, ue.host().c_str(), static_cast<std::uint16_t>(ue.port()));
}

void ToldMessages::message(const resip::SipMessage& message,
                           const std::string& ip,
                           std::uint16_t port) const {
    try {
        const auto told = told_();
        if (told == nullptr || !told->wants(kProtocol)) {
            return; // the usual case costs nothing
        }
        const auto name = ims_sip::message_name(message);
        const auto impi = told->wants(kProtocol, name) ? who_(ip, port) : std::nullopt;
        if (impi.has_value()) { // what an unknown sender says is not told at all
            told->tell_message(kProtocol, name, ims_sip::message_json(message), supi_of(*impi));
        }
    } catch (const std::exception& e) {
        spdlog::warn("pcscf: parameters of a message are not told: {}", e.what());
    }
}

} // namespace pcscf
