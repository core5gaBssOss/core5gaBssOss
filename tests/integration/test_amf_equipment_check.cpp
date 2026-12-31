// ADR-0894, N17: during the initial registration the AMF asks the phone for its IMEISV and the
// 5G-EIR about it (TS 23.502 4.2.2.2.2 steps 11 and 12). Real NRF, UDR, UDM, AUSF, PCF, 5G-EIR and
// AMF; the phone and the gNB are the test's own.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "enabler_peers.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "ue_nas_driver.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;

constexpr const char* kServingNetworkName = "5G:mnc070.mcc999.3gppnetwork.org";
constexpr std::uint8_t kRegistrationAccept = 0x42;
constexpr std::uint8_t kRegistrationReject = 0x44;
constexpr std::uint8_t kIllegalMe = 6;

// config/<name>.json with changes, for the program that starts while this object is there.
class Config {
public:
    Config(const std::string& name, const char* variable, const json& changes)
        : variable_(variable) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + name + ".json");
        auto config = json::parse(in);
        config.merge_patch(changes);
        const auto path = ::testing::TempDir() + "equipment_check_" + name + ".json";
        std::ofstream(path) << config.dump(2);
        ::setenv(variable, path.c_str(), 1);
    }
    ~Config() { ::unsetenv(variable_); }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;

private:
    const char* variable_;
};

struct Lab {
    explicit Lab(const json& equipment_check,
                 bool with_eir = true,
                 const json& told_parameters = json::object())
        : amf_config(
              "amf",
              "AMF_CONFIG_FILE",
              json{{"equipment_check", equipment_check}, {"told_parameters", told_parameters}}) {
        if (with_eir) {
            eir = std::make_unique<nf_test::SpawnedProcess>(EIR_PATH);
        }
    }

    Config amf_config;
    Config eir_config{"eir",
                      "EIR_CONFIG_FILE",
                      json{{"equipment_lists",
                            {{"permitted", {"43708161"}},
                             {"prohibited", {"43708161258161"}},
                             {"tracked", {"43708161258162"}}}}}};
    nf_test::SpawnedProcess nrf{NRF_PATH};
    nf_test::SpawnedProcess udr{UDR_PATH};
    nf_test::SpawnedProcess udm{UDM_PATH};
    nf_test::SpawnedProcess ausf{AUSF_PATH};
    nf_test::SpawnedProcess pcf{PCF_PATH};
    nf_test::SpawnedProcess amf{AMF_PATH};
    std::unique_ptr<nf_test::SpawnedProcess> eir;
};

void wait_for(const std::vector<std::string>& urls) {
    sbi_core::http2::Client client(sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    });
    for (const auto& url : urls) {
        bool reachable = false;
        for (int attempt = 0; attempt < 200 && !reachable; ++attempt) {
            sbi_core::http2::ClientRequest req;
            req.method = "GET";
            req.url = url;
            reachable = client.send(req).has_value();
            if (!reachable) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
        ASSERT_TRUE(reachable) << url;
    }
    ASSERT_TRUE(nf_test::wait_ue_can_register())
        << "the AMF or the UDM never registered at the NRF";
}

struct Outcome {
    bool imeisv_requested = false;
    std::vector<std::uint8_t> answer; // REGISTRATION ACCEPT or REJECT, deciphered
};

void register_phone(NgapTestGnb& gnb,
                    std::uint32_t ran_ue_id,
                    const std::string& imeisv,
                    Outcome& out) {
    const auto request = nf_test::build_registration_request(nf_test::kTestSupi);
    gnb.send_raw(gnb.build_initial_ue_message(ran_ue_id, request));
    NgapTestGnb::DownlinkNas nas;
    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto challenge = nf_test::parse_authentication_request(nas.nas_pdu);
    ASSERT_TRUE(challenge.has_value());
    const auto res_star = nf_test::compute_res_star(*challenge, kServingNetworkName);
    ASSERT_TRUE(res_star.has_value());
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, ran_ue_id, nf_test::build_authentication_response(*res_star)));

    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto keys = nf_test::derive_nas_keys(*challenge, nf_test::kTestSupi, kServingNetworkName);
    // SECURITY MODE COMMAND is not ciphered: the IMEISV request is its last octet, if there.
    out.imeisv_requested = nas.nas_pdu.back() == 0xE1;
    gnb.send_raw(gnb.build_uplink_nas_transport(
        nas.amf_ue_id, ran_ue_id, nf_test::build_security_mode_complete(keys, 0, request, imeisv)));

    ASSERT_TRUE(NgapTestGnb::extract_downlink_nas(gnb.receive_raw(), nas));
    const auto plain = nf_test::open_secured_downlink(keys, 1, nas.nas_pdu);
    ASSERT_TRUE(plain.has_value());
    ASSERT_GE(plain->size(), 4U);
    out.answer = *plain;
}

