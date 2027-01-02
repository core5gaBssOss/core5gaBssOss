// The N3IWF and the TNGF (ADR-0887) against a phone, an access point and an AMF that live in this
// test: TS 24.502 V19.4.0 7.3, 7.3A, 7.4, 7.5, 7.7, 7.9; TS 23.502 4.12.2.2, 4.12.5; TS 33.501 7A.
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <cstdio>
#include <deque>
#include <functional>
#include <unistd.h>

#include "ngap_core/ngap_codec.hpp"
#include "non3gpp_gateway/gateway.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <AllocationAndRetentionPriority.h>
#include <DownlinkNASTransport.h>
#include <GTPTunnel.h>
#include <InitialContextSetupRequest.h>
#include <InitialUEMessage.h>
#include <InitiatingMessage.h>
#include <NAS-PDU.h>
#include <NGAP-PDU.h>
#include <NGSetupResponse.h>
#include <NonDynamic5QIDescriptor.h>
#include <PDUSessionResourceReleaseCommand.h>
#include <PDUSessionResourceSetupItemSUReq.h>
#include <PDUSessionResourceSetupListSUReq.h>
#include <PDUSessionResourceSetupRequest.h>
#include <PDUSessionResourceSetupRequestTransfer.h>
#include <PDUSessionResourceToReleaseItemRelCmd.h>
#include <PDUSessionResourceToReleaseListRelCmd.h>
#include <ProtocolIE-Field.h>
#include <QosCharacteristics.h>
#include <QosFlowLevelQosParameters.h>
#include <QosFlowSetupRequestItem.h>
#include <QosFlowSetupRequestList.h>
#include <RAN-UE-NGAP-ID.h>
#include <RelativeAMFCapacity.h>
#include <S-NSSAI.h>
#include <SecurityKey.h>
#include <SuccessfulOutcome.h>
#include <UE-NGAP-ID-pair.h>
#include <UE-NGAP-IDs.h>
#include <UEContextReleaseCommand.h>
#include <UPTransportLayerInformation.h>
#include <UnsuccessfulOutcome.h>
}

