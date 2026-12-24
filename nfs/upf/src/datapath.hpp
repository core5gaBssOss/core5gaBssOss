#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

// Real eBPF/XDP GTP-U decapsulation datapath -- Phase 3 Stage 4 (docs/DECISIONS.md ADR-0043).
// Wraps: a veth pair (upf-n3 / upf-n3-peer, representing UPF's N3-facing interface -- no
// dedicated NIC exists in this lab, matching every other loopback/virtual-interface assumption
// already made throughout this project), a TUN device (upf-tun0, representing the DN/N6-facing
// egress a decapsulated T-PDU is delivered to), the compiled XDP program
// (nfs/upf/bpf/gtpu_decap.bpf.c, attached to upf-n3 in generic/SKB-mode XDP), and a background
// thread polling the program's BPF ring buffer, writing each decapsulated T-PDU to the TUN
// device via an ordinary write() syscall.
//
// Needs CAP_NET_ADMIN (veth/TUN interface creation) and CAP_BPF (loading/attaching the XDP
// program) -- this build does not attempt to gain them itself (no setuid, no capability-dropping
// logic); the operator grants them to the built binary (e.g. via setcap) before running it.
// Datapath::create() returns std::nullopt on any failure, including missing privileges, and the
// caller (main()) treats that as a disclosed, non-fatal degradation: PFCP control-plane
// signalling (Stages 1-3) works identically with or without a datapath, exactly as it did before
// this stage existed.

#include "downlink.hpp"
#include "measurements.hpp"
#include "n9.hpp"
#include "sdf_classifier.hpp"
#include "usage_meter.hpp"

namespace upf {

struct N6Config;

class Datapath {
public:
    // ADR-0050 Stage 2, ADR-0646: invoked whenever a session's measured volume, uplink (counted
    // in the kernel) plus downlink (counted in userspace, usage_meter.hpp), crosses a provisioned
    // URR's Volume Threshold or Volume Quota; quota_exhausted distinguishes which. Called on the
    // ring-buffer-polling thread or on the downlink thread, so it must be thread-safe; callers
    // needing more than quick, non-blocking work should hand off to their own thread.
    // ADR-0806: the crossing carries every Usage Report Trigger bit it raises (VOLTH/VOLQU and
    // TIMTH/TIMQU) and the Duration Measurement when the URR measures duration; a time crossing
    // can also be found on the ring-buffer thread's tick, with no packet.
    using UsageReportHandler =
        std::function<void(std::uint32_t teid, const usage::Crossing& crossing)>;

    // LI stage 4 (ADR-0484): invoked (same ring-buffer-polling thread as above) for every
    // decapsulated uplink T-PDU, not just ones a warrant targets -- filtering by TEID is the
    // CC-POI's job (nfs/upf/src/li_poi.hpp's on_packet(), a cheap no-op for a TEID with no active
    // task). `gtpu_packet` is the full GTP-U packet (8-octet header + T-PDU), reconstructed here
    // from the ring buffer record's `teid`/`length` -- bit-exact for every record this datapath
    // can produce, since the XDP program only ever forwards E/S/PN=0 (minimal-header) packets to
    // the ring buffer (see gtpu_decap.bpf.c's own header comment), the only case this
    // reconstruction handles.
    using PacketHandler =
        std::function<void(std::uint32_t teid, std::span<const std::uint8_t> gtpu_packet)>;

    static std::optional<Datapath> create(UsageReportHandler on_usage_report,
                                          PacketHandler on_packet = nullptr);

    // ADR-0854: N6, the side towards the data network: the MTU of the TUN device and the UE address
    // pools routed to it. False when one of them could not be set.
    static bool configure_n6(const N6Config& n6);

    Datapath(Datapath&& other) noexcept;
    Datapath& operator=(Datapath&& other) noexcept;
    Datapath(const Datapath&) = delete;
    Datapath& operator=(const Datapath&) = delete;
    ~Datapath();

