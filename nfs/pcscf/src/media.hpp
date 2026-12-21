#pragma once

// What the two ends of a call agreed to send each other (SDP offer and answer, RFC 3264), and the
// media components of TS 29.514 V19 that ask the PCF for its QoS.
//
// DISCLOSED, simplified:
//   * IPv4 and media over UDP only; anything else is left to the default QoS flow.
//   * No "codecs" (CodecData) and no RTCP bandwidth: the PCF's operator policy sets the bit rates.

#include <nlohmann/json.hpp>

#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>

#include "ims_sip/dialog.hpp"

namespace pcscf {

// The session description in a message, if it carries one.
std::optional<std::string> sdp_of(const resip::SipMessage& message);

// Follows the offers and answers of one dialog.
class MediaExchange {
public:
    using Party = ims_sip::Dialog::Party;

    // A request from `sender`. Returns the offer in it: response() needs that for the answer.
    std::optional<std::string> request(const resip::SipMessage& message, Party sender);
    // A response from `responder` to a request that carried `offer`, or none.
    void response(const resip::SipMessage& message,
                  Party responder,
                  const std::optional<std::string>& offer);

    struct Agreed {
        std::string caller;
        std::string callee;
    };
    std::optional<Agreed> take(); // what was agreed since the last call

private:
    struct Offer {
        Party from;
        std::string sdp;
    };
    void agree(const std::string& offer, Party answerer, std::string answer);
    std::optional<Offer> open_; // made in a response: the answer comes in PRACK or ACK
    std::optional<Agreed> agreed_;
};

// The "medComponents" map (MediaComponent): one entry per "m=" line that both ends describe, named
// by its position. A refused one (port 0) has the flow status REMOVED. An entry without
// "medSubComps" has no usable address (on hold with 0.0.0.0). Empty if a description is not
// understood.
nlohmann::json media_components(const std::string& ue_sdp,
                                const std::string& remote_sdp,
                                const std::string& ue_ipv4);

// For a new application session: without what is REMOVED or has no flows.
nlohmann::json only_active(const nlohmann::json& components);

} // namespace pcscf
