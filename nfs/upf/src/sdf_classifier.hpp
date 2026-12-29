#pragma once

// ADR-0745 (UPF part): service data flow PDRs inside one PDU session -- the IMS voice media PDRs
// the SMF installs next to the session's default PDR.
//
// TS 29.244 V19.6.0:
//  - 5.2.1: the UP function looks up the PDR "with the highest precedence among all PDRs" whose
//    PDI matches; a lower Precedence value is a higher precedence (8.2.11). The session's default
//    PDR has no SDF filter and matches every packet of the session, so an SDF PDR is only ever
//    selected when its precedence is higher (its value lower) than the default PDR's.
//  - 8.2.5: an SDF Filter's Flow Description; pfcp_core::parse_ip_filter_rule reads it and
//    matches_uplink / matches_downlink apply it (the filter is written as for downlink).
//  - 8.2.3: CH with CHID -- the PDRs of one request with the same CHOOSE ID get the same F-TEID,
//    which is how the voice PDR shares the session's N3 tunnel.
//  - 7.5.2.2 / 7.5.2.4 / 7.5.2.5: Create PDR, Create URR, Create QER (all may repeat).
//
// This module is pure logic (no socket, no BPF) so it is unit-testable; nfs/upf/src/datapath.cpp
// consults it on the userspace packet paths.
//
// What it does: classify an IPv4 packet of a session to an SDF PDR, count its octets against
// that PDR's URR (threshold and quota, reported once each, as upf::usage::Meter does for the
// session URR), hand back the PDR's QER QFI for the downlink PDU Session Container, and say when
// the PDR's QER has the gate of that direction closed (8.2.7 Gate Status: the packet is dropped
// and not counted -- the SMF closes both gates of a flow charged online without granted units).
// ADR-0879: it also has the token buckets of the SDF QERs' Maximum Bitrates.
// What it does not do (disclosed in ADR-0745): reserve anything for a GBR; match IPv6
// packets, ToS/traffic class, SPI or flow label; match non-first IP fragments by port.

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "packets_under_way.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/sdf_filter.hpp"
#include "pfcp_core/session_ies.hpp"
#include "rate_limiter.hpp"
#include "usage_meter.hpp"

