// ADR-0909, N55 to N57: a phone's radio capabilities get a short ID (TS 23.501 5.4.4.1a). The phone
// and its gNB are scripted, the core is real. ADR-0976: and V2X over PC5 with the same phone.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "aka_crypto/eap_aka_prime.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "tbcd_core/radio_capability_id.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

extern "C" {
#include <AMF-UE-NGAP-ID.h>
#include <InitiatingMessage.h>
#include <NRV2XServicesAuthorized.h>
#include <PC5QoSFlowItem.h>
#include <PC5QoSFlowList.h>
#include <PC5QoSParameters.h>
#include <RAN-UE-NGAP-ID.h>
#include <SuccessfulOutcome.h>
#include <UERadioCapability.h>
#include <UERadioCapabilityForPaging.h>
#include <UERadioCapabilityID.h>
}

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;
namespace radio_id = tbcd_core::radio_capability_id;
using Bytes = std::vector<std::uint8_t>;

constexpr const char* kNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr const char* kImeisv = "3569380356438091";
constexpr const char* kTac = "35693803";
constexpr std::uint32_t kRanUeId = 1;
constexpr long kIdCapability = 117, kIdCapabilityId = 264;
const Bytes kCapability{0x04, 0x01, 0x02, 0x00, 0xFF};

bool holds(const Bytes& message, const Bytes& part) {
    return !std::ranges::search(message, part).empty();
}

template <typename T>
ConcreteProtocolIE_Field_t ie(long id, long criticality, asn_TYPE_descriptor_t& type, T value) {
    auto out = ngap::make_ie(id, criticality, &type, &value);
    ASN_STRUCT_FREE_CONTENTS_ONLY(type, &value);
    return out;
}
OCTET_STRING_t octets(const Bytes& from) {
    OCTET_STRING_t out{};
    OCTET_STRING_fromBuf(&out, reinterpret_cast<const char*>(from.data()), int(from.size()));
    return out;
}

Bytes initiating(long procedure, InitiatingMessage__value value) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    auto* message = static_cast<InitiatingMessage_t*>(std::calloc(1, sizeof(InitiatingMessage_t)));
    message->procedureCode = procedure;
    message->criticality = Criticality_reject;
    message->value = value;
    pdu.choice.initiatingMessage = message;
    auto out = ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);
    return out;
}

Bytes capability_info(std::uint64_t amf_ue_id, const Bytes& capability) {
    InitiatingMessage__value value{};
    value.present = InitiatingMessage__value_PR_UERadioCapabilityInfoIndication;
    auto& ies = value.choice.UERadioCapabilityInfoIndication.protocolIEs;
    AMF_UE_NGAP_ID_t amf_id{};
    asn_uint642INTEGER(&amf_id, amf_ue_id);
    ngap::add_ie(ies, ie(10, Criticality_reject, asn_DEF_AMF_UE_NGAP_ID, amf_id));
    ngap::add_ie(ies,
                 ie(85, Criticality_reject, asn_DEF_RAN_UE_NGAP_ID, RAN_UE_NGAP_ID_t{kRanUeId}));
    ngap::add_ie(
        ies, ie(kIdCapability, Criticality_ignore, asn_DEF_UERadioCapability, octets(capability)));
    return initiating(44, value);
}
Bytes mapping_request(const std::string& id) {
    InitiatingMessage__value value{};
    value.present = InitiatingMessage__value_PR_UERadioCapabilityIDMappingRequest;
    ngap::add_ie(value.choice.UERadioCapabilityIDMappingRequest.protocolIEs,
                 ie(kIdCapabilityId,
                    Criticality_reject,
                    asn_DEF_UERadioCapabilityID,
                    octets(radio_id::pack(id))));
    return initiating(60, value);
}

