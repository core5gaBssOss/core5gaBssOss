#include "media.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cctype>
#include <resip/stack/SdpContents.hxx>
#include <utility>

namespace pcscf {
namespace {

using nlohmann::json;
using Medium = resip::SdpContents::Session::Medium;

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

bool is_ipv4(const std::string& address) {
    in_addr out{};
    return inet_pton(AF_INET, address.c_str(), &out) == 1;
}

// TS 29.514 MediaType.
std::string media_type(std::string name) {
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return std::toupper(c); });
    constexpr std::array<const char*, 7> kKnown{
        "AUDIO", "VIDEO", "DATA", "APPLICATION", "CONTROL", "TEXT", "MESSAGE"};
    return std::ranges::find(kKnown, name) != kKnown.end() ? name : "OTHER";
}

bool over_udp(const Medium& medium) {
    const auto protocol = text(medium.protocol());
    return protocol.starts_with("RTP/") || protocol.starts_with("UDP") || protocol == "udptl";
}

std::string address_of(const Medium& medium) {
    const auto connections = medium.getConnections();
    return connections.empty() ? "" : text(connections.front().getAddress());
}

bool sends(const Medium& medium) { // RFC 4566 6: sendrecv unless it says otherwise
    return !medium.exists("recvonly") && !medium.exists("inactive");
}
bool receives(const Medium& medium) {
    return !medium.exists("sendonly") && !medium.exists("inactive") &&
           address_of(medium) != "0.0.0.0";
}

// The flow towards each end, by the only port an SDP names: the one it receives at.
json flow(int number,
          const std::string& ue,
          unsigned long ue_port,
          const std::string& remote,
          unsigned long remote_port) {
    // IPFilterRule (RFC 6733 4.3.1): "out" goes to the UE, "in" comes from it; 17 is UDP.
    return {
        {"fNum", number},
        {"fStatus", "ENABLED"},
        {"fDescs",
         json::array(
             {"permit out 17 from " + remote + " to " + ue + " " + std::to_string(ue_port),
              "permit in 17 from " + ue + " to " + remote + " " + std::to_string(remote_port)})}};
}

std::optional<std::string> bandwidth(const Medium& medium) {
    for (const auto& b : medium.bandwidths()) {
        if (b.modifier() == "AS") {
            return std::to_string(b.kbPerSecond()) + " Kbps";
        }
    }
    return std::nullopt;
}

unsigned long rtcp_port(const Medium& medium) {
    return static_cast<unsigned long>(std::max(medium.firstRtcpPort(), 0));
}

json component(int number, const Medium& ue, const Medium& remote, const std::string& ue_ipv4) {
    json out{{"medCompN", number}, {"medType", media_type(text(ue.name()))}};
    if (ue.port() == 0 || remote.port() == 0) {
        out["fStatus"] = "REMOVED";
        return out;
    }
    const bool uplink = sends(ue) && receives(remote);
    const bool downlink = sends(remote) && receives(ue);
    out["fStatus"] = uplink && downlink ? "ENABLED"
                     : uplink           ? "ENABLED-UPLINK"
                     : downlink         ? "ENABLED-DOWNLINK"
                                        : "DISABLED";
    if (const auto b = bandwidth(ue)) {
        out["marBwDl"] = *b;
    }
    if (const auto b = bandwidth(remote)) {
        out["marBwUl"] = *b;
    }
    // The UE's address is the one it registered from, whatever its SDP says: only that one is in
    // its PDU session.
    const auto address = address_of(remote);
    if (!over_udp(ue) || !over_udp(remote) || !is_ipv4(address) || address == "0.0.0.0" ||
        !is_ipv4(ue_ipv4)) {
        return out;
    }
    auto& flows = out["medSubComps"];
    flows["1"] = flow(1,
                      ue_ipv4,
                      static_cast<unsigned long>(ue.port()),
                      address,
                      static_cast<unsigned long>(remote.port()));
    if (text(ue.protocol()).starts_with("RTP/")) {
        if (ue.exists("rtcp-mux") && remote.exists("rtcp-mux")) { // RFC 5761
            flows["2"] = {{"fNum", 2}, {"fStatus", "REMOVED"}};
        } else {
            flows["2"] = flow(2, ue_ipv4, rtcp_port(ue), address, rtcp_port(remote));
            flows["2"]["flowUsage"] = "RTCP";
        }
    }
    return out;
}

} // namespace