    // Registers a TEID as belonging to a real uplink PDR -- called from run_pfcp_lifecycle
    // whenever Session Establishment (ADR-0042) allocates one. Returns false if the underlying
    // BPF map update fails.
    bool register_teid(std::uint32_t teid);

    // ADR-0050 Stage 2: provisions the real per-TEID URR state (Volume Threshold/Quota, both in
    // octets) the XDP program counts against -- called from run_pfcp_lifecycle whenever Session
    // Establishment (ADR-0050 Stage 1) parses a real Create URR out of the request. Returns false
    // if the underlying BPF map update fails.
    bool register_urr(std::uint32_t teid,
                      std::uint64_t volume_threshold_octets,
                      std::uint64_t volume_quota_octets);

    // ADR-0050 Stage 5: real Session Modification support -- pushes a re-authorized Volume
    // Threshold/Volume Quota for an ALREADY-registered URR. Unlike register_urr (which always
    // writes a fresh UrrState, zeroing total_octets and both report latches -- correct for a new
    // Create), this does a read-modify-write: total_octets is preserved (it's the real cumulative
    // session usage, TS 29.244's own convention this project already follows -- see
    // nfs/smf/src/main.cpp's own Stage 5 comment on why the new threshold/quota are computed
    // relative to it rather than a fresh baseline) and only the two one-shot report latches are
    // reset to 0, so a future crossing of the newly-provisioned (necessarily higher) values can
    // fire again. Returns false if no URR is currently registered for this TEID, or the underlying
    // BPF map operation fails.
    bool update_urr_thresholds(std::uint32_t teid,
                               std::uint64_t new_volume_threshold_octets,
                               std::uint64_t new_volume_quota_octets);

    // ADR-0071 (gap-closure Tier 1d): provisions real per-TEID QoS Enforcement Rule state (Gate
    // Status + Maximum Bitrate) the XDP program gates/rate-limits uplink traffic against --
    // called whenever Session Establishment/Modification (TS 29.244 Create/Update QER) parses one
    // out of a real PFCP request. mbr_ul_kbps=0 means no real MBR enforcement (matching Maximum
    // Bitrate's own real Conditional, not Mandatory, presence in Create QER). Always writes a
    // fresh token-bucket state (bucket_bytes=0, refill starts now) -- correct for both a new
    // Create and a real Update (TS 29.244 doesn't define bucket-state carry-over semantics across
    // an MBR change, unlike URR's own real "total_octets persists" convention -- a fresh bucket on
    // update is the conservative, real, disclosed choice, not spec-mandated either way). Returns
    // false if the underlying BPF map update fails.
    bool register_qer(std::uint32_t teid,
                      bool ul_gate_closed,
                      bool dl_gate_closed,
                      std::uint32_t mbr_ul_kbps,
                      std::uint64_t mbr_dl_kbps);

    // ADR-0071: real Update QER (TS 29.244 Table 7.5.4.5-1) -- unlike register_qer (used for a
    // real Create QER, where Gate Status is Mandatory so always fully specified), a real Update
    // QER's Gate Status and Maximum Bitrate are both Conditional: present only if that field is
    // actually changing. Blindly re-running register_qer on Update would silently reopen a closed
    // gate (or drop an MBR cap) whenever an update changed some OTHER QER field but omitted
    // Gate Status/MBR -- a real correctness bug, not a cosmetic one. This does a real
    // read-modify-write instead (same "preserve what wasn't provided" discipline
    // update_urr_thresholds already established for Update URR's own total_octets field):
    // std::nullopt for either optional means "leave this field as it currently is". Also -- unlike
    // register_qer's own disclosed "always fresh bucket" choice -- preserves the running token
    // bucket (bucket_bytes/last_refill_ns) untouched, since an Update is modifying an existing,
    // already-running QER, not creating a new one; there is no real spec text mandating either
    // choice, this is this project's own conservative pick, disclosed here rather than silently
    // matched to register_qer's different (Create-appropriate) behaviour. Returns false if no QER
    // is currently registered for this TEID (a real Update QER always targets an existing one), or
    // the underlying BPF map operation fails.
    bool update_qer(std::uint32_t teid,
                    std::optional<bool> ul_gate_closed,
                    std::optional<bool> dl_gate_closed,
                    std::optional<std::uint32_t> mbr_ul_kbps,
                    std::optional<std::uint64_t> mbr_dl_kbps);

