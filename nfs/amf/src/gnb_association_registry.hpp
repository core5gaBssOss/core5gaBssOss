#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <ngap_core/sctp_socket.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Private to nfs/amf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule.
//
// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #100): the real, previously-missing
// architectural piece a genuine N2-based handover (HandoverRequired/.../HandoverNotify, TS 38.413
// §8.4.2-8.4.4) needs and PathSwitchRequest (ADR-0090) didn't. Every NGAP procedure this project
// handled before this one either stays on ONE already-open association (registration, NAS
// transport) or arrives on a brand-new association after the OLD one already closed
// (PathSwitchRequest, ngap_task.hpp's own header comment). Real N2 handover is different: AMF
// must relay between the SOURCE gNB's and TARGET gNB's own *simultaneously open* NG-C
// associations -- send HandoverRequest on the target's, receive HandoverRequestAcknowledge back
// on that same target association, then reply on the source's. `run_ngap_lifecycle`'s own
// pre-existing accept loop (ADR-0031: "Single-association handling, sequentially, on this same
// thread") cannot hold two associations open at once at all -- fixed alongside this registry (see
// ngap_task.cpp's own run_ngap_lifecycle: now one std::thread per accepted association).
//
// Keyed by a real, spec-derived gNB identity: the PER-encoded bytes of the real GlobalGNB-ID IE
// (PLMNIdentity + GNB-ID bit string, TS 38.413 §9.3.1.6) captured from that gNB's own real
// NGSetupRequest -- not an invented label. This lab's real, disclosed scope: only gNB
// (GlobalGNB-ID) is supported as a RAN node identity, matching every other NGAP handler in this
// file's own gNB-only scope; GlobalNgENB-ID/GlobalN3IWF-ID/TNGF/TWIF/W-AGF (the real ASN.1
// CHOICE's other arms) are not this project's access network and are rejected, not silently
// misparsed.
namespace amf::ngap {

// Who a gNB is and what it serves, from its NG SETUP REQUEST (ADR-0910).
struct RanNodeInfo {
    nlohmann::json id;                // TS 29.571 GlobalRanNodeId
    std::vector<nlohmann::json> tais; // TS 29.571 Tai, its Supported TA List
    // ADR-0932: {"tai": Tai, "slices": [Snssai]}, the TAI Slice Support Lists of the same list.
    std::vector<nlohmann::json> areas;
};

struct GnbAssociation {
    RanNodeInfo node;                        // does not change
    std::mutex send_mutex;                   // guards the socket too
    ngap_core::SctpSocket* socket = nullptr; // null once the association has closed

    // ADR-0882: the UEs (AMF-UE-NGAP-ID) whose HANDOVER REQUEST this gNB has not answered, and the
    // answer once it is there. Before, one place served the whole gNB: of two UEs going to it at
    // the same time, one got the other's answer.
    std::mutex reply_mutex;
    std::condition_variable reply_cv;
    std::map<std::uint64_t, std::optional<std::vector<std::uint8_t>>> replies;
};

class GnbAssociationRegistry {
public:
    // Real UPSERT -- a gNB reconnecting (fresh NGSetupRequest after an association drop) replaces
    // its prior, now-dead entry rather than being rejected as a duplicate.
    void register_gnb(const std::vector<std::uint8_t>& gnb_id,
                      ngap_core::SctpSocket* socket,
                      RanNodeInfo node = {});
    // Only when `socket` is still the gNB's association.
    void unregister_gnb(const std::vector<std::uint8_t>& gnb_id,
                        const ngap_core::SctpSocket* socket);

    // Sends `pdu_bytes` on the target gNB's live association, then blocks (up to `timeout`) for
    // deliver_reply_if_pending to be called by that association's own receiving thread. Returns
    // nullopt if the gNB isn't registered, the send fails, or the wait times out.
    std::optional<std::vector<std::uint8_t>>
    send_and_await_reply(const std::vector<std::uint8_t>& gnb_id,
                         std::uint64_t amf_ue_id,
                         const std::vector<std::uint8_t>& pdu_bytes,
                         std::chrono::milliseconds timeout);

    // Called by a registered gNB's own receiving thread when it decodes a PDU that looks like a
    // reply to an outstanding relay (HandoverRequestAcknowledge/HandoverFailure). Returns true if
    // a waiter consumed it (caller should NOT also dispatch it through the normal handler path);
    // false if no relay was outstanding for this gNB (caller dispatches normally, or warns).
    bool deliver_reply_if_pending(const std::vector<std::uint8_t>& gnb_id,
                                  std::uint64_t amf_ue_id,
                                  std::vector<std::uint8_t> reply_bytes);

    // Fire-and-forget send (no reply expected) on a registered gNB's live association -- used to
    // relay HandoverCommand/HandoverPreparationFailure back to the SOURCE gNB from whatever
    // thread is handling the TARGET's HandoverRequestAcknowledge. Returns false if the gNB isn't
    // registered.
    bool send(const std::vector<std::uint8_t>& gnb_id, const std::vector<std::uint8_t>& pdu_bytes);

    // ADR-0656: sends `pdu_bytes` on every registered gNB's live association (the NGAP Paging of TS
    // 23.502 4.2.3.3 step 4b) and returns how many it was sent to. The registry does not keep each
    // gNB's Supported TA List, so every gNB is paged; a gNB that serves none of the TAIs in the TAI
    // List for Paging pages no cell (TS 38.413 8.5.1.2). Disclosed in ADR-0656.
    std::size_t send_to_all(const std::vector<std::uint8_t>& pdu_bytes);

    // ADR-0910: the same to those that `wanted` picks. It is asked once about each gNB.
    std::size_t send_to(const std::function<bool(const RanNodeInfo&)>& wanted,
                        const std::vector<std::uint8_t>& pdu_bytes);

    // ADR-0932: the `areas` of all gNBs.
    std::vector<nlohmann::json> areas();

private:
    std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<GnbAssociation>> associations_;

    std::shared_ptr<GnbAssociation> find(const std::vector<std::uint8_t>& gnb_id);
};

} // namespace amf::ngap