// The octets of UE Radio Capability or UE Radio Capability ID in what the AMF has sent.
Bytes octets_in(const Bytes& bytes, long id) {
    auto* pdu = ngap::decode_pdu(bytes);
    if (pdu == nullptr) {
        ADD_FAILURE() << "no NGAP message";
        return {};
    }
    const ConcreteProtocolIE_Container_t* ies = nullptr;
    if (pdu->present == NGAP_PDU_PR_initiatingMessage) {
        const auto& value = pdu->choice.initiatingMessage->value;
        if (value.present == InitiatingMessage__value_PR_InitialContextSetupRequest) {
            ies = value.choice.InitialContextSetupRequest.protocolIEs;
        }
    } else if (pdu->present == NGAP_PDU_PR_successfulOutcome) {
        const auto& value = pdu->choice.successfulOutcome->value;
        if (value.present == SuccessfulOutcome__value_PR_UERadioCapabilityIDMappingResponse) {
            ies = value.choice.UERadioCapabilityIDMappingResponse.protocolIEs;
        }
    }
    EXPECT_NE(ies, nullptr) << "another message";
    Bytes out;
    if (const auto* found = ngap::find_ie(ies, id)) {
        auto* value =
            static_cast<OCTET_STRING_t*>(ngap::decode_ie_value(&asn_DEF_OCTET_STRING, *found));
        out.assign(value->buf, value->buf + value->size);
        ASN_STRUCT_FREE(asn_DEF_OCTET_STRING, value);
    }
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

class RadioCapability : public ::testing::Test {
protected:
    void begin(const json& setting = {{"enabled", true}}) {
        amf_config = config("amf");
        amf_config["radio_capability_ids"].update(setting);
        amf_config["paging_t3513_seconds"] = 1;
        ucmf_config = config("ucmf");
        // A dictionary of its own for each test.
        ucmf_config["state_name"] =
            "ucmf-test-" +
            std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        ucmf_config["version_id"] = 7;

        nrf.emplace(NRF_PATH);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        udr.emplace(UDR_PATH);
        udm.emplace(UDM_PATH);
        ausf.emplace(AUSF_PATH);
        pcf.emplace(PCF_PATH);
        ucmf = start("UCMF", UCMF_PATH, ucmf_config);
        ASSERT_TRUE(nf_test::wait_registered("UCMF", "nucmf-uecm"));
        amf = start("AMF", AMF_PATH, amf_config);
        for (const auto& [type, scope] : {std::pair{"UDR", "nudr-dr"},
                                          std::pair{"UDM", "nudm-ueau"},
                                          std::pair{"AUSF", "nausf-auth"},
                                          std::pair{"PCF", "npcf-am-policy-control"},
                                          std::pair{"AMF", "namf-comm"}}) {
            ASSERT_TRUE(nf_test::wait_registered(type, scope)) << type;
        }
        ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
        ASSERT_TRUE(gnb.ng_setup(0x000909));
    }

    static json config(const std::string& nf) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + nf + ".json");
        return json::parse(in);
    }
    static std::unique_ptr<nf_test::SpawnedProcess>
    start(const std::string& name, const char* path, const json& config) {
        const auto file = ::testing::TempDir() + "radio_" + name + ".json";
        std::ofstream(file) << config.dump(2);
        const auto variable = name + "_CONFIG_FILE";
        ::setenv(variable.c_str(), file.c_str(), 1);
        auto out = std::make_unique<nf_test::SpawnedProcess>(path);
        ::unsetenv(variable.c_str());
        return out;
    }

    // An initial registration; `id` is what the phone still has. Gives the REGISTRATION ACCEPT;
    // `setup` is the message that it came in.
    Bytes register_phone(const std::string& id = {}) {
        uplink = 1;
        downlink = 2;
        const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
        gnb.send_raw(gnb.build_initial_ue_message(kRanUeId, request));
        NgapTestGnb::DownlinkNas dl;
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        amf_ue_id = dl.amf_ue_id;
        const auto challenge = nf_test::parse_authentication_request(dl.nas_pdu);
        if (!challenge.has_value()) {
            ADD_FAILURE() << "no AUTHENTICATION REQUEST";
            return {};
        }
        send_plain(nf_test::build_authentication_response(
            nf_test::compute_res_star(*challenge, kNetworkName).value()));
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), dl));
        keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kNetworkName);
        auto whole = request;
        const Bytes racs{0x10, 2, 0, can}; // 5GMM capability
        whole.insert(whole.end(), racs.begin(), racs.end());
        if (!id.empty()) {
            const auto element = radio_id::element(id);
            whole.insert(whole.end(), element.begin(), element.end());
        }
        send_plain(nf_test::build_security_mode_complete(keys, 0, whole, kImeisv));
        setup = gnb.receive_raw();
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(setup, dl));
        const auto accept = nf_test::open_secured_downlink(keys, 1, dl.nas_pdu);
        if (!accept.has_value() || accept->at(2) != 0x42) {
            ADD_FAILURE() << "no REGISTRATION ACCEPT";
            return {};
        }
        guti = nf_test::extract_guti_from_registration_accept(*accept).value();
        say({0x7E, 0, 0x43}); // REGISTRATION COMPLETE
        return *accept;
    }

    void send_plain(const Bytes& nas) {
        gnb.send_raw(gnb.build_uplink_nas_transport(amf_ue_id, kRanUeId, nas));
    }
    void say(const Bytes& message) { send_plain(nf_test::protect_uplink(keys, uplink++, message)); }
    Bytes hear() {
        const auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        if (pdu.empty() || !NgapTestGnb::extract_downlink_nas(pdu, dl)) {
            return {};
        }
        return nf_test::open_secured_downlink(keys, downlink++, dl.nas_pdu).value_or(Bytes{});
    }
    // The gNB has asked the phone. Gives the ID in the CONFIGURATION UPDATE COMMAND.
    std::string gnb_tells_capability(const Bytes& capability = kCapability) {
        gnb.send_raw(capability_info(amf_ue_id, capability));
        const auto message = hear();
        const Bytes head{0x7E, 0, 0x54, 0xD1};
        if (message.size() <= head.size() ||
            !std::equal(head.begin(), head.end(), message.begin())) {
            ADD_FAILURE() << "no CONFIGURATION UPDATE COMMAND";
            return {};
        }
        say({0x7E, 0, 0x55}); // CONFIGURATION UPDATE COMPLETE
        return radio_id::from_element({message.begin() + 4, message.end()}).value_or("");
    }
    // Idle and back; gives the message that sets up the context at the gNB.
    Bytes idle_and_back() {
        go_idle();
        return come_back();
    }
    Bytes come_back() {
        gnb.send_raw(gnb.build_initial_ue_message(
            kRanUeId, nf_test::build_service_request(keys, uplink++, guti, /*service_type=*/0)));
        auto pdu = gnb.receive_raw();
        NgapTestGnb::DownlinkNas dl;
        EXPECT_TRUE(NgapTestGnb::extract_downlink_nas(pdu, dl));
        amf_ue_id = dl.amf_ue_id;
        ++downlink;
        return pdu;
    }
    void go_idle() {
        gnb.send_raw(NgapTestGnb::build_ue_context_release_request(
            amf_ue_id, kRanUeId, NgapTestGnb::kCauseRadioConnectionWithUeLost));
        EXPECT_FALSE(gnb.receive_raw().empty());
        gnb.send_raw(gnb.build_ue_context_release_complete(amf_ue_id, kRanUeId));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    static sbi_core::http2::ClientResponse ask(const char* method,
                                               const std::string& url,
                                               const json& body = {},
                                               const char* type = "application/json") {
        sbi_core::http2::Client client({.cert_path = CERTS_DIR "/af/cert.pem",
                                        .key_path = CERTS_DIR "/af/key.pem",
                                        .ca_path = CERTS_DIR "/ca/ca.crt",
                                        .verify = {}});
        nf_test::attach_test_tokens(client);
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client.send(req);
        EXPECT_TRUE(resp.has_value()) << resp.error();
        return resp.value_or(sbi_core::http2::ClientResponse{});
    }

    static bool answers(int port) {
        sbi_core::http2::Client client({.cert_path = CERTS_DIR "/af/cert.pem",
                                        .key_path = CERTS_DIR "/af/key.pem",
                                        .ca_path = CERTS_DIR "/ca/ca.crt",
                                        .verify = {}});
        sbi_core::http2::ClientRequest req;
        req.method = "GET";
        req.url = "https://127.0.0.1:" + std::to_string(port) + "/";
        return client.send(req).has_value();
    }

    std::uint8_t can = 0x80; // its octet 4: bit 8, RACS
    json amf_config, ucmf_config;
    std::optional<nf_test::SpawnedProcess> nrf, udr, udm, ausf, pcf;
    std::unique_ptr<nf_test::SpawnedProcess> ucmf, amf;
    NgapTestGnb gnb;
    nf_test::NasKeys keys;
    std::uint64_t amf_ue_id = 0;
    std::uint32_t uplink = 1, downlink = 2;
    Bytes guti, setup;
};