namespace {

using namespace non3gpp;
using ike::Payload;
using ike::View;
namespace eap = ike::eap;

constexpr std::uint32_t kGatewayIp = 0xC0000201, kPhoneIp = 0xC6336405, kUpfIp = 0xC0000209;
const Bytes kKey(32, 0x5A);
const std::string kSecret = "lab-radius";
View secret() {
    return {reinterpret_cast<const std::uint8_t*>(kSecret.data()), kSecret.size()};
}

// ---- What the gateway is connected to ----

struct FakeNetwork : Network {
    std::deque<std::pair<Peer, Bytes>> ike;
    std::deque<Bytes> n2, radius;
    std::deque<std::pair<int, Bytes>> nas;
    std::vector<int> closed;
    void send_ike(const Peer& to, const Bytes& m) override { ike.emplace_back(to, m); }
    bool send_n2(const Bytes& m) override {
        n2.push_back(m);
        return true;
    }
    void send_nas(int c, const Bytes& m) override { nas.emplace_back(c, m); }
    void close_nas(int c) override { closed.push_back(c); }
    void send_radius(std::uint32_t, std::uint16_t, const Bytes& m) override { radius.push_back(m); }
};
struct Installed {
    ChildSa sa;
    Bytes encr_in, integ_in, encr_out, integ_out;
};
struct FakeIpsec : Ipsec {
    std::vector<Installed> sas;
    bool works = true;
    std::uint64_t packets = 0;
    static Bytes copy(View v) { return {v.begin(), v.end()}; }
    bool add(const ChildSa& sa, const ChildSaKeys& k) override {
        for (const auto& i : sas) { // as the kernel
            if (i.sa.outer_phone == sa.outer_phone && i.sa.spi_out == sa.spi_out) {
                return false;
            }
        }
        if (works) {
            sas.push_back(
                {sa, copy(k.encr_in), copy(k.integ_in), copy(k.encr_out), copy(k.integ_out)});
        }
        return works;
    }
    void remove(const ChildSa& sa) override {
        std::erase_if(sas, [&](const auto& i) { return i.sa.spi_in == sa.spi_in; });
    }
    std::uint64_t received(const ChildSa&) override { return packets; }
};
struct FakeUserPlane : UserPlane {
    std::map<std::uint32_t, Path> paths;
    void set(std::uint32_t teid, const Path& path) override { paths[teid] = path; }
    void remove(std::uint32_t teid) override { paths.erase(teid); }
};

// ---- The AMF's messages ----

template <typename T, typename Fill>
void add(ConcreteProtocolIE_Container_t*& out,
         long id,
         const asn_TYPE_descriptor_t& type,
         Fill fill) {
    T value{};
    fill(value);
    ngap::add_ie(out, ngap::make_ie(id, Criticality_reject, &type, &value));
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
}
template <typename String> void set(String& out, const Bytes& v) {
    out.buf = static_cast<std::uint8_t*>(std::malloc(v.size()));
    std::copy(v.begin(), v.end(), out.buf);
    out.size = static_cast<decltype(out.size)>(v.size());
}
void add_ids(ConcreteProtocolIE_Container_t*& out, long amf, long ran) {
    add<AMF_UE_NGAP_ID_t>(
        out, 10, asn_DEF_AMF_UE_NGAP_ID, [&](auto& v) { asn_long2INTEGER(&v, amf); });
    add<RAN_UE_NGAP_ID_t>(out, 85, asn_DEF_RAN_UE_NGAP_ID, [&](auto& v) { v = ran; });
}
void add_nas(ConcreteProtocolIE_Container_t*& out, const Bytes& nas) {
    add<NAS_PDU_t>(out, 38, asn_DEF_NAS_PDU, [&](auto& v) { set(v, nas); });
}
template <typename Fill>
Bytes initiating(long procedure, InitiatingMessage__value_PR kind, Fill fill) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    auto& m = ngap::ensure(pdu.choice.initiatingMessage);
    m.procedureCode = procedure;
    m.criticality = Criticality_reject;
    m.value.present = kind;
    fill(m.value.choice);
    auto out = ngap::encode_pdu(pdu);
    EXPECT_FALSE(out.empty());
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return out;
}
Bytes downlink_nas(long amf, long ran, const Bytes& nas) {
    return initiating(4, InitiatingMessage__value_PR_DownlinkNASTransport, [&](auto& c) {
        add_ids(c.DownlinkNASTransport.protocolIEs, amf, ran);
        add_nas(c.DownlinkNASTransport.protocolIEs, nas);
    });
}
Bytes context_setup(long amf, long ran, const Bytes& key) {
    return initiating(14, InitiatingMessage__value_PR_InitialContextSetupRequest, [&](auto& c) {
        auto*& ies = c.InitialContextSetupRequest.protocolIEs;
        add_ids(ies, amf, ran);
        add<SecurityKey_t>(ies, 94, asn_DEF_SecurityKey, [&](auto& v) { set(v, key); });
    });
}
Bytes session_setup(
    long amf, long ran, long session, const std::vector<long>& qfis, const Bytes& nas) {
    PDUSessionResourceSetupRequestTransfer_t transfer{};
    add<UPTransportLayerInformation_t>(
        transfer.protocolIEs, 139, asn_DEF_UPTransportLayerInformation, [&](auto& v) {
            v.present = UPTransportLayerInformation_PR_gTPTunnel;
            auto& t = ngap::ensure(v.choice.gTPTunnel);
            Bytes ip, teid;
            ike::put32(ip, kUpfIp);
            ike::put32(teid, 0x77);
            set(t.transportLayerAddress, ip);
            set(t.gTP_TEID, teid);
        });
    add<QosFlowSetupRequestList_t>(
        transfer.protocolIEs, 136, asn_DEF_QosFlowSetupRequestList, [&](auto& v) {
            for (const auto qfi : qfis) {
                auto* item = static_cast<QosFlowSetupRequestItem_t*>(
                    std::calloc(1, sizeof(QosFlowSetupRequestItem_t)));
                item->qosFlowIdentifier = qfi;
                auto& q =
                    ngap::ensure(ngap::ensure(item->qosFlowLevelQosParameters).qosCharacteristics);
                q.present = QosCharacteristics_PR_nonDynamic5QI;
                ngap::ensure(q.choice.nonDynamic5QI).fiveQI = qfi;
                ngap::ensure(item->qosFlowLevelQosParameters->allocationAndRetentionPriority)
                    .priorityLevelARP = 8;
                ASN_SEQUENCE_ADD(&v.list, item);
            }
        });
    const auto encoded =
        ngap::encode_value(&asn_DEF_PDUSessionResourceSetupRequestTransfer, &transfer);
    EXPECT_FALSE(encoded.empty());
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_PDUSessionResourceSetupRequestTransfer, &transfer);
    return initiating(29, InitiatingMessage__value_PR_PDUSessionResourceSetupRequest, [&](auto& c) {
        auto*& ies = c.PDUSessionResourceSetupRequest.protocolIEs;
        add_ids(ies, amf, ran);
        add<PDUSessionResourceSetupListSUReq_t>(
            ies, 74, asn_DEF_PDUSessionResourceSetupListSUReq, [&](auto& v) {
                auto* item = static_cast<PDUSessionResourceSetupItemSUReq_t*>(
                    std::calloc(1, sizeof(PDUSessionResourceSetupItemSUReq_t)));
                item->pDUSessionID = session;
                set(ngap::ensure(item->pDUSessionNAS_PDU), nas);
                set(ngap::ensure(item->s_NSSAI).sST, {1});
                set(item->pDUSessionResourceSetupRequestTransfer, encoded);
                ASN_SEQUENCE_ADD(&v.list, item);
            });
    });
}
Bytes session_release(long amf, long ran, long session) {
    return initiating(
        28, InitiatingMessage__value_PR_PDUSessionResourceReleaseCommand, [&](auto& c) {
            auto*& ies = c.PDUSessionResourceReleaseCommand.protocolIEs;
            add_ids(ies, amf, ran);
            add<PDUSessionResourceToReleaseListRelCmd_t>(
                ies, 79, asn_DEF_PDUSessionResourceToReleaseListRelCmd, [&](auto& v) {
                    auto* item = static_cast<PDUSessionResourceToReleaseItemRelCmd_t*>(
                        std::calloc(1, sizeof(PDUSessionResourceToReleaseItemRelCmd_t)));
                    item->pDUSessionID = session;
                    set(item->pDUSessionResourceReleaseCommandTransfer, {0x10, 0x00});
                    ASN_SEQUENCE_ADD(&v.list, item);
                });
        });
}
Bytes context_release(long amf, long ran) {
    return initiating(41, InitiatingMessage__value_PR_UEContextReleaseCommand, [&](auto& c) {
        add<UE_NGAP_IDs_t>(
            c.UEContextReleaseCommand.protocolIEs, 114, asn_DEF_UE_NGAP_IDs, [&](auto& v) {
                v.present = UE_NGAP_IDs_PR_uE_NGAP_ID_pair;
                auto& pair = ngap::ensure(v.choice.uE_NGAP_ID_pair);
                asn_long2INTEGER(&pair.aMF_UE_NGAP_ID, amf);
                pair.rAN_UE_NGAP_ID = ran;
            });
    });
}
// 1000 * the kind of PDU + the procedure code, and the RAN UE NGAP ID when there is one.
struct Seen {
    long what = -1;
    std::optional<long> ran;
};
Seen look(const Bytes& data) {
    auto* pdu = ngap::decode_pdu(data);
    if (pdu == nullptr) {
        return {};
    }
    Seen out;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage) {
        out.what = 1000 + pdu->choice.initiatingMessage->procedureCode;
        if (out.what == 1015) {
            const auto* ie = ngap::find_ie(
                pdu->choice.initiatingMessage->value.choice.InitialUEMessage.protocolIEs, 85);
            auto* id =
                static_cast<RAN_UE_NGAP_ID_t*>(ngap::decode_ie_value(&asn_DEF_RAN_UE_NGAP_ID, *ie));
            out.ran = *id;
            ASN_STRUCT_FREE(asn_DEF_RAN_UE_NGAP_ID, id);
        }
    } else if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
        out.what = 2000 + pdu->choice.successfulOutcome->procedureCode;
    } else {
        out.what = 3000 + pdu->choice.unsuccessfulOutcome->procedureCode;
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

// ---- The phone ----

// A SUCI of TS 24.501 9.11.3.4, null scheme: 999-70, routing indicator 0, MSIN 0000000001.
const Bytes kSuci{0x01, 0x99, 0xF9, 0x07, 0xF0, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

struct Phone {
    Gateway& gateway;
    FakeNetwork& network;
    Peer at{.ip = kPhoneIp, .port = 500, .local_port = 500};
    ike::Policy offer_ike = ike::policy({"aes128-gcm"}, {"sha256"}, {"sha256"}, {"ecp256"});
    ike::Policy offer_esp = ike::policy({"aes128-gcm"}, {"sha256"}, {}, {});
    std::uint64_t spi_i = 0x1122334455667788, spi_r = 0;
    ike::IkeKeys keys;
    Bytes nonce_i = ike::random(32), nonce_r, init, init_answer, id_i, id_r;
    std::uint32_t next = 1, sent_spi = 0x0A0B0C0D;
    std::optional<Bytes> cookie;
    bool nat = false;

    std::optional<Bytes> receive() {
        if (network.ike.empty()) {
            return std::nullopt;
        }
        auto out = std::move(network.ike.front().second);
        network.ike.pop_front();
        return out;
    }
    std::optional<ike::Message> start() {
        ike::KeyExchange dh(offer_ike.groups[0]);
        ike::Proposal p{.number = 1, .protocol = ike::kProtocolIke, .spi = {}, .transforms = {}};
        for (const auto& [id, bits] : offer_ike.encryption) {
            p.transforms.push_back({ike::kEncr, id, bits ? std::optional(bits) : std::nullopt});
        }
        if (offer_ike.encryption[0].first != ike::kEncrAesGcm16) {
            p.transforms.push_back({ike::kInteg, offer_ike.integrity[0], {}});
        }
        p.transforms.push_back({ike::kPrf, offer_ike.prf[0], {}});
        p.transforms.push_back({ike::kDh, offer_ike.groups[0], {}});
        std::vector<Payload> payloads{ike::sa({p}),
                                      ike::ke(offer_ike.groups[0], dh.public_value()),
                                      {.type = ike::kNonce, .body = nonce_i},
                                      ike::notify(ike::kSignatureHashAlgorithms, Bytes{0, 2})};
        if (cookie) {
            payloads.insert(payloads.begin(), ike::notify(ike::kCookie, *cookie));
        }
        const auto place = [&](std::uint32_t ip, std::uint16_t port) {
            Bytes d;
            ike::put64(d, spi_i);
            ike::put64(d, 0);
            ike::put32(d, ip);
            ike::put16(d, port);
            return ike::sha1({d});
        };
        // Behind a NAT the phone thinks that it has another address.
        payloads.push_back(
            ike::notify(ike::kNatDetectionSourceIp, place(nat ? 0x0A000001 : kPhoneIp, 500)));
        payloads.push_back(ike::notify(ike::kNatDetectionDestinationIp, place(kGatewayIp, 500)));
        init = ike::encode(
            {.spi_i = spi_i, .exchange = ike::kIkeSaInit, .flags = ike::kFlagInitiator}, payloads);
        gateway.ike_message(at, init);
        const auto data = receive();
        ike::Message m;
        if (!data || ike::parse(*data, m) != ike::Parse::Ok) {
            return std::nullopt;
        }
        const auto* sa = m.find(ike::kSa);
        if (sa == nullptr) {
            return m;
        }
        init_answer = *data;
        spi_r = m.header.spi_r;
        nonce_r = m.find(ike::kNonce)->body;
        const auto choice = ike::choose_ike(*ike::parse_sa(sa->body), offer_ike);
        const auto shared = dh.shared(ike::parse_ke(m.find(ike::kKe)->body)->second);
        keys = ike::derive_ike(*choice, *shared, nonce_i, nonce_r, spi_i, spi_r);
        return m;
    }
    void send(std::uint8_t exchange, const std::vector<Payload>& payloads) {
        gateway.ike_message(at,
                            ike::seal(keys,
                                      {.spi_i = spi_i,
                                       .spi_r = spi_r,
                                       .exchange = exchange,
                                       .flags = ike::kFlagInitiator,
                                       .id = next++},
                                      payloads,
                                      true));
    }
    struct In {
        ike::Header header;
        std::vector<Payload> payloads;
        eap::Packet eap() const {
            const auto* p = ike::find(payloads, ike::kEap);
            return p ? eap::parse(p->body).value_or(eap::Packet{}) : eap::Packet{};
        }
    };
    std::optional<In> read() {
        const auto data = receive();
        ike::Message m;
        if (!data || ike::parse(*data, m) != ike::Parse::Ok) {
            return std::nullopt;
        }
        auto payloads = ike::open(keys, *data, m, false);
        return payloads ? std::optional(In{m.header, std::move(*payloads)}) : std::nullopt;
    }
    void answer(const In& request, const std::vector<Payload>& payloads) {
        gateway.ike_message(at,
                            ike::seal(keys,
                                      {.spi_i = spi_i,
                                       .spi_r = spi_r,
                                       .exchange = request.header.exchange,
                                       .flags = ike::kFlagInitiator | ike::kFlagResponse,
                                       .id = request.header.id},
                                      payloads,
                                      true));
    }
    std::vector<Payload> first(std::uint8_t id_type = ike::kIdKeyId, std::string_view id = "x") {
        id_i = ike::id_body(id_type, id);
        const ike::TrafficSelector all;
        return {{.type = ike::kIdI, .body = id_i},
                {.type = ike::kCertReq, .body = {4}},
                ike::sa(ike::child_offer(offer_esp, sent_spi)),
                ike::traffic_selectors(ike::kTsI, {all}),
                ike::traffic_selectors(ike::kTsR, {all}),
                ike::config({.type = ike::kCfgRequest,
                             .attributes = {{ike::kInternalIp4Address, Bytes{}}}})};
    }
    void eap_nas(std::uint8_t id, const Bytes& an, const Bytes& nas) {
        send(ike::kIkeAuth, {{.type = ike::kEap, .body = eap::nas_response(id, an, nas)}});
    }
    Payload own_auth(View key) {
        return ike::auth(
            ike::kAuthSharedKey,
            ike::shared_key_mic(
                keys.prf, key, ike::signed_octets(keys.prf, init, nonce_r, keys.pi, id_i)));
    }
    bool gateway_auth(const Payload& payload, View key) const {
        const auto auth = ike::parse_auth(payload.body);
        return auth && auth->first == ike::kAuthSharedKey &&
               auth->second ==
                   ike::shared_key_mic(
                       keys.prf,
                       key,
                       ike::signed_octets(keys.prf, init_answer, nonce_i, keys.pr, id_r));
    }
};

// A certificate for the gateway in files, made once in each process: ctest runs tests in parallel.
struct TestIdentity {
    std::string certificate = name() + ".pem", key = name() + ".key";
    static std::string name() {
        return testing::TempDir() + "non3gpp-gw-" + std::to_string(::getpid());
    }
    TestIdentity(const TestIdentity&) = delete;
    TestIdentity& operator=(const TestIdentity&) = delete;
    ~TestIdentity() {
        std::remove(certificate.c_str());
        std::remove(key.c_str());
    }
    TestIdentity() {
        EVP_PKEY* pkey = EVP_EC_gen("P-256");
        X509* x = X509_new();
        ASN1_INTEGER_set(X509_get_serialNumber(x), 1);
        X509_gmtime_adj(X509_getm_notBefore(x), 0);
        X509_gmtime_adj(X509_getm_notAfter(x), 3600);
        X509_set_pubkey(x, pkey);
        X509_sign(x, pkey, EVP_sha256());
        std::FILE* f = std::fopen(certificate.c_str(), "w");
        PEM_write_X509(f, x);
        std::fclose(f);
        f = std::fopen(key.c_str(), "w");
        PEM_write_PrivateKey(f, pkey, nullptr, nullptr, 0, nullptr, nullptr);
        std::fclose(f);
        X509_free(x);
        EVP_PKEY_free(pkey);
    }
};

class Non3gppGateway : public testing::Test {
protected:
    static Settings settings(bool trusted) {
        Settings s;
        s.node = {.trusted = trusted,
                  .plmn = plmn_octets("999", "70"),
                  .id = 135,
                  .name = "gw",
                  .areas = {{.tac = {0, 0, 1}, .slices = {{.sst = 1, .sd = {{0, 0, 1}}}}}}};
        s.ike = trusted ? ike::policy({"null"}, {"sha256"}, {"sha256"}, {"ecp256"})
                        : ike::policy({"aes128-gcm"}, {"sha256"}, {"sha256"}, {"ecp256"});
        s.esp = trusted ? ike::policy({"null"}, {"sha256"}, {}, {})
                        : ike::policy({"aes128-gcm"}, {"sha256"}, {}, {});
        s.identity = "gw.test";
        s.outer_address = kGatewayIp;
        s.n3_address = kGatewayIp;
        s.max_phones = 3;
        s.access_points[0xC0000263] = kSecret;
        return s;
    }
    void build(Settings s) {
        static const TestIdentity files;
        static const ike::Identity identity(files.certificate, files.key);
        gateway = std::make_unique<Gateway>(std::move(s), &identity, network, ipsec, user_plane);
        gateway->set_clock([this] { return now; });
        gateway->n2_connected();
        ASSERT_EQ(look(network.n2.at(0)).what, 1021);
        network.n2.clear();
        NGAP_PDU_t pdu{};
        pdu.present = NGAP_PDU_PR_successfulOutcome;
        auto& m = ngap::ensure(pdu.choice.successfulOutcome);
        m.procedureCode = 21;
        m.value.present = SuccessfulOutcome__value_PR_NGSetupResponse;
        add<RelativeAMFCapacity_t>(m.value.choice.NGSetupResponse.protocolIEs,
                                   86,
                                   asn_DEF_RelativeAMFCapacity,
                                   [](auto& v) { v = 255; });
        gateway->n2_message(ngap::encode_pdu(pdu));
        ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
        ASSERT_TRUE(gateway->ready());
    }
    void SetUp() override { build(settings(false)); }
    Seen n2() {
        if (network.n2.empty()) {
            return {};
        }
        const auto out = look(network.n2.front());
        network.n2.pop_front();
        return out;
    }
    // Up to the AMF's key. Answers the phone's RAN UE NGAP ID.
    long authenticate(Phone& phone) {
        EXPECT_TRUE(phone.start());
        phone.send(ike::kIkeAuth, phone.first());
        auto in = phone.read();
        EXPECT_TRUE(in);
        if (!in) {
            return -1;
        }
        phone.id_r = ike::find(in->payloads, ike::kIdR)->body;
        // The gateway proves who it is with its certificate.
        const auto* cert = ike::find(in->payloads, ike::kCert);
        const auto auth = ike::parse_auth(ike::find(in->payloads, ike::kAuth)->body);
        EXPECT_TRUE(cert && ike::verify(View(cert->body).subspan(1),
                                        auth->first,
                                        auth->second,
                                        ike::signed_octets(phone.keys.prf,
                                                           phone.init_answer,
                                                           phone.nonce_i,
                                                           phone.keys.pr,
                                                           phone.id_r)));
        EXPECT_EQ(in->eap().type, eap::kTypeExpanded);
        phone.eap_nas(in->eap().identifier, {}, {0x7E, 0x00, 0x41});
        const auto initial = n2();
        EXPECT_EQ(initial.what, 1015);
        EXPECT_FALSE(phone.read()); // it waits for the AMF
        const long ran = initial.ran.value_or(-1);
        gateway->n2_message(downlink_nas(9, ran, {0x7E, 0x00, 0x56}));
        in = phone.read();
        EXPECT_TRUE(in && in->eap().type == eap::kTypeExpanded);
        phone.eap_nas(in ? in->eap().identifier : 0, {}, {0x7E, 0x00, 0x57});
        EXPECT_EQ(n2().what, 1046);
        gateway->n2_message(context_setup(9, ran, kKey));
        in = phone.read();
        EXPECT_TRUE(in && in->eap().code == eap::kSuccess);
        return ran;
    }
    long connect(Phone& phone) {
        const auto ran = authenticate(phone);
        phone.send(ike::kIkeAuth, {phone.own_auth(kKey)});
        const auto in = phone.read();
        EXPECT_TRUE(in && phone.gateway_auth(*ike::find(in->payloads, ike::kAuth), kKey));
        EXPECT_EQ(n2().what, 2014);
        return ran;
    }
    // The phone's side of a CREATE_CHILD_SA of the gateway.
    std::vector<Payload> accept(Phone& phone, const Phone::In& in, Bytes& nonce) {
        const auto choice = ike::choose_child(
            *ike::parse_sa(ike::find(in.payloads, ike::kSa)->body), phone.offer_esp);
        nonce = ike::random(32);
        auto p = choice->answer;
        ike::put32(p.spi, 0x51525354);
        const ike::TrafficSelector all;
        return {ike::sa({p}),
                {.type = ike::kNonce, .body = nonce},
                ike::traffic_selectors(ike::kTsI, {all}),
                ike::traffic_selectors(ike::kTsR, {all})};
    }
    void open_session(Phone& phone, long ran, long id) {
        gateway->n2_message(session_setup(9, ran, id, {9, 1}, {0x7E, 0x02}));
        const auto in = phone.read();
        ASSERT_TRUE(in && in->header.exchange == ike::kCreateChildSa);
        Bytes nonce;
        phone.answer(*in, accept(phone, *in, nonce));
        ASSERT_EQ(n2().what, 2029);
    }

    Clock::time_point now{std::chrono::seconds(1000)};
    FakeNetwork network;
    FakeIpsec ipsec;
    FakeUserPlane user_plane;
    std::unique_ptr<Gateway> gateway;
};

TEST_F(Non3gppGateway, UntrustedRegistrationToSignallingSa) {
    Phone phone{*gateway, network};
    authenticate(phone);
    EXPECT_TRUE(ipsec.sas.empty()); // nothing before the phone has proven the key
    EXPECT_FALSE(gateway->nas_opened(5, 0x0A000020));
    phone.send(ike::kIkeAuth, {phone.own_auth(kKey)});
    const auto in = phone.read();
    ASSERT_TRUE(in);
    EXPECT_TRUE(phone.gateway_auth(*ike::find(in->payloads, ike::kAuth), kKey));
    const auto config = ike::parse_config(ike::find(in->payloads, ike::kConfig)->body);
    ASSERT_TRUE(config && config->find(ike::kInternalIp4Address));
    const auto inner = ike::get32(*config->find(ike::kInternalIp4Address), 0);
    EXPECT_EQ(ike::get32(ike::find_notify(in->payloads, ike::kNasIp4Address)->data, 0),
              0x0A000001U);
    EXPECT_EQ(ike::get16(ike::find_notify(in->payloads, ike::kNasTcpPort)->data, 0), 20000);
    EXPECT_EQ(n2().what, 2014);

    // Both sides have the same keys, each for its own direction.
    ASSERT_EQ(ipsec.sas.size(), 1U);
    const auto& sa = ipsec.sas[0];
    const auto keys = ike::derive_child(phone.keys, sa.sa.cipher, phone.nonce_i, phone.nonce_r);
    EXPECT_TRUE(ike::equal(sa.encr_in, keys.encr_i));
    EXPECT_TRUE(ike::equal(sa.encr_out, keys.encr_r));
    EXPECT_EQ(sa.sa.spi_out, phone.sent_spi);
    EXPECT_EQ(sa.sa.inner_phone, inner);
    EXPECT_EQ(sa.sa.nat_port_phone, 0);

    // NAS over TCP: the envelope is put together from pieces, and only from this phone.
    EXPECT_FALSE(gateway->nas_opened(5, inner + 1));
    ASSERT_TRUE(gateway->nas_opened(5, inner));
    gateway->nas_data(5, Bytes{0, 3, 0x7E});
    EXPECT_EQ(n2().what, -1);
    gateway->nas_data(5, Bytes{0, 0x43, 0, 1, 0x7E});
    EXPECT_EQ(n2().what, 1046);
    EXPECT_EQ(n2().what, 1046);
}

TEST_F(Non3gppGateway, WrongAuthOfThePhoneIsRefused) {
    Phone phone{*gateway, network};
    authenticate(phone);
    phone.send(ike::kIkeAuth, {phone.own_auth(Bytes(32, 0x5B))});
    const auto in = phone.read();
    ASSERT_TRUE(in);
    EXPECT_EQ(ike::error_in(in->payloads), ike::kAuthenticationFailed);
    EXPECT_TRUE(ipsec.sas.empty());
    EXPECT_EQ(n2().what, 3014); // Initial Context Setup Failure
    EXPECT_EQ(n2().what, 1042); // and the request to release it
}

TEST_F(Non3gppGateway, ASkippedEapIsRefused) { // AUTH with a key that nobody gave
    Phone phone{*gateway, network};
    ASSERT_TRUE(phone.start());
    auto payloads = phone.first();
    payloads.push_back(phone.own_auth(Bytes(32, 0)));
    phone.send(ike::kIkeAuth, payloads);
    const auto in = phone.read();
    ASSERT_TRUE(in);
    EXPECT_EQ(ike::error_in(in->payloads), ike::kAuthenticationFailed);
    EXPECT_TRUE(ipsec.sas.empty());
}

TEST_F(Non3gppGateway, SessionGetsItsOwnSaThenItsNas) {
    Phone phone{*gateway, network};
    const auto ran = connect(phone);
    ASSERT_TRUE(gateway->nas_opened(5, ipsec.sas[0].sa.inner_phone));
    gateway->n2_message(session_setup(9, ran, 3, {9, 1}, {0x7E, 0x02}));
    const auto in = phone.read();
    ASSERT_TRUE(in && in->header.exchange == ike::kCreateChildSa);
    EXPECT_TRUE(network.nas.empty()); // the accept waits for the SA
    EXPECT_EQ(n2().what, -1);
    const auto qos = ike::find_notify(in->payloads, ike::k5gQosInfo);
    ASSERT_TRUE(qos);
    EXPECT_EQ(qos->data, (Bytes{5, 3, 2, 1, 9, 2})); // session 3, QFIs 1 and 9, the default SA
    EXPECT_EQ(ike::get32(ike::find_notify(in->payloads, ike::kUpIp4Address)->data, 0),
              0x0A000000U + 16 + 3);
    const auto ts = ike::parse_traffic_selectors(ike::find(in->payloads, ike::kTsI)->body);
    EXPECT_EQ(ts->at(0).to, 0xFFFFFFFFU); // TS 24.502 7.5.2: all packets
    Bytes nonce;
    const auto answer = accept(phone, *in, nonce);
    phone.answer(*in, answer);
    EXPECT_EQ(n2().what, 2029);
    ASSERT_EQ(network.nas.size(), 1U);
    EXPECT_EQ(network.nas[0].second, (Bytes{0, 2, 0x7E, 0x02}));

    ASSERT_EQ(ipsec.sas.size(), 2U);
    const auto& sa = ipsec.sas[1];
    const auto keys = ike::derive_child(
        phone.keys, sa.sa.cipher, ike::find(in->payloads, ike::kNonce)->body, nonce);
    EXPECT_TRUE(ike::equal(sa.encr_out, keys.encr_i)); // here the gateway is the initiator
    EXPECT_TRUE(ike::equal(sa.encr_in, keys.encr_r));
    EXPECT_NE(sa.sa.reqid, ipsec.sas[0].sa.reqid);
    ASSERT_EQ(user_plane.paths.size(), 1U);
    const auto& path = user_plane.paths.begin()->second;
    EXPECT_EQ(path.flows, (1ULL << 9) | (1ULL << 1));
    EXPECT_EQ(path.uplink.teid, 0x77U);
    EXPECT_EQ(path.uplink.ip, kUpfIp);

    // Release: the traffic stops at once, the AMF has its answer when the phone has answered.
    gateway->n2_message(session_release(9, ran, 3));
    EXPECT_TRUE(user_plane.paths.empty());
    EXPECT_EQ(ipsec.sas.size(), 1U);
    const auto del = phone.read();
    ASSERT_TRUE(del);
    EXPECT_EQ(ike::parse_delete(ike::find(del->payloads, ike::kDelete)->body)->spis.at(0),
              sa.sa.spi_in);
    EXPECT_EQ(n2().what, -1);
    phone.answer(*del, {ike::delete_esp({0x51525354})});
    EXPECT_EQ(n2().what, 2028);
}

TEST_F(Non3gppGateway, ASessionThatThePhoneRefusesFails) {
    Phone phone{*gateway, network};
    const auto ran = connect(phone);
    gateway->n2_message(session_setup(9, ran, 1, {9}, {0x7E, 0x02}));
    const auto in = phone.read();
    ASSERT_TRUE(in);
    phone.answer(*in, {ike::notify(ike::kNoResourcesOverN3gpp)});
    EXPECT_EQ(n2().what, 2029); // with the session in the list of those that failed
    EXPECT_TRUE(user_plane.paths.empty());
    EXPECT_EQ(gateway->sessions(), 0U);
    EXPECT_EQ(gateway->counters().sessions_failed, 1U);
    EXPECT_EQ(ipsec.sas.size(), 1U);
    open_session(phone, ran, 1); // and it can be tried again
}

TEST_F(Non3gppGateway, LivenessAndTheLossOfAPhone) {
    Phone phone{*gateway, network};
    const auto ran = connect(phone);
    open_session(phone, ran, 1);
    ipsec.packets = 7; // traffic is a sign of life: no question
    now += std::chrono::seconds(61);
    gateway->tick();
    EXPECT_FALSE(phone.read());
    now += std::chrono::seconds(61);
    gateway->tick();
    auto in = phone.read();
    ASSERT_TRUE(in && in->header.exchange == ike::kInformational && in->payloads.empty());
    phone.answer(*in, {});
    now += std::chrono::seconds(59);
    gateway->tick();
    EXPECT_FALSE(phone.read());

    now += std::chrono::seconds(2);
    std::size_t asked = 0;
    for (int i = 0; i < 100 && network.n2.empty(); ++i, now += std::chrono::seconds(1)) {
        gateway->tick();
        asked += network.ike.size();
        network.ike.clear();
    }
    EXPECT_EQ(asked, 6U); // once, and five more times
    EXPECT_EQ(n2().what, 1042);
    EXPECT_TRUE(user_plane.paths.empty());
    gateway->n2_message(context_release(9, ran));
    EXPECT_EQ(n2().what, 2041);
    EXPECT_EQ(gateway->phones(), 0U);
    EXPECT_TRUE(ipsec.sas.empty());
    EXPECT_EQ(gateway->counters().lost, 1U);
}

TEST_F(Non3gppGateway, ReleaseByTheAmfTellsThePhone) {
    Phone phone{*gateway, network};
    const auto ran = connect(phone);
    open_session(phone, ran, 1);
    gateway->n2_message(context_release(9, ran));
    const auto in = phone.read();
    ASSERT_TRUE(in);
    EXPECT_EQ(ike::parse_delete(ike::find(in->payloads, ike::kDelete)->body)->protocol,
              ike::kProtocolIke);
    EXPECT_EQ(n2().what, -1);
    phone.answer(*in, {});
    EXPECT_EQ(n2().what, 2041);
    EXPECT_EQ(gateway->phones(), 0U);
    EXPECT_TRUE(ipsec.sas.empty());
    EXPECT_TRUE(user_plane.paths.empty());
}

TEST_F(Non3gppGateway, ThePhoneLeaves) {
    Phone phone{*gateway, network};
    const auto ran = connect(phone);
    phone.send(ike::kInformational, {ike::delete_ike()});
    const auto in = phone.read();
    ASSERT_TRUE(in && in->header.response() && in->payloads.empty());
    EXPECT_EQ(n2().what, 1042);
    gateway->n2_message(context_release(9, ran));
    EXPECT_EQ(n2().what, 2041);
    EXPECT_TRUE(ipsec.sas.empty());
}

TEST_F(Non3gppGateway, LostAnswersAreSentAgainAndForgeriesChangeNothing) {
    Phone phone{*gateway, network};
    ASSERT_TRUE(phone.start());
    gateway->ike_message(phone.at, phone.init);
    EXPECT_EQ(phone.receive(), phone.init_answer);

    const auto request = ike::seal(phone.keys,
                                   {.spi_i = phone.spi_i,
                                    .spi_r = phone.spi_r,
                                    .exchange = ike::kIkeAuth,
                                    .flags = ike::kFlagInitiator,
                                    .id = 1},
                                   phone.first(),
                                   true);
    for (std::size_t i = 0; i < request.size(); i += 7) { // no octet can be changed
        auto forged = request;
        forged[i] ^= 1;
        gateway->ike_message(phone.at, forged);
        EXPECT_TRUE(network.ike.empty()) << i;
    }
    EXPECT_EQ(gateway->phones(), 0U);
    gateway->ike_message(phone.at, request);
    const auto answer = phone.receive();
    ASSERT_TRUE(answer);
    gateway->ike_message(phone.at, request);
    EXPECT_EQ(phone.receive(), answer);
    EXPECT_EQ(gateway->phones(), 1U);
}

TEST_F(Non3gppGateway, APhoneThatStartsAgainWithTheSameSpi) {
    Phone first{*gateway, network};
    connect(first);
    Phone again{*gateway, network}; // it was switched off without a word, and takes the SPI it had
    ASSERT_TRUE(again.start());
    EXPECT_NE(again.spi_r, first.spi_r);
    EXPECT_EQ(ipsec.sas.size(), 1U); // anybody can send such a message: the old SA stays
    first.send(ike::kInformational, {});
    EXPECT_TRUE(first.read());
}

TEST_F(Non3gppGateway, APhoneIsBackBeforeItsOldConnectionHasEnded) {
    Phone first{*gateway, network};
    const auto ran = connect(first);
    gateway->n2_message(context_release(9, ran)); // the AMF has seen it come back
    network.ike.clear();                          // nobody answers the Delete
    Phone again{*gateway, network};               // the same SPIs
    connect(again);
    EXPECT_EQ(ipsec.sas.size(), 1U);
    for (int i = 0; i < 100; ++i, now += std::chrono::seconds(1)) {
        again.send(ike::kInformational, {});
        gateway->tick();
    }
    EXPECT_EQ(n2().what, 2041); // for the old one
    EXPECT_EQ(gateway->phones(), 1U);
    EXPECT_EQ(ipsec.sas.size(), 1U);
}

TEST_F(Non3gppGateway, GarbageIsTakenWithoutACrash) {
    Phone phone{*gateway, network};
    ASSERT_TRUE(phone.start());
    for (std::size_t size = 0; size <= phone.init.size(); ++size) {
        gateway->ike_message(phone.at, View(phone.init).first(size));
    }
    for (int i = 0; i < 2000; ++i) {
        auto data = phone.init;
        const auto where = ike::random(4);
        data[ike::get16(where, 0) % data.size()] = where[2];
        data[ike::get16(where, 1) % data.size()] = where[3];
        gateway->ike_message(phone.at, data);
        gateway->radius_message(0xC0000263, 1812, data);
    }
    network.ike.clear();
}

TEST_F(Non3gppGateway, CookieWhenManyAreHalfOpen) {
    auto s = settings(false);
    s.cookie_threshold = 1;
    network.n2.clear();
    build(std::move(s));
    Phone one{*gateway, network};
    ASSERT_TRUE(one.start()->find(ike::kSa));
    Phone two{*gateway, network};
    two.spi_i = 5;
    const auto asked = two.start();
    ASSERT_TRUE(asked);
    EXPECT_EQ(asked->find(ike::kSa), nullptr);
    two.cookie = ike::find_notify(asked->payloads, ike::kCookie)->data;
    two.at.ip ^= 1; // a cookie is good for the address that got it, and only there
    EXPECT_EQ(two.start()->find(ike::kSa), nullptr);
    two.at.ip ^= 1;
    EXPECT_NE(two.start()->find(ike::kSa), nullptr);
}

TEST_F(Non3gppGateway, AlgorithmsAreTheOperatorsChoice) {
    Phone phone{*gateway, network};
    phone.offer_ike = ike::policy({"aes256-cbc"}, {"sha1"}, {"sha1"}, {"modp2048"});
    const auto in = phone.start();
    ASSERT_TRUE(in);
    EXPECT_EQ(ike::error_in(in->payloads), ike::kNoProposalChosen);
}

TEST_F(Non3gppGateway, BehindANatEspGoesInUdp) {
    Phone phone{*gateway, network};
    phone.nat = true;
    ASSERT_TRUE(phone.start());
    phone.at = {.ip = kPhoneIp, .port = 61000, .local_port = 4500}; // RFC 7296 2.23
    phone.send(ike::kIkeAuth, phone.first());
    ASSERT_EQ(network.ike.front().first, phone.at);
    auto in = phone.read();
    phone.id_r = ike::find(in->payloads, ike::kIdR)->body;
    phone.eap_nas(in->eap().identifier, {}, {0x7E});
    const auto ran = n2().ran.value();
    gateway->n2_message(downlink_nas(9, ran, {0x7E}));
    in = phone.read();
    phone.eap_nas(in->eap().identifier, {}, {0x7E});
    gateway->n2_message(context_setup(9, ran, kKey));
    ASSERT_TRUE(phone.read());
    phone.send(ike::kIkeAuth, {phone.own_auth(kKey)});
    ASSERT_EQ(ipsec.sas.size(), 1U);
    EXPECT_EQ(ipsec.sas[0].sa.nat_port_phone, 61000);
    EXPECT_EQ(ipsec.sas[0].sa.nat_port_gateway, 4500);
}

TEST_F(Non3gppGateway, TheAmfIsLost) {
    Phone phone{*gateway, network};
    connect(phone);
    gateway->n2_lost();
    EXPECT_EQ(gateway->phones(), 0U);
    EXPECT_TRUE(ipsec.sas.empty());
    const auto in = phone.read();
    ASSERT_TRUE(in);
    EXPECT_NE(ike::find(in->payloads, ike::kDelete), nullptr);
    Phone next{*gateway, network};
    next.spi_i = 6;
    ASSERT_TRUE(next.start());
    next.send(ike::kIkeAuth, next.first());
    EXPECT_EQ(ike::error_in(next.read()->payloads), ike::kCongestion);
}

TEST_F(Non3gppGateway, LimitsFollowTheSettings) {
    auto next = settings(false);
    next.max_phones = 1;
    next.establishment = std::chrono::seconds(5);
    next.identity = "other.test"; // needs a restart
    gateway->follow(next);
    const auto refused = [&](std::uint64_t spi) {
        Phone phone{*gateway, network};
        phone.spi_i = spi;
        EXPECT_TRUE(phone.start());
        phone.send(ike::kIkeAuth, phone.first());
        const auto in = phone.read();
        return !in || ike::error_in(in->payloads).has_value();
    };
    EXPECT_FALSE(refused(1));
    EXPECT_TRUE(refused(2));
    now += std::chrono::seconds(6);
    gateway->tick();
    EXPECT_EQ(gateway->phones(), 0U) << "after 5 seconds, not 30";
}

TEST_F(Non3gppGateway, FullIsFull) {
    for (std::uint64_t i = 1; i <= 4; ++i) {
        Phone phone{*gateway, network};
        phone.spi_i = i;
        ASSERT_TRUE(phone.start());
        phone.send(ike::kIkeAuth, phone.first());
        const auto in = phone.read();
        ASSERT_TRUE(in);
        EXPECT_EQ(ike::error_in(in->payloads).has_value(), i == 4) << i;
    }
    now += std::chrono::seconds(31); // those that did not go on make room
    gateway->tick();
    EXPECT_EQ(gateway->phones(), 0U);
}

TEST_F(Non3gppGateway, APhoneThatStops) { // TS 24.502 7.3.3.3
    Phone phone{*gateway, network};
    ASSERT_TRUE(phone.start());
    phone.send(ike::kIkeAuth, phone.first());
    const auto in = phone.read();
    phone.send(
        ike::kIkeAuth,
        {{.type = ike::kEap, .body = eap::empty_response(in->eap().identifier, eap::kStop)}});
    EXPECT_EQ(phone.read()->eap().code, eap::kFailure);
    EXPECT_EQ(gateway->phones(), 0U);
}

// ---- Trusted access ----

class TrustedGateway : public Non3gppGateway {
protected:
    void SetUp() override { build(settings(true)); }

    struct AccessPoint {
        Bytes state;
        std::array<std::uint8_t, 16> authenticator{};
        std::uint8_t id = 0;
    } ap;
    std::optional<radius::Received> radius(const Bytes& packet) {
        const auto request = radius::access_request(ap.id++,
                                                    packet,
                                                    ap.state,
                                                    "02-00-00-00-00-01",
                                                    "02-00-00-00-01-00:lab",
                                                    secret(),
                                                    ap.authenticator);
        gateway->radius_message(0xC0000263, 40000, request);
        return radius_answer();
    }
    std::optional<radius::Received> radius_answer() {
        if (network.radius.empty()) {
            return std::nullopt;
        }
        const auto out = radius::parse_answer(network.radius.front(), ap.authenticator, secret());
        network.radius.pop_front();
        EXPECT_TRUE(out);
        if (out && !out->state.empty()) {
            ap.state = out->state;
        }
        return out;
    }
    // The AN parameter "UE identity" with the SUCI: type, length, IE.
    static Bytes identity() {
        Bytes ie{0x77, 0, static_cast<std::uint8_t>(kSuci.size())};
        ie.insert(ie.end(), kSuci.begin(), kSuci.end());
        Bytes out{6, static_cast<std::uint8_t>(ie.size())};
        out.insert(out.end(), ie.begin(), ie.end());
        return out;
    }
    // Over the access point, up to the EAP-Success. Answers the RAN UE NGAP ID.
    long authenticate() {
        const Bytes who{eap::kResponse, 1, 0, 7, eap::kTypeIdentity, 'a', '@'};
        auto in = radius(who);
        EXPECT_TRUE(in && in->code == radius::kAccessChallenge);
        auto packet = eap::parse(in->eap);
        EXPECT_FALSE(radius(eap::nas_response(packet->identifier, identity(), Bytes{0x7E})));
        const auto initial = n2();
        EXPECT_EQ(initial.what, 1015);
        const long ran = initial.ran.value_or(-1);
        gateway->n2_message(context_setup(9, ran, kKey));
        in = radius_answer();
        EXPECT_TRUE(in && in->code == radius::kAccessChallenge); // 5G-Notification
        packet = eap::parse(in->eap);
        const Bytes ip{0xC0, 0x00, 0x02, 0x01};
        EXPECT_NE(std::search(in->eap.begin(), in->eap.end(), ip.begin(), ip.end()), in->eap.end());
        in = radius(eap::empty_response(packet->identifier, eap::kNotification));
        EXPECT_TRUE(in && in->code == radius::kAccessAccept);
        EXPECT_EQ(eap::parse(in->eap)->code, eap::kSuccess);
        // K_TNAP, TS 33.501 A.22.
        EXPECT_EQ(in->recv_key, ike::prf(ike::kPrfSha256, kKey, Bytes{0x84, 0x02, 0x00, 0x01}));
        return ran;
    }
    static Bytes tipsec() { return ike::prf(ike::kPrfSha256, kKey, Bytes{0x84, 0x01, 0x00, 0x01}); }
    Phone trusted_phone() {
        Phone phone{*gateway, network};
        phone.offer_ike = settings(true).ike;
        phone.offer_esp = settings(true).esp;
        return phone;
    }
};

TEST_F(TrustedGateway, RegistrationOverTheAccessPointThenOneIkeAuth) {
    const auto ran = authenticate();
    auto phone = trusted_phone();
    ASSERT_TRUE(phone.start());
    // IDi as TS 24.502 7.3A.3.1 wants it: the NAI of the SUCI.
    auto payloads = phone.first(
        ike::kIdRfc822, "type0.rid0.schid0.userid0000000001@5gc.mnc070.mcc999.3gppnetwork.org");
    payloads.push_back(phone.own_auth(tipsec()));
    phone.send(ike::kIkeAuth, payloads);
    const auto in = phone.read();
    ASSERT_TRUE(in);
    ASSERT_FALSE(ike::error_in(in->payloads)) << *ike::error_in(in->payloads);
    phone.id_r = ike::find(in->payloads, ike::kIdR)->body;
    EXPECT_TRUE(phone.gateway_auth(*ike::find(in->payloads, ike::kAuth), tipsec()));
    ASSERT_EQ(ipsec.sas.size(), 1U);
    EXPECT_EQ(ipsec.sas[0].sa.cipher.encr, ike::kEncrNull);
    EXPECT_EQ(ipsec.sas[0].integ_in.size(), 32U);
    EXPECT_EQ(n2().what, 2014);

    // The SA of a session says what it needs of the access (TS 24.502 7.5.2 b 5).
    gateway->n2_message(session_setup(9, ran, 1, {9, 1}, {0x7E, 0x02}));
    const auto child = phone.read();
    ASSERT_TRUE(child);
    const auto qos = ike::find_notify(child->payloads, ike::k5gQosInfo)->data;
    EXPECT_EQ(qos.at(5) & 4, 4);            // Additional QoS Information is there
    const Bytes voice{0, 20, 0, 200, 1, 2}; // 5QI 1: GBR, priority 20, 100 ms, 10^-2
    EXPECT_NE(std::search(qos.begin(), qos.end(), voice.begin(), voice.end()), qos.end());
}

TEST_F(TrustedGateway, TheIdentityOfAnotherPhoneIsNotEnough) {
    authenticate();
    auto phone = trusted_phone();
    ASSERT_TRUE(phone.start());
    auto payloads =
        phone.first(ike::kIdKeyId, {reinterpret_cast<const char*>(kSuci.data()), kSuci.size()});
    payloads.push_back(phone.own_auth(Bytes(32, 1)));
    phone.send(ike::kIkeAuth, payloads);
    EXPECT_EQ(ike::error_in(phone.read()->payloads), ike::kAuthenticationFailed);
    EXPECT_TRUE(ipsec.sas.empty());
    EXPECT_EQ(gateway->phones(), 1U); // the real one can still come

    auto real = trusted_phone();
    real.spi_i = 8;
    ASSERT_TRUE(real.start());
    payloads =
        real.first(ike::kIdKeyId, {reinterpret_cast<const char*>(kSuci.data()), kSuci.size()});
    payloads.push_back(real.own_auth(tipsec()));
    real.send(ike::kIkeAuth, payloads);
    EXPECT_FALSE(ike::error_in(real.read()->payloads));
}

TEST_F(TrustedGateway, OnlyKnownAccessPointsWithTheSecret) {
    const Bytes who{eap::kResponse, 1, 0, 7, eap::kTypeIdentity, 'a', '@'};
    std::array<std::uint8_t, 16> a{};
    const Bytes wrong(8, 'x');
    gateway->radius_message(0xC0000263, 1, radius::access_request(0, who, {}, "", "", wrong, a));
    gateway->radius_message(0xC0000264, 1, radius::access_request(0, who, {}, "", "", secret(), a));
    EXPECT_TRUE(network.radius.empty());
    EXPECT_EQ(gateway->counters().radius_dropped, 2U);
    EXPECT_EQ(gateway->phones(), 0U);

    // The same request once more gets the same answer, not another phone.
    const auto request = radius::access_request(0, who, {}, "", "", secret(), a);
    gateway->radius_message(0xC0000263, 1, request);
    gateway->radius_message(0xC0000263, 1, request);
    ASSERT_EQ(network.radius.size(), 2U);
    EXPECT_EQ(network.radius[0], network.radius[1]);
    EXPECT_EQ(gateway->phones(), 1U);
}

TEST_F(TrustedGateway, TheOperatorAddsAndRemovesAccessPoints) {
    const Bytes who{eap::kResponse, 1, 0, 7, eap::kTypeIdentity, 'a', '@'};
    std::array<std::uint8_t, 16> a{};
    const auto request = radius::access_request(0, who, {}, "", "", secret(), a);
    auto next = settings(true);
    next.access_points = {{0xC0000264, kSecret}};
    gateway->follow(next);
    gateway->radius_message(0xC0000263, 1, request);
    EXPECT_TRUE(network.radius.empty()) << "this one is gone";
    gateway->radius_message(0xC0000264, 1, request);
    EXPECT_EQ(network.radius.size(), 1U);
}

// ---- The small parts ----

TEST(Non3gppIdentity, NaiForms) { // TS 23.003 V19.8.0 28.7.3 and 28.7.8, their examples
    const Bytes suci{0x01, 0x32, 0xF4, 0x51, 0x76, 0xF8, 0x00, 27, 0x90, 0x99, 0x99, 0x99, 0x99};
    EXPECT_EQ(identity_nai(suci),
              "type0.rid678.schid0.userid0999999999@5gc.mnc015.mcc234.3gppnetwork.org");
    const Bytes guti{0xF2, 0x43, 0x25, 0x10, 0x48, 0x00, 0x52, 0x06, 0x66, 0x66, 0x66};
    EXPECT_EQ(identity_nai(guti), "tmsi06666666.pt12.set001.region48");
    EXPECT_EQ(identity_nai(Bytes{}), "");
    EXPECT_EQ(identity_nai(Bytes{0x01, 0x32}), "");
}

TEST(Non3gppUserPlane, UplinkHeader) { // TS 29.281 5.1, TS 38.415 5.5.2.2
    const auto h = uplink_header(0x01020304, 9, 100);
    EXPECT_EQ(Bytes(h.begin(), h.end()),
              (Bytes{0x34, 0xFF, 0, 108, 1, 2, 3, 4, 0, 0, 0, 0x85, 1, 0x10, 9, 0}));
}

TEST(Non3gppInnerNetwork, AddressPlan) {
    const InnerNetwork n("10.0.0.0/24");
    EXPECT_EQ(ipv4_text(n.nas()), "10.0.0.1");
    EXPECT_EQ(ipv4_text(n.user_plane(15)), "10.0.0.31");
    EXPECT_EQ(n.phones(), 223U); // .32 to .254
    for (const auto* bad : {"10.0.0.0", "10.0.0.1/24", "10.0.0.0/28", "10.0.0.0/x", "a/24"}) {
        EXPECT_THROW(InnerNetwork{bad}, std::invalid_argument) << bad;
    }
}

} // namespace
