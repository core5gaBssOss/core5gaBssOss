#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// ADR-0660: the SMF part of the network triggered service request for downlink data (TS 23.502
// V19.9.0 4.2.3.3 steps 2a-3c) and of AN release (4.2.6 steps 5-7), plus the SMF answer to the
// UE's Service Request (4.2.3.2).
//
// Disclosed scope: buffering is in the UPF only (TS 23.501 5.8.3.2, "buffering in UPF"); the SMF
// never buffers. No BAR is created, so the UPF's buffer limits are its own. No Extended Buffering,
// no Paging Policy Differentiation (no DSCP / Paging Policy Indicator), no ARP-based re-invocation
// for a higher-priority QoS flow, and the "temporarily rejected" guard timer is not run: a
// temporary reject just leaves buffering on and the next Downlink Data Report tries again.
namespace smf::dl_paging {

// SM context keys this module reads and writes.
inline constexpr const char* kUpCnxStateKey = "upCnxState"; // TS29502 UpCnxState values
inline constexpr const char* kPagingPendingKey = "dlDataPagingPending";
inline constexpr const char* kUeUnreachableKey = "ueUnreachableForDlData";

// 4.2.6 step 6a, "AN or N3 UPF Tunnel Info to be removed, Buffering on": the IEs of the N4
// Session Modification Request. Update FAR (TS 29.244 V19.6.0 Table 7.5.4.3-1) for the downlink
// FAR (smf::kDlFarId) with Apply Action BUFF + NOCP (8.2.26), so the UPF buffers downlink packets
// and reports the first one (5.2.3.1). The FAR's forwarding parameters are left as they are; with
// BUFF set they are not used.
std::vector<std::uint8_t> build_buffering_on_ies();

// 4.2.3.3 step 3c, "indicate to the UPF to stop buffering DL data and discard the buffered data":
// Update FAR with Apply Action DROP.
std::vector<std::uint8_t> build_discard_ies();

// The PDR IDs of the Downlink Data Report in a PFCP Session Report Request's IEs (TS 29.244
// 7.5.8.1: Report Type with DLDR, and the Downlink Data Report IE, Table 7.5.8.2-1). nullopt when
// the request reports no downlink data or the report is malformed.
std::optional<std::vector<std::uint16_t>>
downlink_data_report_pdr_ids(const std::vector<std::uint8_t>& session_report_ies);

// Step 3a: whether this Downlink Data Report leads to Namf_Communication_N1N2MessageTransfer.
enum class Decision {
    kNotifyAmf,
    kAlreadyPaging,    // a transfer for this session is pending; the AMF is already paging
    kUeUnreachable,    // "The SMF does not contact the AMF: if the SMF had previously been
                       // notified that the UE is unreachable"
    kUserPlaneNotIdle, // the SMF never asked the UPF to buffer: nothing to page for
};
Decision decide(const nlohmann::json& sm_context);

// Step 3b: how the AMF answered (TS 29.518 V19.8.0 5.2.2.3.1, and the application errors of
// Table 6.1.7.3-1 for N1N2MessageTransfer).
enum class AmfAnswer {
    kAccepted,    // 200 N1_N2_TRANSFER_INITIATED or 202 ATTEMPTING_TO_REACH_UE
    kUnreachable, // 504 UE_NOT_REACHABLE / UE_NOT_RESPONDING, 403 UE_IN_NON_ALLOWED_AREA
    kTemporary,   // 409 HIGHER_PRIORITY_REQUEST_ONGOING / TEMPORARY_REJECT_*: keep buffering
    kFailed,      // anything else: keep buffering, the next report tries again
};
AmfAnswer classify_amf_answer(int status, const std::string& body);

// cp_seid (the SMF's F-SEID, the header SEID of a Session Report Request) -> smContextRef. Written
// on the HTTP/2 thread at establishment, read on the PFCP receive thread.
class SessionRefBySeid {
public:
    void put(std::uint64_t cp_seid, std::string sm_context_ref);
    std::optional<std::string> get(std::uint64_t cp_seid);
    void remove(std::uint64_t cp_seid);
    // Called after each put, by the thread that puts. Set it before there are sessions.
    void on_put(std::function<void(std::uint64_t cp_seid)> then) { then_ = std::move(then); }

private:
    std::function<void(std::uint64_t)> then_;
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, std::string> refs_;
};

} // namespace smf::dl_paging