const std::string kMaker = "0000000AB00000000001";
const std::string kFromMaker = "racs"; // stands for an UE-CapabilityRAT-ContainerList
json makers_data(const std::string& id = kMaker) {
    return {{"racsConfigs",
             {{id,
               {{"racsId", id},
                {"racsParam5Gs",
                 aka_crypto::eap::base64_encode(Bytes(kFromMaker.begin(), kFromMaker.end()))},
                {"imeiTacs", json::array({kTac})}}}}}};
}

} // namespace

TEST_F(RadioCapability, WithoutTheUcmfTheAmfKeepsTheCapabilities) {
    ASSERT_NO_FATAL_FAILURE(begin({{"enabled", false}}));
    const auto accept = register_phone("10700000000001");
    EXPECT_TRUE(octets_in(setup, kIdCapability).empty()) << "nobody knows them yet";
    EXPECT_FALSE(holds(accept, Bytes{0xE1}) && accept.back() == 0xE1);
    gnb.send_raw(capability_info(amf_ue_id, kCapability));
    EXPECT_EQ(octets_in(idle_and_back(), kIdCapability), kCapability);
    // A new registration starts anew (TS 23.501 5.4.4.1).
    go_idle();
    register_phone();
    EXPECT_TRUE(octets_in(setup, kIdCapability).empty());
}

