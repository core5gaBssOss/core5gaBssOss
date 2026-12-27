#pragma once

// ADR-0922: a PDU session of two SMFs, over N16 (home-routed roaming, TS 23.502 4.3.2.2.2) or N16a
// (a UE outside the service area of its SMF, 4.23.5.1). The SMF where the UE is, the "serving" one
// here (V-SMF or I-SMF), has the AMF, the gNB and a UPF that passes packets on (relay_rules.hpp).
// The other, the "anchor" (H-SMF or SMF), has the UE's address, the policy, the charging and the
// UPF at the data network. These are the bodies between them, TS 29.502 Nsmf_PDUSession, and the
// N1 SM information in them (5.2.3.1, 6.1.6.4.4). Nothing here sends anything.

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "n2_sm_info.hpp"
#include "pcc_flows.hpp"
#include "uplink_classifier.hpp"

namespace smf::n16 {

using Bytes = std::vector<std::uint8_t>;

std::string base64(const Bytes& bytes);
std::optional<Bytes> from_base64(const std::string& text);

// The IEs after the header of a 5GSM message, in their order; each with its IEI and, when it has
// one, its length. nullopt: the last one is cut off. TS 24.007 11.2.4 gives the length of an IE
// that is not known.
struct Ie {
    std::uint8_t iei = 0;
    Bytes bytes;
};
std::optional<std::vector<Ie>> split_ies(const Bytes& ies);

// TS 29.502 TunnelInfo: the address, and the TEID as eight hexadecimal digits.
nlohmann::json tunnel_info(const smf::ulcl::Tunnel& tunnel);
std::optional<smf::ulcl::Tunnel>
tunnel_from(const std::optional<sbi_gen::TunnelInfo_Nsmf_PDUSession>& info);

// What the PDU SESSION ESTABLISHMENT REQUEST (TS 24.501 8.3.1) of a UE says.
struct UeRequest {
    std::uint8_t pdu_session_id = 0;
    std::uint8_t pti = 0;
    std::uint8_t max_rate_uplink = 0; // Integrity protection maximum data rate, 9.11.4.7
    std::uint8_t max_rate_downlink = 0;
    bool always_on = false;
    Bytes n1_info; // n1SmInfoFromUe: the message type, then the IEs that the anchor reads
};
std::optional<UeRequest> read_request(const Bytes& establishment_request);
// The same message again, for the anchor, whose session set-up starts from one.
Bytes establishment_request(std::uint8_t pdu_session_id, const Bytes& n1_info);

// PduSessionCreateData from what the AMF asked for. `uri` is the serving SMF's own resource, where
// the anchor sends its requests; `home_routed` tells the V-SMF from the I-SMF.
struct Serving {
    std::string nf_instance_id;
    std::string uri;
    smf::ulcl::Tunnel tunnel; // of its UPF, for packets from the anchor's
    bool home_routed = false;
};
nlohmann::json create_data(const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked,
                           const Serving& serving,
                           const UeRequest& request);

// The QoS flows as both SMFs tell each other.
struct Flow {
    smf::n2::QosFlowSetup qos;
    Bytes rules; // TS 24.501 9.11.4.13 from octet 4
    Bytes description;
    bool default_rule = false;
};
nlohmann::json flow_item(const Flow& flow, bool to_set_up);
// nullopt: an item cannot be read. An item without qosFlowProfile has the 5QI 0.
std::optional<std::vector<Flow>> flows_from(const nlohmann::json& items);

// PduSessionCreatedData for the serving SMF, from the PDU SESSION ESTABLISHMENT ACCEPT that this
// SMF would send itself. `n1_info` gets what belongs into n1SmInfoToUe.
struct Anchor {
    std::string nf_instance_id;
    smf::ulcl::Tunnel tunnel; // of its UPF, for packets from the serving one's
    bool home_routed = false;
};
std::optional<nlohmann::json> created_data(const Bytes& accept,
                                           const std::vector<smf::n2::QosFlowSetup>& flows,
                                           const std::string& ambr_uplink,
                                           const std::string& ambr_downlink,
                                           const std::string& ue_ipv6_prefix,
                                           const Anchor& anchor,
                                           Bytes& n1_info);

// What the serving SMF needs from that answer.
struct Created {
    smf::ulcl::Tunnel anchor;
    std::string pdu_session_type; // as in the body
    std::string ambr_uplink;
    std::string ambr_downlink;
    std::vector<Flow> flows; // the one with the default rule first
    Bytes accept;            // the PDU SESSION ESTABLISHMENT ACCEPT for the UE
};
tl::expected<Created, std::string> read_created(const sbi_gen::PduSessionCreatedData& created,
                                                const Bytes& n1_info,
                                                const UeRequest& request);

// SmContext, what another serving SMF needs to take the session over (N38): `api` is the resource
// of the session at the anchor.
nlohmann::json sm_context(const sbi_gen::SmContextCreateData_Nsmf_PDUSession& asked,
                          const Created& created,
                          const sbi_gen::PduSessionCreatedData& from_anchor,
                          const std::string& resource,
                          bool home_routed);
struct TakenOver {
    smf::ulcl::Tunnel anchor;
    std::string resource; // at the anchor
    bool home_routed = false;
    std::vector<Flow> flows; // the one with the default rule first
};
tl::expected<TakenOver, std::string> read_sm_context(const nlohmann::json& sm_context);
// A modification of the anchor in the qosFlowsList of an SmContext. `taken` are the QFIs that the
// AN took.
void update_flows(nlohmann::json& sm_context,
                  const sbi_gen::VsmfUpdateData& update,
                  const std::vector<std::uint8_t>& taken);

// VsmfUpdateData of a network-requested modification, and the same as the messages for the UE and
// the AN.
nlohmann::json modification(const std::vector<smf::pcc::SdfFlow>& added,
                            const std::vector<smf::pcc::SdfFlow>& new_rates,
                            const std::vector<smf::pcc::SdfFlow>& released);
struct Modification {
    std::vector<smf::n2::QosFlowSetup> flows;
    std::vector<std::uint8_t> released_qfis;
    Bytes command; // PDU SESSION MODIFICATION COMMAND
};
std::optional<Modification> read_modification(const sbi_gen::VsmfUpdateData& update,
                                              const Bytes& n1_info,
                                              std::uint8_t pdu_session_id);

// n1smCause: the 5GSM cause as two hexadecimal digits.
std::string sm_cause_text(std::uint8_t cause);
std::optional<std::uint8_t> sm_cause_from(const std::optional<std::string>& text);

// The QoS flows in the SM context of the serving SMF.
nlohmann::json to_json(const std::vector<smf::n2::QosFlowSetup>& flows);
std::vector<smf::n2::QosFlowSetup> flows_from_context(const nlohmann::json& stored);

// The answers of the gNB and of the UE that a request of the anchor waits for. The waiting takes a
// thread of the server that also has to bring the answers, so only so many wait at once.
class Answers {
public:
    struct Answer {
        std::vector<long> accepted_qfis;
        std::vector<long> failed_qfis;
        bool refused = false; // everything
    };

    explicit Answers(std::size_t most_waiting) : free_(most_waiting) {}

    // False: too many wait, or one for this session already.
    bool expect(const std::string& ref);
    // Waits for the answer of an expected one, and expects it no more. nullopt: none in time.
    std::optional<Answer> wait(const std::string& ref, std::chrono::milliseconds within);
    // False when nobody waits.
    bool arrived(const std::string& ref, Answer answer);

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, std::optional<Answer>> expected_;
    std::size_t free_;
};

// The anchor's sessions by subscriber and PDU session ID: a new request for one that is there
// replaces it (TS 29.502 5.2.2.7.1).
class Sessions {
public:
    // The one that was there.
    std::optional<std::string>
    put(const std::string& supi, std::int64_t pdu_session_id, const std::string& ref);
    void remove(const std::string& supi, std::int64_t pdu_session_id, const std::string& ref);

private:
    std::mutex mutex_;
    std::map<std::pair<std::string, std::int64_t>, std::string> refs_;
};

} // namespace smf::n16