namespace upf::sdf {

// ---- PFCP side ---------------------------------------------------------------------------------

// Every IE of `type` at this level, in order (Create PDR, Create URR and Create QER repeat).
std::vector<const pfcp_core::Ie*> find_all(const std::vector<pfcp_core::Ie>& ies,
                                           pfcp_core::IeType type);

// The parts of one Create PDR (7.5.2.2) this UPF uses.
struct ParsedPdr {
    std::uint16_t pdr_id = 0;
    std::uint32_t precedence = 0;
    std::optional<pfcp_core::InterfaceValue> source_interface;
    bool f_teid_choose = false;                   // CH set: the UP function allocates the F-TEID
    std::optional<std::uint8_t> choose_id;        // CHID
    std::optional<std::uint8_t> traffic_endpoint; // ADR-0883: instead of the F-TEID
    std::optional<pfcp_core::UeIpAddress> ue_ip;
    std::vector<std::string> flow_descriptions; // one per SDF Filter IE with FD
    std::optional<std::uint8_t> qfi;            // PDI QFI
    std::optional<std::uint32_t> far_id;
    std::optional<std::uint32_t> urr_id; // the first URR ID (one per PDR here)
    std::optional<std::uint32_t> qer_id; // the first QER ID
    bool more_qers = false;              // ADR-0878: a second one, the session's
};
// std::nullopt when the grouped IE does not decode or lacks the mandatory PDR ID, Precedence or
// PDI (7.5.2.2-1), or an SDF Filter does not decode.
std::optional<ParsedPdr> parse_create_pdr(const std::vector<std::uint8_t>& value);

// The addresses of a UE IP Address IE.
pfcp_core::UeAddresses addresses_of(const pfcp_core::UeIpAddress& ue_ip);

struct UrrLimits {
    std::uint32_t urr_id = 0;
    std::uint64_t volume_threshold = 0;
    std::uint64_t volume_quota = 0;
    // ADR-0806: false when the IE carried neither Volume Threshold nor Volume Quota (an Update
    // URR then leaves the volume limits as they are; a Create URR has none).
    bool volume_present = true;
    // ADR-0806: Measurement Method DURAT (absent IE: not changed / not measured), Time Threshold,
    // Time Quota and Inactivity Detection Time, each as present in the IE.
    std::optional<bool> measure_duration;
    std::optional<std::uint32_t> time_threshold_s;
    std::optional<std::uint32_t> time_quota_s;
    std::optional<std::uint32_t> inactivity_detection_s;
};
// The meters' value for a Volume Quota IE. They have 0 for "not provisioned", and no packet passes
// a quota of 0 (5.2.2.3.1), nor one of 1 octet.
std::uint64_t quota_octets(std::uint64_t provisioned);
// Create URR (7.5.2.4) or Update URR (7.5.4.4): URR ID, the Volume Threshold and Volume Quota
// totals this UPF meters and (ADR-0806) the time part; std::nullopt without a URR ID or with an
// IE that does not decode. An absent Volume Threshold or Volume Quota is 0, not provisioned
// (ADR-0806: a URR may measure duration alone).
std::optional<UrrLimits> parse_urr_limits(const std::vector<std::uint8_t>& value);

struct QerInfo {
    std::uint32_t qer_id = 0;
    std::optional<std::uint8_t> qfi;
    std::optional<pfcp_core::GateStatus> gate; // 8.2.7
    std::optional<pfcp_core::Mbr> mbr;         // 8.2.8, 0 is no limit
};
// Create QER (7.5.2.5) or Update QER (7.5.4.5): QER ID, QFI, Gate Status and Maximum Bitrate;
// std::nullopt without a QER ID or with a Gate Status or Maximum Bitrate that does not decode.
std::optional<QerInfo> parse_qer(const std::vector<std::uint8_t>& value);

// ---- Packet side -------------------------------------------------------------------------------

// The 5-tuple of an IPv4 or IPv6 packet (ports for TCP 6 / UDP 17 / SCTP 132 when the packet is the
// first fragment and long enough, else 0); std::nullopt when it is neither with a complete header.
// IPv6: the protocol is that of the header after the extension headers of RFC 8200 4 and AH; when
// they run past the end of the packet, the last one named.
std::optional<pfcp_core::PacketFiveTuple> five_tuple(std::span<const std::uint8_t> packet);

struct Rule {
    std::uint16_t pdr_id = 0;
    std::uint32_t precedence = 0;
    bool uplink = true; // source interface Access (else Core: downlink)
    std::vector<pfcp_core::IpFilterRule> filters;
    std::vector<std::string> flow_descriptions; // the text of each filter
    // ADR-0942: where the session counts each filter's traffic; the Classifier fills it.
    std::vector<std::optional<std::uint32_t>> flows;
    std::optional<std::uint32_t> urr_id;
    std::optional<std::uint32_t> qer_id;
    std::optional<std::uint32_t> far_id;
    // ADR-0878: the PDR names the session QER too, so the flow is part of the Session-AMBR (TS
    // 23.501 5.7.2.6: all but GBR flows are).
    bool session_qer_too = false;
};
// The SDF rule of a parsed PDR: std::nullopt when it has no SDF filter (the session's default
// PDR), a source interface other than Access/Core, or a flow description outside
// pfcp_core::parse_ip_filter_rule's subset.
std::optional<Rule> rule_from(const ParsedPdr& pdr);

struct Match {
    std::uint16_t pdr_id = 0;
    std::optional<std::uint32_t> urr_id;
    std::optional<std::uint8_t> qfi; // the PDR's QER QFI, when the QER carried one
    bool gate_closed = false;        // the PDR's QER closes this direction: drop, do not count
    // ADR-0846: the PDR names a QER of its own, so the session QER's Maximum Bitrate (the
    // Session-AMBR) does not apply to the packet.
    bool own_qer = false;
    std::optional<std::uint32_t> qer_id; // that QER, for within_mbr
    std::optional<std::uint32_t> far_id;
    std::optional<std::uint32_t> flow; // ADR-0942, for count_flow
};

struct Crossing {
    std::uint32_t urr_id = 0;
    usage::Volumes volumes;
    bool quota_exhausted = false; // VOLQU
    // ADR-0806: as upf::usage::Crossing.
    bool volume_threshold = false;
    bool time_threshold = false;
    bool time_quota = false;
    std::optional<std::uint32_t> duration_s;
};

// The SDF PDRs of one PFCP request with their QERs and URRs.
struct NewFlows {
    std::vector<Rule> rules;
    std::vector<QerInfo> qers;
    std::vector<UrrLimits> urrs;
};

class Classifier {
public:
    // ADR-0803: how the SDF URRs report (as upf::usage::Meter); set once at start-up.
    void set_reporting_mode(usage::ReportingMode mode);
    // The session's default PDR precedence: an SDF rule only matches when its precedence value
    // is lower. Without it every SDF rule is considered.
    void set_default_precedence(std::uint32_t teid, std::uint32_t precedence);
    void set_ue(std::uint32_t teid, const pfcp_core::UeAddresses& ue);
    // ADR-0883: the Traffic Endpoint IDs that mean this F-TEID.
    void set_endpoint(std::uint32_t teid, std::uint8_t endpoint_id);
    bool has_endpoint(std::uint32_t teid, std::uint8_t endpoint_id) const;
    // ADR-0881: whether an uplink packet matches the UE IP Address in the session's PDR (TS 29.244
    // 8.2.62, S/D = 0): its source is the UE's IPv4 address or in its /64. True without addresses.
    bool from_ue(std::uint32_t teid, std::span<const std::uint8_t> packet) const;
    // ADR-0964: all at once for the datapath's threads: no packet finds a rule whose URR or gate is
    // not there yet. Such a packet was forwarded uncounted, and through a closed gate.
    void install(std::uint32_t teid, NewFlows flows);
    // Replaces a rule with the same PDR ID.
    void add_rule(std::uint32_t teid, Rule rule);
    // An SDF PDR's QER (Create QER): its QFI and gates (absent Gate Status: both open).
    void set_qer(std::uint32_t teid, const QerInfo& qer);
    // Update QER: the fields present replace the stored ones. False when the session has no such
    // SDF QER.
    bool update_qer(std::uint32_t teid, const QerInfo& qer);
    bool has_qer(std::uint32_t teid, std::uint32_t qer_id) const;
    // ADR-0879, TS 23.501 5.7.1.8: "The MBR is enforced in the UPF". False when a packet of the
    // flow is over its QER's Maximum Bitrate. `now_ns` as RateLimiter::allow.
    bool within_mbr(std::uint32_t teid,
                    std::uint32_t qer_id,
                    bool uplink,
                    std::uint64_t octets,
                    std::uint64_t now_ns);
    // The datapath's threads, around classify() and admit() of one packet.
    PacketsUnderWay& packets() { return packets_; }
    void add_urr(std::uint32_t teid, const UrrLimits& limits);
    // False when the session has no such SDF URR.
    bool update_urr(std::uint32_t teid, const UrrLimits& limits);
    bool has_urr(std::uint32_t teid, std::uint32_t urr_id) const;
    bool has_rules(std::uint32_t teid) const;