TEST_F(RadioCapability, ThePhoneGetsAnIdAndUsesItTheNextTime) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_phone();
    const auto id = gnb_tells_capability();
    EXPECT_EQ(id, "10700000000001") << "Version ID 7";
    const auto back = idle_and_back();
    EXPECT_EQ(octets_in(back, kIdCapability), kCapability);
    EXPECT_TRUE(octets_in(back, kIdCapabilityId).empty()) << "id_to_gnb is off";

    // The phone was off; this AMF is a new one, so only the UCMF can know.
    go_idle();
    amf.reset();
    amf = start("AMF", AMF_PATH, amf_config);
    ucmf.reset(); // and its dictionary has lasted over a restart
    ucmf = start("UCMF", UCMF_PATH, ucmf_config);
    ASSERT_TRUE(nf_test::wait_until_ready([] { return answers(7835) && answers(7778); },
                                          std::chrono::seconds(10)));
    // The NRF gives this AMF a token once it is registered.
    ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-comm"));
    NgapTestGnb again;
    ASSERT_TRUE(again.connect("127.0.0.5", 38412));
    ASSERT_TRUE(again.ng_setup(0x000909));
    // The killed AMF is still at the NRF, so the wait above can end before the new one is
    // registered. Without a token for the UCMF it does not answer the gNB, so the gNB asks for a
    // while.
    for (int i = 0; i < 20; ++i) {
        again.send_raw(mapping_request(id));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_EQ(octets_in(again.receive_raw(), kIdCapability), kCapability);
}

