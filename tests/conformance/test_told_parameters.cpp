// ADR-1044: a parameter of any SBI operation is told to the CHF by a setting.
#include "sbi_core/common_settings.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/told_parameters.hpp"

#include <boost/asio/io_context.hpp>

#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/ngap_json.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <Cause.h>
#include <InitiatingMessage.h>
#include <RAN-UE-NGAP-ID.h>
#include <UEContextReleaseRequest.h>
#include <UserLocationInformation.h>
}

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;

// The NF as the NRF knows it: another one gets no token.
constexpr const char* kInstance = "5f0c1e8a-3b1d-4f7e-9c55-000000001044";

http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

struct Running {
    Running() : server(io, "127.0.0.1", 0, tls()) {}
    void start() {
        server.start();
        thread = std::thread([this] { io.run(); });
    }
    ~Running() {
        io.stop();
        if (thread.joinable()) {
            thread.join();
        }
    }
    std::string root() const { return "https://127.0.0.1:" + std::to_string(server.local_port()); }

    boost::asio::io_context io;
    http2::Server server;
    std::thread thread;
};

// Stands for the NRF, which gives a token, and for the CHF, which takes the facts.
struct Charging : Running {
    Charging() {
        server.add_route("POST", "/oauth2/token", [](const http2::Request& req) {
            if (!req.body.contains(std::string("nfInstanceId=") + kInstance)) {
                return http2::Response::json(400, R"({"error":"invalid_client"})");
            }
            return http2::Response::json(
                200, R"({"access_token":"t","token_type":"Bearer","expires_in":300})");
        });
        server.add_route(
            "PUT", "/chf-admin/v1/facts/{subject}/{fact}", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex);
                facts[req.path_params.at("subject") + " " + req.path_params.at("fact")] =
                    json::parse(req.body);
                http2::Response resp;
                resp.status = 204;
                return resp;
            });
        start();
    }
    json fact(const std::string& name) {
        const std::lock_guard lock(mutex);
        const auto it = facts.find(name);
        return it == facts.end() ? json() : it->second.at("value");
    }
    json wait_for(const std::string& name) {
        for (int i = 0; i < 500 && fact(name).is_null(); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        return fact(name);
    }
    std::mutex mutex;
    std::map<std::string, json> facts;
};

json rule(const std::string& parameter, const std::string& subject, const std::string& fact) {
    return {{"operation", "POST /nsmf-pdusession/v1/sm-contexts/{ref}/modify"},
            {"parameter", parameter},
            {"subject", subject},
            {"fact", fact}};
}

// An NF that knows nothing of charging.
struct Nf : Running {
    explicit Nf(Charging& charging) : charging_(charging) {
        server.set_nf_instance_id(kInstance);
        server.add_route(
            "POST", "/nsmf-pdusession/v1/sm-contexts/{ref}/modify", [this](const http2::Request&) {
                known_before = charging_.fact("imsi-1 access");
                return http2::Response::json(status, R"({"upCnxState":"ACTIVATED"})");
            });
    }
    json setting(json rules) const {
        return {{"chf_base_url", charging_.root()}, {"rules", std::move(rules)}};
    }
    long call(const std::string& body) {
        http2::Client client(tls());
        http2::ClientRequest r;
        r.method = "POST";
        r.url = root() + "/nsmf-pdusession/v1/sm-contexts/7/modify?why=test";
        r.headers.emplace("content-type", "application/json");
        r.headers.emplace("3gpp-Sbi-Max-Rsp-Time", "900");
        r.body = body;
        const auto resp = client.send(r);
        return resp.has_value() ? resp->status : 0;
    }
    Charging& charging_;
    int status = 200;
    json known_before;
};

constexpr const char* kBody =
    R"({"supi":"imsi-1","anType":"NON_3GPP_ACCESS","sNssai":{"sst":1,"sd":"00000A"},
        "ueLocation":{"nrLocation":{"tai":{"tac":"00a1"}}},"pei":null,"arp":{"priorityLevel":5}})";

} // namespace