std::optional<std::string> sdp_of(const resip::SipMessage& message) {
    if (!message.exists(resip::h_ContentType) ||
        !isEqualNoCase(message.header(resip::h_ContentType).type(), "application") ||
        !isEqualNoCase(message.header(resip::h_ContentType).subType(), "sdp")) {
        return std::nullopt;
    }
    const auto* contents = message.getContents();
    if (contents == nullptr) {
        return std::nullopt;
    }
    return text(contents->getBodyData());
}

void MediaExchange::agree(const std::string& offer, Party answerer, std::string answer) {
    agreed_ = answerer == Party::kCallee ? Agreed{offer, std::move(answer)}
                                         : Agreed{std::move(answer), offer};
}

std::optional<std::string> MediaExchange::request(const resip::SipMessage& message, Party sender) {
    auto sdp = sdp_of(message);
    if (!sdp) {
        return std::nullopt;
    }
    if ((message.method() == resip::ACK || message.method() == resip::PRACK) && open_ &&
        open_->from != sender) {
        agree(std::exchange(open_, std::nullopt)->sdp, sender, *std::move(sdp));
        return std::nullopt;
    }
    return message.method() == resip::ACK ? std::nullopt : sdp;
}

void MediaExchange::response(const resip::SipMessage& message,
                             Party responder,
                             const std::optional<std::string>& offer) {
    const int code = message.header(resip::h_StatusLine).statusCode();
    if (code <= 100 || code >= 300) {
        return; // a refused offer changes nothing (RFC 3264 8)
    }
    auto sdp = sdp_of(message);
    if (!sdp) {
        return;
    }
    if (offer) {
        agree(*offer, responder, *std::move(sdp));
    } else {
        open_ = Offer{responder, *std::move(sdp)};
    }
}

std::optional<MediaExchange::Agreed> MediaExchange::take() {
    return std::exchange(agreed_, std::nullopt);
}

json media_components(const std::string& ue_sdp,
                      const std::string& remote_sdp,
                      const std::string& ue_ipv4) {
    auto out = json::object();
    try {
        const resip::Mime type("application", "sdp");
        const resip::HeaderFieldValue ue_text(ue_sdp.data(),
                                              static_cast<unsigned int>(ue_sdp.size()));
        const resip::HeaderFieldValue remote_text(remote_sdp.data(),
                                                  static_cast<unsigned int>(remote_sdp.size()));
        const resip::SdpContents ue(ue_text, type);
        const resip::SdpContents remote(remote_text, type);
        const auto& ours = ue.session().media();
        const auto& theirs = remote.session().media();
        int number = 0;
        for (auto a = ours.begin(), b = theirs.begin(); a != ours.end() && b != theirs.end();
             ++a, ++b) {
            ++number;
            out[std::to_string(number)] = component(number, *a, *b, ue_ipv4);
        }
    } catch (const resip::BaseException& error) {
        spdlog::warn("pcscf: SDP not understood: {}", error.getMessage().c_str());
        return json::object();
    }
    return out;
}

json only_active(const json& components) {
    auto out = json::object();
    const auto removed = [](const json& item) {
        return item.value("fStatus", std::string{}) == "REMOVED";
    };
    for (const auto& [key, component] : components.items()) {
        if (removed(component) || !component.contains("medSubComps")) {
            continue;
        }
        auto kept = component;
        for (const auto& [number, sub] : component.at("medSubComps").items()) {
            if (removed(sub)) {
                kept["medSubComps"].erase(number);
            }
        }
        out[key] = std::move(kept);
    }
    return out;
}

} // namespace pcscf
