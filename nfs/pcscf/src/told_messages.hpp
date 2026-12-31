#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>

namespace sbi_core {
class ToldParameters;
}

namespace pcscf {

// The SUPI of a private identity derived from an IMSI, "<IMSI>@ims.mnc<MNC>.mcc<MCC>.
// 3gppnetwork.org" (TS 23.003 V19.8.0 13.3): "imsi-<IMSI>". Empty for any other.
std::string supi_of(const std::string& impi);

// ADR-1047: what the setting `told_parameters` wants of the SIP messages between the P-CSCF and a
// phone, in both directions, is told to the CHF. Thread-safe; never throws.
class ToldMessages {
public:
    using Told = std::function<std::shared_ptr<const sbi_core::ToldParameters>()>;
    // The private identity behind an address of a phone, if it has registered from there.
    using Who =
        std::function<std::optional<std::string>(const std::string& ip, std::uint16_t port)>;

    ToldMessages(Told told, Who who) : told_(std::move(told)), who_(std::move(who)) {}

    void from_ue(const resip::SipMessage& message) const;
    void to_ue(const resip::SipMessage& response) const; // it goes back on its topmost Via
    void to_ue(const resip::SipMessage& request, const resip::Uri& ue) const;

private:
    void message(const resip::SipMessage& message, const std::string& ip, std::uint16_t port) const;

    Told told_;
    Who who_;
};

} // namespace pcscf