// One phone after another at one lab; each entry is an IMEISV and the message it must get.
void check(const Lab& lab,
           const std::vector<std::pair<std::string, std::uint8_t>>& phones,
           bool asked = true) {
    std::vector<std::string> urls{"https://127.0.0.1:7781/",
                                  "https://127.0.0.1:7780/",
                                  "https://127.0.0.1:7782/",
                                  "https://127.0.0.1:7783/"};
    if (lab.eir != nullptr) {
        urls.emplace_back("https://127.0.0.1:7792/");
    }
    ASSERT_NO_FATAL_FAILURE(wait_for(urls));
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(0x000094));
    std::uint32_t ran_ue_id = 1;
    for (const auto& [imeisv, message] : phones) {
        SCOPED_TRACE("IMEISV " + imeisv);
        Outcome outcome;
        ASSERT_NO_FATAL_FAILURE(register_phone(gnb, ran_ue_id++, imeisv, outcome));
        EXPECT_EQ(outcome.imeisv_requested, asked);
        EXPECT_EQ(outcome.answer[2], message);
        if (message == kRegistrationReject) {
            EXPECT_EQ(outcome.answer[3], kIllegalMe);
        }
    }
}

const std::string kPermitted = "4370816199999901";
const std::string kProhibited = "4370816125816151";
const std::string kTracked = "4370816125816251";
const std::string kUnknown = "3569380356438001";

} // namespace

// A phone that is accepted comes last: the gNB of the test answers nothing after the accept.
TEST(AmfEquipmentCheck, AProhibitedPhoneIsRefusedAndAPermittedOneRegisters) {
    const Lab lab(json{{"enabled", true}});
    check(lab, {{kProhibited, kRegistrationReject}, {kPermitted, kRegistrationAccept}});
}

TEST(AmfEquipmentCheck, ATrackedPhoneRegisters) {
    const Lab lab(json{{"enabled", true}, {"unknown_equipment", "reject"}});
    check(lab,
          {{kUnknown, kRegistrationReject},
           {"", kRegistrationReject}, // asked, but gave none
           {kTracked, kRegistrationAccept}});
}

TEST(AmfEquipmentCheck, AnUnknownPhoneRegistersWhenTheOperatorAllowsIt) {
    const Lab lab(json{{"enabled", true}});
    check(lab, {{kUnknown, kRegistrationAccept}});
}

TEST(AmfEquipmentCheck, WithoutA5gEirTheOperatorsChoiceHolds) {
    const Lab lab(json{{"enabled", true}, {"no_answer", "reject"}}, /*with_eir=*/false);
    check(lab, {{kPermitted, kRegistrationReject}});
}

TEST(AmfEquipmentCheck, SwitchedOffNobodyIsAsked) {
    const Lab lab(json{{"enabled", false}});
    check(lab, {{kProhibited, kRegistrationAccept}}, /*asked=*/false);
}

// ADR-1046: the CHF is told parameters of the radio's messages, about the customer of the phone.
// Those of the first message wait until the AMF knows who it is.
TEST(AmfToldMessages, ThePriceKnowsWhyAndWhereAPhoneCame) {
    nf_test::Peers chf;
    const auto rule = [](const char* message, const char* parameter, const char* fact) {
        return json{{"operation", std::string("NGAP ") + message},
                    {"parameter", parameter},
                    {"subject", "ue"},
                    {"fact", fact}};
    };
    const auto nas = [&](const char* message, const char* parameter, const char* fact) {
        auto one = rule("", parameter, fact);
        one["operation"] = std::string("NAS ") + message;
        return one;
    };
    const Lab lab(
        json{{"enabled", true}}, // so that the phone tells its IMEISV
        /*with_eir=*/false,
        {{"chf_base_url", chf.base()},
         {"rules",
          {rule("InitialUEMessage", "message:/RRCEstablishmentCause", "why"),
           rule("InitialUEMessage",
                "message:/UserLocationInformation/userLocationInformationNR/tAI/tAC",
                "area"),
           rule("InitialUEMessage",
                "message:/UserLocationInformation/userLocationInformationNR/tAI/pLMNIdentity",
                "network"),
           rule("DownlinkNASTransport", "message:/RAN-UE-NGAP-ID", "sent"),
           // ADR-1050: what the phone and the AMF say to each other. The first message is not
           // ciphered, the last two are.
           nas("REGISTRATION-REQUEST", "message:/5GS-registration-type", "came-for"),
           nas("SECURITY-MODE-COMPLETE", "message:/IMEISV", "phone"),
           nas("REGISTRATION-ACCEPT", "message:/Allowed-NSSAI/sst", "slice")}}});
    ASSERT_TRUE(nf_test::wait_until_ready([] { return nf_test::register_chf(); },
                                          std::chrono::seconds(20)));
    check(lab, {{kPermitted, kRegistrationAccept}}, /*asked=*/true);
    const auto told = [&](const char* fact) {
        nf_test::wait_until_ready([&] { return !chf.facts(nf_test::kTestSupi, fact).empty(); },
                                  std::chrono::seconds(10));
        const auto all = chf.facts(nf_test::kTestSupi, fact);
        return all.empty() ? json() : all.front();
    };
    EXPECT_EQ(told("why"), "mo-Signalling");
    EXPECT_EQ(told("area"), "000001");
    EXPECT_EQ(told("network"), "999-70");
    EXPECT_EQ(told("sent"), 1);
    EXPECT_EQ(told("came-for").get<int>() & 7, 1) << "initial registration (9.11.3.7)";
    EXPECT_EQ(told("phone"), "4573806191999909f1") << "9.11.3.4: IMEISV";
    EXPECT_EQ(told("slice"), 1);
}