TEST_F(RadioCapability, AKnownIdNeedsNoCapabilitiesFromThePhone) {
    ASSERT_NO_FATAL_FAILURE(begin({{"enabled", true}, {"id_to_gnb", true}}));
    register_phone();
    const auto id = gnb_tells_capability();
    ASSERT_FALSE(id.empty());
    go_idle();
    const auto accept = register_phone(id);
    EXPECT_EQ(octets_in(setup, kIdCapabilityId), radio_id::pack(id));
    EXPECT_TRUE(octets_in(setup, kIdCapability).empty()) << "the ID is in its place";
    EXPECT_FALSE(holds(accept, radio_id::element(id))) << "the phone has it already";
    // A gNB that does not know the ID asks.
    gnb.send_raw(mapping_request(id));
    const auto answer = gnb.receive_raw();
    EXPECT_EQ(octets_in(answer, kIdCapabilityId), radio_id::pack(id));
    EXPECT_EQ(octets_in(answer, kIdCapability), kCapability);
    // Other capabilities, another ID.
    EXPECT_EQ(gnb_tells_capability({1, 2, 3}), "10700000000002");
}

TEST_F(RadioCapability, AnIdThatIsNotKnownIsTakenFromThePhone) {
    ASSERT_NO_FATAL_FAILURE(begin());
    for (const auto* id : {"10600000000001", "107000000000FF"}) { // another Version ID; not given
        const auto accept = register_phone(id);
        EXPECT_EQ(accept.back(), 0xE1) << "no deletion indication for " << id;
        EXPECT_TRUE(octets_in(setup, kIdCapability).empty());
        go_idle();
    }
}

TEST_F(RadioCapability, WithoutAnAnswerOfTheUcmfThePhoneIsRegistered) {
    ASSERT_NO_FATAL_FAILURE(begin({{"enabled", true}, {"timeout_ms", 500}}));
    register_phone();
    const auto id = gnb_tells_capability();
    go_idle();
    ucmf.reset();
    // This AMF knows the ID itself.
    register_phone(id);
    EXPECT_EQ(octets_in(setup, kIdCapability), kCapability);
    go_idle();
    // This one it does not: no reason to take it from the phone.
    const auto accept = register_phone("10700000000002");
    EXPECT_NE(accept.back(), 0xE1);
    EXPECT_TRUE(octets_in(setup, kIdCapability).empty()) << "the gNB has to ask the phone";
    gnb.send_raw(capability_info(amf_ue_id, {9}));
    EXPECT_EQ(octets_in(idle_and_back(), kIdCapability), Bytes{9});
}

TEST_F(RadioCapability, AModelMovesToTheIdsOfItsManufacturer) {
    ASSERT_NO_FATAL_FAILURE(begin());
    register_phone();
    const auto id = gnb_tells_capability();
    go_idle();
    ucmf.reset();
    ucmf_config["manufacturer_operation_tacs"] = json::array({kTac});
    ucmf = start("UCMF", UCMF_PATH, ucmf_config); // tells its AMFs
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto accept = register_phone(id);
            go_idle();
            return accept.back() == 0xE1;
        },
        std::chrono::seconds(10)))
        << "the phone keeps the ID of the network";

    // N57: the manufacturer itself gives the capabilities.
    const std::string base = "https://127.0.0.1:7835/nucmf-provisioning/v1/provisionings";
    const auto made = ask("POST", base, makers_data());
    ASSERT_EQ(made.status, 201) << made.body;
    const auto resource = made.headers.find("location")->second;
    EXPECT_TRUE(resource.starts_with(base + "/")) << resource;
    const auto accept = register_phone(kMaker);
    EXPECT_NE(accept.back(), 0xE1);
    // UERadioAccessCapabilityInformation, unaligned PER: five bits 0, the length, the octets.
    EXPECT_EQ(octets_in(setup, kIdCapability), (Bytes{0x00, 0x23, 0x93, 0x0B, 0x1B, 0x98}));

    // The same ID once more: nothing is provisioned (TS 29.675 4.2.2.2).
    const auto twice = ask("POST", base, makers_data());
    EXPECT_EQ(twice.status, 500);
    EXPECT_EQ(
        json::parse(twice.body),
        json::array({{{"racsIds", json::array({kMaker})}, {"failureCode", "RACS_ID_DUPLICATED"}}}));
    EXPECT_EQ(ask("DELETE", resource).status, 204);
    EXPECT_EQ(ask("GET", resource).status, 404);
}