    // ADR-0071: real Remove QER (TS 29.244 Table 7.5.4.9-1) -- removes the QER state entirely, so
    // this TEID's traffic is neither gated nor rate-limited afterward (same "absent provisioning
    // = no enforcement" convention register_qer's own header comment already establishes). Returns
    // false if no QER was registered for this TEID.
    bool remove_qer(std::uint32_t teid);

    // ADR-0071: real Session Deletion (TS 29.244 §7.5.6/§7.5.7) support -- removes ALL per-TEID
    // state (teid_map, urr_map, qer_map) for a real, full session teardown. Returns the real
    // cumulative volumes the URR (if any) had counted at deletion time, uplink and downlink
    // (ADR-0646), for a real Usage Report in the Session Deletion Response (Table 7.5.7.1-1's own
    // real Conditional field) -- std::nullopt if no URR was registered for this TEID (not an
    // error).
    std::optional<usage::Volumes> remove_teid(std::uint32_t teid);

    // v0.3.0 item 1 (ADR-0645): userspace downlink, N6 to N3. Opens a UDP socket on `n3_ipv4` (the
    // address the UPF puts in its F-TEIDs, so the gNB knows it as the UPF's N3 endpoint) and starts
    // a thread that reads IP packets from the TUN device, matches each destination against the
    // sessions' downlink PDRs and sends the G-PDU to the gNB on UDP port 2152 (nfs/upf/src/
    // downlink.hpp). Returns false if the socket cannot be opened or bound. Call once.
    bool enable_downlink(std::array<std::uint8_t, 4> n3_ipv4);

    // ADR-0647: userspace N3 uplink. Opens a UDP socket on `n3_ipv4`, port 2152 (TS 29.281
    // 4.4.2.3), the endpoint the UPF advertises in its F-TEIDs, and starts a thread that answers
    // Echo Requests and, for each G-PDU whose TEID is a registered session with an open UL gate,
    // writes the T-PDU to the TUN device (N6), feeds the CC-POI the G-PDU and counts it in the
    // URR. The XDP program on the lab veth stays as it is. Returns false if the socket cannot be
    // opened or bound (for example when the address is not on this host). Call once.
    bool enable_uplink(std::array<std::uint8_t, 4> n3_ipv4, int receive_buffer_kilobytes);

    // The downlink Create PDR's UE IP (PDI, S/D = 1) and its FAR's Outer Header Creation (gNB TEID
    // and IPv4) for the session whose uplink TEID is `teid`. A later call replaces both.
    void set_downlink_target(std::uint32_t teid,
                             const pfcp_core::UeAddresses& ue,
                             std::uint32_t gnb_teid,
                             std::array<std::uint8_t, 4> gnb_ipv4,
                             std::uint16_t pdr_id,
                             std::uint32_t far_id);

    // ADR-0878: this UPF is the session's uplink classifier. Uplink packets of the FAR go to the
    // anchor UPF on N9, downlink packets come from it with `n9_teid`.
    void set_anchor(std::uint32_t teid, const n9::Anchor& anchor, std::uint32_t n9_teid);

    // ADR-0881, N4-u (TS 29.244 5.3): uplink packets of the FAR go to the SMF at `smf`; what the
    // SMF sends to `n4u_teid` goes to the UE.
    void set_smf_tunnel(std::uint32_t teid, const n9::Anchor& smf);
    void add_n4u_tunnel(std::uint32_t teid, std::uint32_t n4u_teid);