    // Remove PDR / QER / URR (7.5.4.6, 7.5.4.9, 7.5.4.8). False (nullopt) when the session has no
    // such SDF PDR, QER or URR. Removing a URR gives its final usage, as remove() does.
    bool remove_rule(std::uint32_t teid, std::uint16_t pdr_id);
    bool remove_qer(std::uint32_t teid, std::uint32_t qer_id);
    std::optional<usage::Volumes> remove_urr(std::uint32_t teid, std::uint32_t urr_id);

    // The highest-precedence SDF rule of the session matching the packet, if any.
    std::optional<Match>
    classify(std::uint32_t teid, std::span<const std::uint8_t> packet, bool uplink) const;

    // ADR-0891: a packet of the flow about to be forwarded, as upf::usage::Meter. Without the URR
    // it is not measured and may go.
    struct Admission {
        bool forward = true;
        std::optional<Crossing> crossing;
    };
    Admission admit(std::uint32_t teid, std::uint32_t urr_id, bool uplink, std::uint64_t octets);
    void give_back(std::uint32_t teid, std::uint32_t urr_id, bool uplink, std::uint64_t octets);

    // ADR-0942: what the UPF tells the NWDAF, no part of charging. The octets forwarded per flow
    // description, uplink and downlink of the same text together, and those of the session that an
    // SDF URR counted instead of the session's. Both only grow while the session lasts, also when
    // a rule or its URR goes; count_flow(..., false) takes back a packet not forwarded after all.
    // At most kMaxFlows descriptions: then one without a rule makes room, or the new one is counted
    // in the session only.
    static constexpr std::size_t kMaxFlows = 256;
    void count_flow(
        std::uint32_t teid, const Match& match, bool uplink, std::uint64_t octets, bool add = true);
    usage::Volumes own_urr_volumes(std::uint32_t teid) const;
    std::vector<std::pair<std::string, usage::Volumes>> flow_volumes(std::uint32_t teid) const;