TEST_F(RadioCapability, TheNefPassesOnWhatAManufacturerGives) {
    ASSERT_NO_FATAL_FAILURE(begin());
    auto nef_config = config("nef");
    nef_config["ucmf_base_url"] = "https://127.0.0.1:7835";
    const auto nef = start("NEF", NEF_PATH, nef_config);
    ASSERT_TRUE(nf_test::wait_registered("NEF", "nnef-pfdmanagement"));
    const std::string base = "https://127.0.0.1:7790/3gpp-racs-pp/v1/maker/provisionings";
    const auto made = ask("POST", base, makers_data());
    ASSERT_EQ(made.status, 201) << made.body;
    const auto self = made.headers.find("location")->second;
    EXPECT_EQ(json::parse(made.body).at("self"), self);
    register_phone(kMaker);
    EXPECT_FALSE(octets_in(setup, kIdCapability).empty()) << "it did not reach the UCMF";

    // The AF sees what the UCMF could not take, and another AF sees nothing.
    const auto twice = ask("POST", base, makers_data());
    EXPECT_EQ(twice.status, 500);
    EXPECT_EQ(json::parse(twice.body).at(0).at("failureCode"), "RACS_ID_DUPLICATED");
    EXPECT_EQ(json::parse(ask("GET", base).body).size(), 1U);
    EXPECT_EQ(
        json::parse(ask("GET", "https://127.0.0.1:7790/3gpp-racs-pp/v1/other/provisionings").body)
            .size(),
        0U);

    const std::string second = "0000000AB00000000002";
    auto change = makers_data(second);
    change["racsConfigs"][kMaker] = nullptr;
    const auto changed = ask("PATCH", self, change, "application/merge-patch+json");
    ASSERT_EQ(changed.status, 200) << changed.body;
    EXPECT_FALSE(json::parse(changed.body).at("racsConfigs").contains(kMaker));
    EXPECT_TRUE(json::parse(ask("GET", self).body).at("racsConfigs").contains(second));
    EXPECT_EQ(ask("DELETE", self).status, 204);
    EXPECT_EQ(ask("GET", self).status, 404);
}

// ADR-0976, TS 23.287 6.5. The lab's subscriber may use V2X over NR as a vehicle (seeded by the
// UDR).
namespace {

struct Pc5 {
    std::string message;         // "setup" or "change"
    std::optional<long> vehicle; // NR V2X Services Authorized: 0 is authorized
    std::optional<long> pedestrian;
    std::vector<long> pqis; // of the PC5 QoS Parameters
    bool lte = false;
};

Pc5 pc5_in(const Bytes& bytes) {
    Pc5 out;
    auto* pdu = ngap::decode_pdu(bytes);
    if (pdu == nullptr || pdu->present != NGAP_PDU_PR_initiatingMessage) {
        ADD_FAILURE() << "no NGAP request";
        return out;
    }
    const auto& value = pdu->choice.initiatingMessage->value;
    const ConcreteProtocolIE_Container_t* ies = nullptr;
    if (value.present == InitiatingMessage__value_PR_InitialContextSetupRequest) {
        out.message = "setup";
        ies = value.choice.InitialContextSetupRequest.protocolIEs;
    } else if (value.present == InitiatingMessage__value_PR_UEContextModificationRequest) {
        out.message = "change";
        ies = value.choice.UEContextModificationRequest.protocolIEs;
    }
    if (const auto* found = ngap::find_ie(ies, 216)) {
        auto* nr = static_cast<NRV2XServicesAuthorized_t*>(
            ngap::decode_ie_value(&asn_DEF_NRV2XServicesAuthorized, *found));
        out.vehicle = nr->vehicleUE != nullptr ? std::optional(*nr->vehicleUE) : std::nullopt;
        out.pedestrian =
            nr->pedestrianUE != nullptr ? std::optional(*nr->pedestrianUE) : std::nullopt;
        ASN_STRUCT_FREE(asn_DEF_NRV2XServicesAuthorized, nr);
    }
    if (const auto* found = ngap::find_ie(ies, 219)) {
        auto* qos = static_cast<PC5QoSParameters_t*>(
            ngap::decode_ie_value(&asn_DEF_PC5QoSParameters, *found));
        for (int i = 0; i < qos->pc5QoSFlowList->list.count; ++i) {
            out.pqis.push_back(qos->pc5QoSFlowList->list.array[i]->pQI);
        }
        ASN_STRUCT_FREE(asn_DEF_PC5QoSParameters, qos);
    }
    out.lte = ngap::find_ie(ies, 215) != nullptr;
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, pdu);
    return out;
}

