// ADR-0659: the NGAP codec against reference Aligned PER (X.691) bytes from an independent
// implementation, not against our own decoder.
//
// The reference bytes below were produced offline with pycrate 0.8.1 (pycrate_asn1dir.NGAP,
// `to_aper()`) on 2026-12-02. pycrate is not linked or run by the build; only its output is kept.
//
// - NgapAperReference.SetupRequestTransferMatchesReferenceBytes: TS 38.413 9.3.4.1, the transfer
//   the SMF sends in TS 23.502 4.3.2.2.1 step 11 (nfs/smf/src/n2_sm_info.cpp). With the patched
//   vanilla asn1c 0.9.29 runtime (ADR-0031) the UL NG-U UP TNL Information and the QoS Flow Setup
//   Request List differed from these bytes, and UERANSIM's nr-gnb could not decode them.
// - NgapAperReference.SetupResponseTransferRoundTripsReferenceBytes: TS 38.413 9.3.4.2, what a gNB
//   returns in step 14 (its DL GTP-U tunnel). Decoding the reference bytes and re-encoding them
//   must give the same bytes.
// - NgapAperReference.SetupRequestTransferWithAGbrVoiceFlowMatchesReferenceBytes (ADR-0745): the
//   transfer with a second, GBR QoS flow.

#include <cstdint>
#include <string>
#include <vector>

#include "n2_sm_info.hpp"
#include "ngap_core/ngap_codec.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <PDUSessionResourceSetupResponseTransfer.h>
}

namespace {

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

std::string to_hex(const std::vector<std::uint8_t>& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (auto b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0F]);
    }
    return out;
}

} // namespace

// UL TEID 1 at 127.0.0.8, Session-AMBR 1 Gbps both ways, QFI 1, 5QI 9, ARP 8, no pre-emption: the
// values of the 2026-12-02 UERANSIM run.
TEST(NgapAperReference, SetupRequestTransferMatchesReferenceBytes) {
    smf::n2::SetupRequestTransferInput in;
    in.ul_teid = 1;
    in.ul_ipv4 = {127, 0, 0, 8};
    in.ambr_dl_bps = 1000000000ULL;
    in.ambr_ul_bps = 1000000000ULL;
    in.flow.qfi = 1;
    in.flow.five_qi = 9;
    in.flow.arp_priority_level = 8;
    in.flow.arp_may_trigger_pre_emption = false;
    in.flow.arp_pre_emptable = false;

    const auto bytes = smf::n2::encode_setup_request_transfer(in);
    EXPECT_EQ(to_hex(bytes),
              "0000040082000a0c3b9aca00303b9aca00008b000a01f07f0000080000000100860001000088000700"
              "010000091c00");
}

// ADR-0745: the same transfer plus the voice flow of an IMS PDU session -- QFI 2, 5QI 1, ARP 2,
// GBR QoS Flow Information (TS 38.413 9.3.1.10) with MFBR and GFBR 128 kbit/s each way. Reference
// bytes from pycrate 0.8.1 on 2026-12-05, by the same procedure; that run first reproduced the
// single-flow reference above byte for byte.
TEST(NgapAperReference, SetupRequestTransferWithAGbrVoiceFlowMatchesReferenceBytes) {
    smf::n2::SetupRequestTransferInput in;
    in.ul_teid = 1;
    in.ul_ipv4 = {127, 0, 0, 8};
    in.ambr_dl_bps = 1000000000ULL;
    in.ambr_ul_bps = 1000000000ULL;
    in.flow.qfi = 1;
    in.flow.five_qi = 9;
    in.flow.arp_priority_level = 8;
    smf::n2::QosFlowSetup voice;
    voice.qfi = 2;
    voice.five_qi = 1;
    voice.arp_priority_level = 2;
    voice.gbr = smf::n2::QosFlowSetup::Gbr{128000, 128000, 128000, 128000};
    in.extra_flows.push_back(voice);

    const auto bytes = smf::n2::encode_setup_request_transfer(in);
    EXPECT_EQ(to_hex(bytes),
              "0000040082000a0c3b9aca00303b9aca00008b000a01f07f0000080000000100860001000088001d04"
              "010000091c002400000104004001f4002001f4002001f4002001f400");
}

// DL tunnel 127.0.0.1 / TEID 2, one associated QoS flow (QFI 1).
TEST(NgapAperReference, SetupResponseTransferRoundTripsReferenceBytes) {
    const auto reference = from_hex("0003e07f000001000000020001");
    void* decoded =
        ::ngap::decode_value(&asn_DEF_PDUSessionResourceSetupResponseTransfer, reference);
    ASSERT_NE(decoded, nullptr);
    const auto reencoded =
        ::ngap::encode_value(&asn_DEF_PDUSessionResourceSetupResponseTransfer, decoded);
    ASN_STRUCT_FREE(asn_DEF_PDUSessionResourceSetupResponseTransfer, decoded);
    EXPECT_EQ(to_hex(reencoded), to_hex(reference));
}
