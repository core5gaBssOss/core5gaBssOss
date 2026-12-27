#pragma once

// ADR-0924: local offloading by an I-SMF (TS 23.548 6.10, TS 23.501 5.34.6). The I-SMF has an
// uplink classifier near the UE, and the EASDF tells it which sites the UE uses (N88a). What leaves
// there is still the anchor SMF's to decide and to charge: over N16a it sends the I-SMF PFCP
// messages with its rules, and gets the usage reports (TS 29.244 Annex D, TS 29.502 N4Information).
// These are those messages. Nothing here sends anything.
//
// Annex D has one message for the uplink classifier and one, with a DNAI, for the local anchor.
// Here one UPF is both, so the I-SMF merges them (D.1). The anchor's rules have IDs from 256 on.

#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tl/expected.hpp>
#include <vector>

#include "pfcp_core/header.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"

namespace smf::offload {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::uint32_t kFirstAnchorId = 256; // D.2.1

struct N4Message {
    pfcp_core::MessageType type{};
    std::string dnai; // empty: for the uplink classifier
    std::uint64_t seid = 0;
    std::uint32_t sequence_number = 0;
    Bytes ies;
};

// N4Information n4Info, n4InfoExt1 and so on, and the binary parts that they name.
void add_to(nlohmann::json& body,
            std::vector<sbi_core::multipart::Part>& parts,
            const std::vector<N4Message>& messages);
// Empty when the message has none. An error: one of them cannot be read.
tl::expected<std::vector<N4Message>, std::string> read_from(const std::string& content_type,
                                                            const std::string& text);

// The anchor. It treats the local anchor UPF as one more UPF of the session, and `ies` is what it
// would send that one in a Session Modification Request.
struct Anchor {
    std::array<std::uint8_t, 4> node{};
    std::uint64_t cp_seid = 0;
    pfcp_core::UeAddresses ue;
    std::string dnai;
    bool first = false; // nothing was sent before: Session Establishment Requests
};
// Empty: there is nothing in it for the I-SMF.
tl::expected<std::vector<N4Message>, std::string> rules_for_i_smf(const Anchor& anchor,
                                                                  const Bytes& ies);
std::vector<N4Message> deletion_for_i_smf(const std::string& dnai);
// The IEs of the answer as that UPF would give them, with the anchor's own IDs. nullopt: there is
// none for the local anchor.
std::optional<Bytes> answer_of_i_smf(const std::vector<N4Message>& answers);
// The same for the IEs of a Session Report Request.
std::optional<Bytes> report_of_i_smf(const Bytes& ies);
// The IEs of a Session Deletion Response made of the last Session Report Request of the I-SMF.
// nullopt: that had no report.
std::optional<Bytes> deletion_answer(const Bytes& last_report);

// The I-SMF: what it keeps of the anchor's rules, in its SM context.
struct Installed {
    std::vector<std::uint32_t> pdrs;
    std::vector<std::uint32_t> qers;
    std::vector<std::uint32_t> urrs;
    std::vector<std::uint32_t> gbr_qers;
    std::vector<std::string> flows; // the flow descriptions of the PDRs
};
nlohmann::json to_json(const Installed& installed);
Installed installed_from(const nlohmann::json& stored);
// The Session Modification Request for the uplink classifier's UPF (uplink_classifier.hpp) after
// these messages. `installed` is what is there then, if the UPF takes it.
tl::expected<Bytes, std::string> rules_for_upf(const std::vector<N4Message>& messages,
                                               const pfcp_core::UeAddresses& ue,
                                               Installed& installed);
// The answers to these messages. `upf` is what the UPF said: the IEs of its answer.
std::vector<N4Message> answers_to(const std::vector<N4Message>& messages,
                                  std::uint64_t anchor_seid,
                                  std::uint64_t up_seid,
                                  const std::array<std::uint8_t, 4>& node,
                                  bool accepted,
                                  const Bytes& upf);
// The Session Report Request with the usage reports of the UPF's answer to a modification.
Bytes last_report(const Bytes& upf);

} // namespace smf::offload