TEST(ToldParameters, AnyParameterOfAnOperationIsToldToTheChf) {
    Charging charging;
    Nf nf(charging);
    auto first = rule("request:/anType", "request:/supi", "access");
    first["first"] = true;
    // As nf_config::load gives it to the server.
    ::setenv(
        "SBI_TOLD_PARAMETERS",
        json{{"setting",
              nf.setting({first,
                          rule("request:/ueLocation/nrLocation/tai/tac", "request:/supi", "tac"),
                          rule("request:/arp/priorityLevel", "request:/sNssai", "priority"),
                          rule("response:/upCnxState", "path:ref", "state"),
                          rule("query:why", "network", "why"),
                          rule("header:3gpp-Sbi-Max-Rsp-Time", "network", "time"),
                          rule("request:/arp", "network", "object"),
                          rule("request:/missing", "network", "missing")})},
             {"nrf_base_url", charging.root()}}
            .dump()
            .c_str(),
        1);
    nf.start();
    ASSERT_EQ(nf.call(kBody), 200);
    EXPECT_EQ(nf.known_before, "NON_3GPP_ACCESS") << "told before the operation is carried out";
    EXPECT_EQ(charging.wait_for("network time"), "900"); // the last of them
    EXPECT_EQ(charging.fact("imsi-1 tac"), "00a1");
    EXPECT_EQ(charging.fact("slice-1-00000a priority"), 5);
    EXPECT_EQ(charging.fact("7 state"), "ACTIVATED");
    EXPECT_EQ(charging.fact("network why"), "test");
    EXPECT_EQ(charging.facts.size(), 6U) << "an object and what is missing have no value";
}

TEST(ToldParameters, ARefusedOperationSaysNothingAndAnOperatorChangesTheRulesAtAnyTime) {
    Charging charging;
    Nf nf(charging);
    nf.start();
    ASSERT_EQ(nf.call(kBody), 200) << "without rules";

    const json settings{
        {"nrf_base_url", charging.root()},
        {"told_parameters", nf.setting({rule("request:/anType", "request:/supi", "access")})}};
    sbi_core::apply_common_settings(nf.server, settings);
    nf.status = 403;
    ASSERT_EQ(nf.call(kBody), 403);
    nf.status = 200;
    ASSERT_EQ(nf.call(R"({"supi":"imsi-2","anType":"3GPP_ACCESS"})"), 200);
    EXPECT_EQ(charging.wait_for("imsi-2 access"), "3GPP_ACCESS");
    EXPECT_TRUE(charging.fact("imsi-1 access").is_null());

    auto wrong = settings;
    wrong["told_parameters"]["rules"][0]["operation"] = "POST /not/here";
    EXPECT_THROW(sbi_core::apply_common_settings(nf.server, wrong), std::runtime_error);
    ASSERT_EQ(nf.call(R"({"supi":"imsi-3","anType":"3GPP_ACCESS"})"), 200);
    EXPECT_EQ(charging.wait_for("imsi-3 access"), "3GPP_ACCESS") << "the rules before stay";
}