    // ADR-0863: Update FAR with an Apply Action, for the downlink FAR. False when the session has
    // no such FAR.
    bool set_downlink_action(std::uint32_t teid,
                             std::uint32_t far_id,
                             downlink::Action action,
                             bool notify);
    // ADR-0882: the downlink FAR's new gNB tunnel after a handover. With `end_marker` the old one
    // gets an End Marker behind the last packet. False when the session has no such FAR.
    bool retarget_downlink(std::uint32_t teid,
                           std::uint32_t far_id,
                           std::uint32_t gnb_teid,
                           std::array<std::uint8_t, 4> gnb_ipv4,
                           bool end_marker);
    // The tunnels for packets the source gNB sends back for the target gNB (n9.hpp).
    n9::ForwardingTable& forwarding();
    // Called on the downlink thread when a packet for an idle UE has to be reported to the SMF.
    // Both are set once, before enable_downlink.
    using DownlinkDataHandler = std::function<void(std::uint32_t teid, std::uint16_t pdr_id)>;
    void set_downlink_buffering(const downlink::BufferLimits& limits, DownlinkDataHandler handler);

    // The QFI of the session's Create QER (TS 29.244 8.2.89), sent in the PDU Session Container.
    // The QER's DL gate needs no call of its own: register_qer / update_qer / remove_qer above set
    // it for the downlink as well as for the XDP program.
    void set_downlink_qfi(std::uint32_t teid, std::uint8_t qfi);

    // ADR-0654: the TS 28.552 N3/N6 measurements counted so far (measurements.hpp). Thread-safe.
    // ADR-0745: service data flow PDRs inside a session (the IMS voice media PDR). The PFCP
    // handlers install rules, QER QFIs and SDF URRs here; the userspace packet paths classify
    // every uplink T-PDU (the XDP ring-buffer consumer and the N3 socket) and every downlink packet
    // against them, count matched octets against the SDF URR instead of the session URR, and mark
    // a matched downlink G-PDU with the SDF PDR's QER QFI. A crossing of an SDF URR's threshold or
    // quota is reported through the handler below (TS 29.244 7.5.8 Session Report Request).
    using SdfUsageReportHandler =
        std::function<void(std::uint32_t teid, const sdf::Crossing& crossing)>;
    void set_sdf_usage_report_handler(SdfUsageReportHandler handler);
    // ADR-0803: what Usage Reports carry, for the session URR and the SDF URRs (cumulative, or
    // since the last report per TS 29.244 5.2.2.3.1). Set once, before any session exists.
    void set_reporting_mode(usage::ReportingMode mode);
    sdf::Classifier& sdf_classifier();
    // The final volume of each SDF URR of the session, and forgets its SDF state. Call after
    // remove_teid (which needs the SDF octets to correct the session URR's kernel count).
    std::vector<std::pair<std::uint32_t, usage::Volumes>> remove_sdf(std::uint32_t teid);

    // ADR-0806: the time part of the session URR (Create URR after register_urr, Update URR), and
    // the Duration Measurements a Session Deletion Response reports -- the session URR's and each
    // SDF URR's that measures duration -- read before remove_teid / remove_sdf.
    bool set_urr_time(std::uint32_t teid, const usage::TimeLimits& limits);
    bool update_urr_time(std::uint32_t teid,
                         std::optional<std::uint32_t> threshold_s,
                         std::optional<std::uint32_t> quota_s,
                         std::optional<std::uint32_t> inactivity_detection_s);
    std::optional<std::uint32_t> final_duration_s(std::uint32_t teid) const;
    std::vector<std::pair<std::uint32_t, std::uint32_t>>
    final_sdf_durations(std::uint32_t teid) const;

    meas::Snapshot measurements() const;
    // ADR-0661: the session's URR volumes so far (Total, Uplink, Downlink in octets), the sum
    // remove_teid would report, without removing anything. std::nullopt when the session has no
    // URR. Thread-safe.
    std::optional<usage::Volumes> session_volumes(std::uint32_t teid) const;

private:
    Datapath();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace upf