constexpr const char* kPolicy =
    "https://127.0.0.1:7781/nudr-dr/v2/application-data/serviceParamData/v2x-over-pc5-test";

class V2xOverPc5 : public RadioCapability {
protected:
    // Without the policy of a test that did not come to its end.
    void begin_vehicle() {
        ASSERT_NO_FATAL_FAILURE(begin({{"enabled", false}}));
        (void)ask("DELETE", kPolicy);
    }
};

} // namespace

TEST_F(V2xOverPc5, AVehicleIsAuthorizedAtItsGnb) {
    can = 0x18; // V2XCNPC5 and V2XCEPC5
    ASSERT_NO_FATAL_FAILURE(begin_vehicle());
    register_phone();
    const auto first = pc5_in(setup);
    EXPECT_EQ(first.vehicle, 0);
    EXPECT_EQ(first.pedestrian, 1);
    EXPECT_FALSE(first.lte) << "the subscription has NR alone";
    EXPECT_TRUE(first.pqis.empty()) << "the PCF was not asked yet";

    // The PCF hears of the phone after the registration, and sends its PC5 QoS (config/pcf.json).
    const auto change = pc5_in(gnb.receive_raw());
    EXPECT_EQ(change.message, "change");
    EXPECT_EQ(change.vehicle, 0);
    EXPECT_EQ(change.pqis, std::vector<long>{55});

    const auto back = pc5_in(idle_and_back());
    EXPECT_EQ(back.message, "setup");
    EXPECT_EQ(back.vehicle, 0);
    EXPECT_EQ(back.pqis, std::vector<long>{55}) << "kept by the AMF";
}

TEST_F(V2xOverPc5, APhoneThatDoesNotSayItGetsNothing) {
    can = 0;
    ASSERT_NO_FATAL_FAILURE(begin_vehicle());
    register_phone();
    EXPECT_FALSE(pc5_in(setup).vehicle.has_value());
    const auto back = pc5_in(idle_and_back()); // the next message there is
    EXPECT_FALSE(back.vehicle.has_value());
    EXPECT_TRUE(back.pqis.empty());
}

// TS 23.287 6.2.2, 6.2.4: the V2X policy of the phone itself, in the UE policy containers of the
// PCF and the phone, which the AMF carries.
TEST_F(V2xOverPc5, ThePhoneGetsItsPolicyAndAsksForIt) {
    can = 0x10; // V2XCNPC5
    ASSERT_NO_FATAL_FAILURE(begin_vehicle());
    const auto put = ask("PUT", kPolicy, {{"supi", nf_test::kTestSupi}, {"paramOverPc5", "VjJY"}});
    ASSERT_TRUE(put.status == 200 || put.status == 201 || put.status == 204) << put.body;
    register_phone();
    EXPECT_EQ(pc5_in(gnb.receive_raw()).message, "change");

    // DL NAS TRANSPORT (0x68) with a UE policy container (5): PTI, MANAGE UE POLICY COMMAND.
    const auto command = hear();
    ASSERT_GT(command.size(), 8U);
    EXPECT_EQ(command[2], 0x68);
    EXPECT_EQ(command[3], 5);
    EXPECT_EQ(command[7], 1);
    EXPECT_TRUE(holds(command, {'V', '2', 'X'}));
    say({0x7E, 0, 0x67, 5, 0, 2, command[6], 2}); // MANAGE UE POLICY COMPLETE

    // UE POLICY PROVISIONING REQUEST (TS 24.587 7.2.1) for V2X over PC5, with the phone's own PTI.
    say({0x7E, 0, 0x67, 5, 0, 4, 0x21, 5, 1, 1});
    const auto answer = hear();
    ASSERT_GT(answer.size(), 8U);
    EXPECT_EQ(answer[6], 0x21);
    EXPECT_EQ(answer[7], 1);
    EXPECT_TRUE(holds(answer, {'V', '2', 'X'}));
    EXPECT_EQ(ask("DELETE", kPolicy).status, 204);
}