    // ADR-0806: every SDF URR that measures duration, checked against its time threshold and
    // quota with no packet (a time crossing needs none); the datapath calls this on its tick.
    std::vector<std::pair<std::uint32_t, Crossing>> check_time();
    // ADR-0806: per SDF URR that measures duration, the Duration Measurement the Session Deletion
    // Response reports; read before remove().
    std::vector<std::pair<std::uint32_t, std::uint32_t>> final_durations(std::uint32_t teid) const;
    // ADR-0806 with ADR-0837: the same for one URR, read before remove_urr() when a call's flow
    // goes; nullopt when the URR does not measure duration (or does not exist).
    std::optional<std::uint32_t> final_duration(std::uint32_t teid, std::uint32_t urr_id) const;
    // Tests: the clock the classifier reads (default: usage::now_ms()).
    void set_clock(std::uint64_t (*clock)());
    // Per SDF URR volumes since each URR was created, in URR ID order.
    std::vector<std::pair<std::uint32_t, usage::Volumes>> volumes(std::uint32_t teid) const;
    // Session Deletion: per SDF URR, what the Deletion Response reports (ADR-0803: all of it, or
    // since the last report), and forgets the session.
    std::vector<std::pair<std::uint32_t, usage::Volumes>> remove(std::uint32_t teid);

private:
    struct Urr {
        UrrLimits limits;
        usage::UrrReporting reporting;
        usage::Volumes used;
    };
    struct Session {
        std::optional<std::uint32_t> default_precedence;
        pfcp_core::UeAddresses ue;
        std::set<std::uint8_t> endpoints;
        std::vector<Rule> rules; // ascending precedence value
        std::map<std::uint32_t, QerInfo> qers;
        std::map<std::uint32_t, Urr> urrs;
        std::vector<std::pair<std::string, usage::Volumes>> flows; // ADR-0942
        usage::Volumes own_urrs;
    };
    static std::optional<std::uint32_t> flow_of(Session& session, const std::string& description);
    // The callers hold mutex_.
    void add_rule_locked(std::uint32_t teid, Rule rule);
    void set_qer_locked(std::uint32_t teid, const QerInfo& qer);
    void add_urr_locked(std::uint32_t teid, const UrrLimits& limits);

    mutable std::mutex mutex_;
    usage::ReportingMode mode_ = usage::ReportingMode::Cumulative;
    std::unordered_map<std::uint32_t, Session> sessions_;
    std::uint64_t (*clock_)() = &usage::now_ms;
    RateLimiter flow_mbr_; // ADR-0879, by flow_key(TEID, QER ID)
    PacketsUnderWay packets_;
};

// Applies a Session Modification Request's Remove PDR, Remove QER and Remove URR (7.5.4.6, 7.5.4.9,
// 7.5.4.8) to the session's SDF rules.
struct RemovedFlowRules {
    // ADR-0883: a datapath thread did not finish its packet in time; the usage may lack it.
    bool packet_still_under_way = false;
    std::vector<std::pair<std::uint32_t, usage::Volumes>> usage; // final, per removed URR
    // ADR-0806: the final Duration Measurement of each removed URR that measures duration.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> durations;
    bool other_qer = false;          // a Remove QER named no SDF QER: the session's own
    std::vector<std::string> errors; // PDRs and URRs that do not exist, or IEs without an ID
};
RemovedFlowRules remove_flow_rules(const std::vector<pfcp_core::Ie>& ies,
                                   std::uint32_t teid,
                                   Classifier& classifier);

} // namespace upf::sdf
