#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// The NGAP container, forward-declared so this header stays free of the NGAP generated headers.
struct ConcreteProtocolIE_Container;

// ADR-0656: Paging and the AMF part of the Network Triggered Service Request, TS 23.502 V19.9.0
// 4.2.3.3 steps 3a-3b, 4b, 5 and 6, with TS 29.518 5.2.2.3.1.2 Case A c) and 5.2.2.3.2:
//
//   3a/3b  N1N2MessageTransfer for a CM-IDLE UE without skipInd: the AMF stores the N1/N2
//          information and answers 202 ATTEMPTING_TO_REACH_UE with a Location header. A second
//          request while a paging is ongoing is rejected (409 HIGHER_PRIORITY_REQUEST_ONGOING):
//          this AMF does not compare ARPs, so every request has the same priority.
//   4b     NGAP PAGING (TS 38.413 V19.4.0 8.5.1, procedure code 24) with the UE's 5G-S-TMSI and
//          the TAI List for Paging, and timer T3513 (TS 24.501 V19.8.0 5.6.2.2, "network
//          dependent").
//   6      The UE's Service Request: the AMF sends the stored N1/N2 information.
//   5      T3513 expiry without a Service Request: N1N2MsgTxfrFailureNotification with cause
//          UE_NOT_RESPONDING to n1n2FailureTxfNotifURI, if the consumer gave one.
//
// The encoder, the TAI extraction and the store are free of I/O and unit-tested in
// tests/integration/test_amf_paging.cpp.
namespace amf::paging {

// NGAP TAI (TS 38.413 9.3.3.11): PLMN Identity and TAC, as the octets NGAP carries them.
struct Tai {
    std::array<std::uint8_t, 3> plmn{};
    std::array<std::uint8_t, 3> tac{};
    bool operator==(const Tai&) const = default;
};

// 5G-S-TMSI (TS 23.003 2.11; NGAP FiveG-S-TMSI): AMF Set ID (10 bits), AMF Pointer (6 bits),
// 5G-TMSI (32 bits).
struct FiveGSTmsi {
    std::uint16_t amf_set_id = 0;
    std::uint8_t amf_pointer = 0;
    std::uint32_t five_g_tmsi = 0;
    bool operator==(const FiveGSTmsi&) const = default;
};

// TS 38.413 9.2.4.1 PAGING with its two mandatory IEs, UE Paging Identity (id 115) and TAI List
// for Paging (id 103). No optional IE is sent. Aligned-PER bytes of the whole NGAP-PDU, or empty
// when `tais` is empty or the message did not encode.
// `radio_capability`: the encoded UE Radio Capability for Paging (9.3.1.68), when known (ADR-0909).
std::vector<std::uint8_t> encode_paging(const FiveGSTmsi& ue,
                                        const std::vector<Tai>& tais,
                                        const std::vector<std::uint8_t>& radio_capability = {});

struct PagingMessage {
    FiveGSTmsi ue;
    std::vector<Tai> tais;
};

// The inverse, for tests: nullopt unless the bytes are an initiatingMessage of procedure code 24
// whose UE Paging Identity is a 5G-S-TMSI.
std::optional<PagingMessage> decode_paging(const std::vector<std::uint8_t>& pdu_bytes);

// The TAI of the NR branch of a message's User Location Information (id 121); nullopt when the IE
// is absent, is another branch, or its TAC is not 3 octets.
std::optional<Tai> nr_tai_from_ies(const ConcreteProtocolIE_Container* container);

// What the AMF needs to page a registered UE.
struct PagingTarget {
    FiveGSTmsi s_tmsi;
    std::optional<Tai> last_tai; // from the last User Location Information the UE sent
};

// The N1/N2 information stored while the UE is paged (TS 29.518 5.2.2.3.1.2: "store the N1
// and/or N2 information ... and, when the UE responds with a Service Request, shall initiate
// communication with the UE and/or 5G-AN using the stored N1 and/or N2 information").
struct PendingTransfer {
    std::string location; // the URI returned in the 202 Location header
    std::optional<std::string> failure_notify_uri;
    bool ue_policy = false; // ADR-0998: `n1` is a UE policy container, for no PDU session
    std::uint8_t pdu_session_id = 0;
    std::vector<std::uint8_t> n1;
    // The SMF's PDU Session Resource Setup Request Transfer and the slice of its list item.
    std::optional<std::vector<std::uint8_t>> n2;
    std::uint8_t sst = 0;
    std::optional<std::array<std::uint8_t, 3>> sd;
    std::chrono::steady_clock::time_point deadline; // T3513 expiry
};

class PagingStore {
public:
    enum class Start { Started, PagingOngoing, Full };

    explicit PagingStore(std::size_t pending_capacity) : capacity_(pending_capacity) {}

    // At REGISTRATION ACCEPT, with the 5G-GUTI the AMF assigned.
    void note_registered(const std::string& supi, PagingTarget target);
    // A newer User Location Information from the UE.
    void note_location(const std::string& supi, const Tai& tai);
    // Deregistration: the UE can no longer be paged. A pending transfer is left to expire, so its
    // consumer still gets the failure notification.
    void note_deregistered(const std::string& supi);
    std::optional<PagingTarget> target(const std::string& supi) const;

    // One pending transfer per UE, at most `pending_capacity` in all (REVIEW-5ae0ef1 SUS-02).
    Start start(const std::string& supi, PendingTransfer pending);
    // The UE answered (Service Request), or paging could not be sent: removes and returns it.
    std::optional<PendingTransfer> take(const std::string& supi);
    // T3513 expired: removes and returns every transfer whose deadline is not after `now`.
    std::vector<std::pair<std::string, PendingTransfer>>
    take_expired(std::chrono::steady_clock::time_point now);
    bool paging(const std::string& supi) const;

    // n1N2MessageId for the Location URI: unique for this AMF process.
    std::string next_message_id();

private:
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, PagingTarget> targets_;
    std::unordered_map<std::string, PendingTransfer> pending_;
    std::uint64_t next_id_ = 1;
};

} // namespace amf::paging