TEST(ToldParameters, ASettingThatCannotWorkIsRefused) {
    const auto wrong = [](json change) {
        auto one = rule("request:/a", "network", "f");
        one.merge_patch(change);
        try {
            sbi_core::parse_told_parameters({{"rules", {one}}});
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    EXPECT_FALSE(wrong(json::object()));
    EXPECT_FALSE(wrong({{"forget_after_minutes", 60}, {"first", true}}));
    for (const auto& change : {json{{"operation", "/a"}},
                               json{{"parameter", "a"}},
                               json{{"parameter", "request:"}},
                               json{{"parameter", "request:a/b"}},
                               json{{"parameter", "path:"}},
                               json{{"subject", "a b"}},
                               json{{"subject", nullptr}},
                               json{{"fact", "a/b"}},
                               json{{"forget_after_minutes", 0}},
                               json{{"first", "yes"}},
                               json{{"first", true}, {"parameter", "response:/a"}},
                               json{{"more", 1}}}) {
        EXPECT_TRUE(wrong(change)) << change;
    }
    EXPECT_THROW(sbi_core::parse_told_parameters(json::array()), std::runtime_error);
    EXPECT_THROW(sbi_core::parse_told_parameters({{"rules", 5}}), std::runtime_error);
}

// ADR-1046.
TEST(ToldParameters, AMessageOfAnotherProtocolIsToldInTheSameWay) {
    Charging charging;
    Running nf;
    nf.server.add_told_protocol({"NGAP", ngap::unknown_parameter});
    nf.start();
    const auto message_rule = [](const char* message, const char* parameter, const char* subject) {
        return json{{"operation", std::string("NGAP ") + message},
                    {"parameter", parameter},
                    {"subject", subject},
                    {"fact", "why"}};
    };
    const auto set = [&](json one) {
        nf.server.set_told_parameters({{"chf_base_url", charging.root()}, {"rules", {one}}},
                                      charging.root());
    };
    EXPECT_EQ(nf.server.told_parameters(), nullptr);
    const auto why = message_rule("UEContextReleaseRequest", "message:/Cause/radioNetwork", "ue");
    EXPECT_THROW(set(why), std::runtime_error) << "without an identity the NRF gives no token";
    nf.server.set_nf_instance_id(kInstance);
    set(why);
    const auto told = nf.server.told_parameters();
    ASSERT_NE(told, nullptr);
    EXPECT_TRUE(told->wants("NGAP"));
    EXPECT_FALSE(told->wants("NGAP", "InitialUEMessage"));
    const json content{{"Cause", {{"radioNetwork", "user-inactivity"}}}};
    told->tell_message("NGAP", "UEContextReleaseRequest", content, "");
    told->tell_message("NGAP", "InitialUEMessage", content, "imsi-2");
    told->tell_message("NGAP", "UEContextReleaseRequest", content, "imsi-1");
    EXPECT_EQ(charging.wait_for("imsi-1 why"), "user-inactivity");
    EXPECT_TRUE(charging.fact("imsi-2 why").is_null());

    EXPECT_THROW(set(message_rule("NoSuchMessage", "message:/Cause", "ue")), std::runtime_error);
    EXPECT_THROW(set(message_rule("UEContextReleaseRequest", "message:/Reason", "ue")),
                 std::runtime_error);
    EXPECT_THROW(set(message_rule("UEContextReleaseRequest", "message:/Cause", "message:/X")),
                 std::runtime_error);
    EXPECT_THROW(set(message_rule("UEContextReleaseRequest", "request:/Cause", "ue")),
                 std::runtime_error);
    auto http = rule("request:/anType", "ue", "x");
    EXPECT_THROW(set(http), std::runtime_error) << "ue is for messages";
    http = rule("message:/anType", "network", "x");
    EXPECT_THROW(set(http), std::runtime_error);
    EXPECT_EQ(nf.server.told_parameters(), told) << "a refused setting changes nothing";
}

// The names and values of TS 38.413, from a message that is really encoded.
TEST(NgapNames, AMessageIsReadByItsNames) {
    NGAP_PDU_t pdu{};
    pdu.present = NGAP_PDU_PR_initiatingMessage;
    auto& initiating = ngap::ensure(pdu.choice.initiatingMessage);
    initiating.procedureCode = 42; // id-UEContextReleaseRequest
    initiating.criticality = Criticality_ignore;
    initiating.value.present = InitiatingMessage__value_PR_UEContextReleaseRequest;
    auto& request = initiating.value.choice.UEContextReleaseRequest;
    RAN_UE_NGAP_ID_t ran = 4000000000UL;
    ngap::add_ie(request.protocolIEs,
                 ngap::make_ie(85, Criticality_reject, &asn_DEF_RAN_UE_NGAP_ID, &ran));
    Cause_t cause{};
    cause.present = Cause_PR_radioNetwork;
    cause.choice.radioNetwork = CauseRadioNetwork_user_inactivity;
    ngap::add_ie(request.protocolIEs,
                 ngap::make_ie(15, Criticality_ignore, &asn_DEF_Cause, &cause));
    const auto bytes = ngap::encode_pdu(pdu);
    ASN_STRUCT_FREE_CONTENTS_ONLY(asn_DEF_NGAP_PDU, &pdu);

    NGAP_PDU_t* read = ngap::decode_pdu(bytes);
    ASSERT_NE(read, nullptr);
    EXPECT_EQ(ngap::message_name(*read), "UEContextReleaseRequest");
    EXPECT_EQ(
        ngap::message_json(*read),
        (json{{"RAN-UE-NGAP-ID", 4000000000UL}, {"Cause", {{"radioNetwork", "user-inactivity"}}}}));
    ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, read);

    EXPECT_FALSE(ngap::unknown_parameter("InitialUEMessage", "/RRCEstablishmentCause").has_value());
    EXPECT_TRUE(ngap::unknown_parameter("InitialUEMessage", "/Cause").has_value());
    EXPECT_TRUE(ngap::unknown_parameter("InitialUEMessage", "").has_value());
}