// ADR-0998, TS 23.502 4.2.4.3: a changed policy pages an idle phone. When it does not answer, the
// PCF asks the AMF to say when it is there again.
TEST_F(V2xOverPc5, AnIdlePhoneIsPagedForItsPolicyOrGetsItWhenItComesBack) {
    can = 0x10; // V2XCNPC5
    ASSERT_NO_FATAL_FAILURE(begin_vehicle());
    const auto set = [&](const char* text) {
        const auto put =
            ask("PUT", kPolicy, {{"supi", nf_test::kTestSupi}, {"paramOverPc5", text}});
        ASSERT_TRUE(put.status == 200 || put.status == 201 || put.status == 204) << put.body;
    };
    ASSERT_NO_FATAL_FAILURE(set("VjJY")); // "V2X"
    register_phone();
    EXPECT_EQ(pc5_in(gnb.receive_raw()).message, "change");
    const auto first = hear();
    ASSERT_TRUE(holds(first, {'V', '2', 'X'}));
    say({0x7E, 0, 0x67, 5, 0, 2, first.at(6), 2}); // MANAGE UE POLICY COMPLETE
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    constexpr long kPaging = 24;
    go_idle();
    ASSERT_NO_FATAL_FAILURE(set("TkVX")); // "NEW"
    EXPECT_EQ(NgapTestGnb::summarize(gnb.receive_raw()).procedure_code, kPaging);
    EXPECT_EQ(pc5_in(come_back()).message, "setup");
    const auto paged = hear();
    ASSERT_TRUE(holds(paged, {'N', 'E', 'W'}));
    say({0x7E, 0, 0x67, 5, 0, 2, paged.at(6), 2});
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    go_idle();
    ASSERT_NO_FATAL_FAILURE(set("RU5E")); // "END"
    EXPECT_EQ(NgapTestGnb::summarize(gnb.receive_raw()).procedure_code, kPaging);
    std::this_thread::sleep_for(std::chrono::seconds(3)); // T3513, and the PCF asks
    EXPECT_EQ(pc5_in(come_back()).message, "setup");
    const auto late = hear();
    ASSERT_TRUE(holds(late, {'E', 'N', 'D'})) << "the PCF did not hear that the phone is back";
    EXPECT_EQ(ask("DELETE", kPolicy).status, 204);
}

// ADR-0977, TS 29.510 table 6.2.3.2.3.1-1.
TEST_F(V2xOverPc5, ThePcfIsFoundByItsSupport) {
    ASSERT_NO_FATAL_FAILURE(begin_vehicle());
    const auto search = [](const std::string& query) {
        return ask("GET",
                   "https://127.0.0.1:7777/nnrf-disc/v1/"
                   "nf-instances?target-nf-type=PCF&requester-nf-type=AMF&" +
                       query);
    };
    const auto found = [&](const std::string& query) {
        const auto answer = search(query);
        EXPECT_EQ(answer.status, 200) << answer.body;
        return json::parse(answer.body).at("nfInstances").size();
    };
    EXPECT_EQ(found("v2x-support-ind=true"), 1U);
    EXPECT_EQ(found("v2x-support-ind=false"), 0U);
    EXPECT_EQ(found("v2x-capability=%7B%22nrV2x%22%3Atrue%7D"), 1U);
    EXPECT_EQ(found("prose-support-ind=true"), 0U);
    EXPECT_EQ(search("v2x-support-ind=maybe").status, 400);
    EXPECT_EQ(search("v2x-capability=nr").status, 400);
}
