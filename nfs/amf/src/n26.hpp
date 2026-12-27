#pragma once

// ADR-0930, N26: a phone goes from 5G to 4G or back in idle mode, and the AMF and the MME hand over
// who it is and the keys (TS 23.502 V19 4.11.1.3.2, 4.11.1.3.3; TS 33.501 8.2, 8.5, 8.6; TS 29.274
// V19.6.0 7.3.5 to 7.3.7). GTPv2-C over UDP. PDU sessions stay behind: the SMF is no PGW-C.

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tl/expected.hpp>
#include <vector>

#include "gtpv2c_core/message.hpp"
#include "gtpv2c_core/mm_context.hpp"
#include "nas_algorithm_selection.hpp"
#include "ue_context_transfer.hpp"

namespace amf {

// TS 23.003 2.10.2: how a GUAMI and a GUMMEI are written in each other's identities.
struct MmeId {
    std::uint16_t group_id = 0;
    std::uint8_t code = 0;
    auto operator<=>(const MmeId&) const = default;
};
MmeId mme_id_of(std::uint8_t region_id, std::uint16_t set_id, std::uint8_t pointer);
// TS 24.008 10.5.1.13.
std::array<std::uint8_t, 3> plmn_octets(const std::string& mcc, const std::string& mnc);

// The `n26` setting.
struct N26Settings {
    struct Mme {
        gtpv2c::Ipv4 address{};
        std::uint16_t port = gtpv2c::kPort;
    };
    std::string bind_address; // empty: no N26
    std::uint16_t port = gtpv2c::kPort;
    gtpv2c::Ipv4 advertised{};
    std::chrono::milliseconds t3_response{1000}; // TS 29.274 7.6
    int n3_requests = 3;
    std::map<MmeId, Mme> mmes;
    NasAlgorithmPriority eps_algorithms; // for the phone in 4G; the identities are the same

    bool enabled() const { return !bind_address.empty(); }
};
tl::expected<N26Settings, std::string> parse_n26(const nlohmann::json& setting);

// 33.501 8.6.1 with A.14.1, and 8.6.2 with A.15.1.
gtpv2c::EpsMmContext mapped_eps_context(const UeSecurityContext& security,
                                        std::uint32_t uplink_count);
// The security of a phone from 4G, up to the SECURITY MODE COMMAND. The algorithms are the caller's
// to select: from the phone's capability, or from this default when the MME did not know it (8.2).
struct MappedFromEps {
    aka_crypto::Kamf kamf{};
    std::uint8_t ngksi = 0; // with bit 4 set: a mapped security context (TS 24.501 9.11.3.32)
    std::vector<std::uint8_t> ue_security_capability;
};
MappedFromEps mapped_from_eps(const gtpv2c::EpsMmContext& context);

class N26 {
public:
    // What the AMF answers an MME that asks for a phone of it, from its own thread.
    struct Phone {
        std::string imsi; // digits
        gtpv2c::EpsMmContext context;
    };
    struct Callbacks {
        std::function<tl::expected<Phone, gtpv2c::Cause>(const gtpv2c::Guti&,
                                                         const gtpv2c::CompleteRequest&)>
            give;
        // The MME has the phone now.
        std::function<void(const gtpv2c::Guti&)> moved;
    };
    // Throws std::runtime_error when the port cannot be opened.
    N26(N26Settings settings, std::array<std::uint8_t, 3> plmn, Callbacks callbacks);
    ~N26();
    N26(const N26&) = delete;
    N26& operator=(const N26&) = delete;

    bool knows(const MmeId& mme) const { return settings_.mmes.contains(mme); }
    const NasAlgorithmPriority& eps_algorithms() const { return settings_.eps_algorithms; }
    std::uint16_t port() const { return port_; }

    struct Answer {
        Phone phone;
        MmeId mme;
        std::uint32_t mme_teid = 0;
        std::uint32_t sequence = 0;
    };
    // Asks the MME of `guti` for the phone. `tau`: its TRACKING AREA UPDATE REQUEST, which the MME
    // verifies. Blocks for at most n3_requests * t3_response. The error is for the log.
    tl::expected<Answer, std::string> ask(const gtpv2c::Guti& guti, const gtpv2c::Bytes& tau);
    void acknowledge(const Answer& answer, bool accepted);

private:
    struct Peer {
        gtpv2c::Ipv4 address{};
        std::uint16_t port = 0;
        auto operator<=>(const Peer&) const = default;
    };
    struct Waiting {
        Peer from;
        std::optional<gtpv2c::Message> answer;
    };
    struct Given {
        gtpv2c::Bytes response; // for a request that comes again (7.6)
        gtpv2c::Guti guti;
        std::uint32_t teid = 0;
        bool accepted = false; // and not acknowledged yet
        int sent = 1;
        std::chrono::steady_clock::time_point next;
        std::chrono::steady_clock::time_point until;
    };

    void run();
    void handle(const Peer& from, const gtpv2c::Bytes& datagram);
    void send_again();
    void answer_request(const Peer& from, const gtpv2c::Message& request);
    void take_acknowledge(const Peer& from, const gtpv2c::Message& message);
    bool from_known_mme(const gtpv2c::Ipv4& address) const;
    void send(const Peer& to, const gtpv2c::Bytes& datagram);
    std::uint32_t fresh_teid();

    const N26Settings settings_;
    const std::array<std::uint8_t, 3> plmn_;
    const Callbacks callbacks_;
    int socket_ = -1;
    std::uint16_t port_ = 0;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::uint32_t next_sequence_ = 1;
    std::map<std::uint32_t, Waiting> waiting_;              // by sequence number
    std::map<std::pair<Peer, std::uint32_t>, Given> given_; // by MME and sequence number
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

} // namespace amf
