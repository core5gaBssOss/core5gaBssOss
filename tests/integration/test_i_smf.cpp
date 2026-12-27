// ADR-0922 and ADR-0923, N16a and N38: a PDU session of an I-SMF and an SMF
// (TS 23.502 4.23.5.1, 4.3.3.3, 4.3.4.3). Real: the NRF and both SMFs. The test is the AMF with the
// UE and the gNB, the PCF, and one UPF for each SMF.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include "PDUSessionResourceModifyResponseTransfer.h"
#include "QosFlowAddOrModifyResponseItem.h"
#include "QosFlowAddOrModifyResponseList.h"
}
#include "ngap_core/ngap_codec.hpp"
#include "scripted_upf.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace http2 = sbi_core::http2;
using Bytes = std::vector<std::uint8_t>;

const std::string kSupi = "imsi-999700000000922";
const std::string kSessions = "/nsmf-pdusession/v1/sm-contexts";
constexpr std::uint16_t kISmfUpfPort = 8815;
constexpr std::uint32_t kPortStep = kISmfUpfPort - 8805;
constexpr std::uint16_t kNextUpfPort = 8825; // of the I-SMF in the next area
constexpr std::uint32_t kNextStep = kNextUpfPort - 8805;

http2::TlsConfig tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

bool has(const Bytes& in, const Bytes& what) {
    return std::search(in.begin(), in.end(), what.begin(), what.end()) != in.end();
}

Bytes teid(std::uint32_t value) {
    return {static_cast<std::uint8_t>(value >> 24),
            static_cast<std::uint8_t>(value >> 16),
            static_cast<std::uint8_t>(value >> 8),
            static_cast<std::uint8_t>(value)};
}

// PDU Session Resource Modify Response Transfer (TS 38.413 9.3.4.4): the gNB took this QoS flow.
Bytes modify_response(long qfi) {
    PDUSessionResourceModifyResponseTransfer_t transfer{};
    QosFlowAddOrModifyResponseList_t list{};
    QosFlowAddOrModifyResponseItem_t item{};
    item.qosFlowIdentifier = qfi;
    ASN_SEQUENCE_ADD(&list.list, &item);
    transfer.qosFlowAddOrModifyResponseList = &list;
    auto out = ngap::encode_value(&asn_DEF_PDUSessionResourceModifyResponseTransfer, &transfer);
    std::free(static_cast<void*>(list.list.array));
    return out;
}

struct ToUe {
    Bytes n1;
    Bytes n2;
};

class ISmf : public ::testing::Test {
protected:
    ISmf() : peers_(ioc_, "127.0.0.1", 0, tls()) {
        peers_.add_route("POST",
                         "/namf-comm/v1/ue-contexts/{id}/n1-n2-messages",
                         [this](const http2::Request& req) {
                             ToUe sent;
                             const auto parts = sbi_core::multipart::parse(
                                 req.headers.find("content-type")->second, req.body);
                             for (const auto& part : *parts) {
                                 auto& to = part.content_id == "n2SmInfo" ? sent.n2 : sent.n1;
                                 if (part.content_id.has_value()) {
                                     to.assign(part.body.begin(), part.body.end());
                                 }
                             }
                             const std::lock_guard lock(mutex_);
                             to_ue_.push_back(std::move(sent));
                             return http2::Response::json(
                                 200, json{{"cause", "N1_N2_TRANSFER_INITIATED"}}.dump());
                         });
        peers_.add_route("POST", "/status/{session}", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            ended_.push_back(req.path_params.at("session"));
            http2::Response resp;
            resp.status = 204;
            return resp;
        });
        peers_.add_route(
            "POST", "/npcf-smpolicycontrol/v1/sm-policies", [this](const http2::Request& req) {
                const std::lock_guard lock(mutex_);
                policies_.push_back(json::parse(req.body));
                auto resp = http2::Response::json(
                    201,
                    json{{"sessRules",
                          {{"default",
                            {{"sessRuleId", "default"},
                             {"authSessAmbr", {{"uplink", "10 Mbps"}, {"downlink", "20 Mbps"}}},
                             {"authDefQos",
                              {{"5qi", 9},
                               {"arp",
                                {{"priorityLevel", 8},
                                 {"preemptCap", "NOT_PREEMPT"},
                                 {"preemptVuln", "PREEMPTABLE"}}}}}}}}}}
                        .dump());
                resp.headers.emplace("location", "/npcf-smpolicycontrol/v1/sm-policies/1");
                return resp;
            });
        peers_.add_route("POST",
                         "/npcf-smpolicycontrol/v1/sm-policies/{id}/delete",
                         [this](const http2::Request&) {
                             const std::lock_guard lock(mutex_);
                             ++policies_ended_;
                             http2::Response resp;
                             resp.status = 204;
                             return resp;
                         });
        const auto keep = [this](std::vector<json>& where, const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            where.push_back(json::parse(req.body));
        };
        // ADR-0924: the EASDF.
        const std::string contexts = "/neasdf-dnscontext/v1/dns-contexts";
        peers_.add_route("POST", contexts, [=, this](const http2::Request& req) {
            keep(dns_contexts_, req);
            auto resp = http2::Response::json(201, json{{"easdfIpv4Addr", "10.77.7.7"}}.dump());
            resp.headers.emplace("location", contexts + "/1");
            return resp;
        });
        const auto done = [] {
            http2::Response resp;
            resp.status = 204;
            return resp;
        };
        peers_.add_route("PATCH", contexts + "/{id}", [=, this](const http2::Request& req) {
            keep(dns_patches_, req);
            return done();
        });
        peers_.add_route("DELETE", contexts + "/{id}", [=, this](const http2::Request&) {
            const std::lock_guard lock(mutex_);
            ++dns_ended_;
            return done();
        });
        // And the CHF: it grants everybody `granted_` octets.
        const std::string charging = "/nchf-convergedcharging/v3/chargingdata";
        const auto grant = [this](const http2::Request& req, int status) {
            const auto body = json::parse(req.body);
            json units = json::array();
            const std::lock_guard lock(mutex_);
            for (const auto& usage : body.value("multipleUnitUsage", json::array())) {
                units.push_back({{"ratingGroup", usage.at("ratingGroup")},
                                 {"resultCode", "SUCCESS"},
                                 {"grantedUnit", {{"totalVolume", granted_}}}});
            }
            return http2::Response::json(
                status,
                json{{"invocationTimeStamp", body.at("invocationTimeStamp")},
                     {"invocationSequenceNumber", body.at("invocationSequenceNumber")},
                     {"multipleUnitInformation", units}}
                    .dump());
        };
        peers_.add_route("POST", charging, [=, this](const http2::Request& req) {
            auto resp = grant(req, 201);
            resp.headers.emplace("location", peer() + charging + "/1");
            return resp;
        });
        peers_.add_route("POST", charging + "/{id}/update", [=, this](const http2::Request& req) {
            keep(charged_, req);
            return grant(req, 200);
        });
        peers_.add_route("POST", charging + "/{id}/release", [=, this](const http2::Request& req) {
            keep(charging_ended_, req);
            return done();
        });
        peers_.start();
        thread_ = std::jthread([this] { ioc_.run(); });
    }
    ~ISmf() override { ioc_.stop(); }

    std::string peer() const { return "https://127.0.0.1:" + std::to_string(peers_.local_port()); }

    static nf_test::SpawnedProcess start_smf(const char* name, const json& changes) {
        std::ifstream in(CONFIG_DIR "/smf.json");
        auto config = json::parse(in);
        config.update(changes);
        config["state_name"] = name;
        const auto file = ::testing::TempDir() + name + ".json";
        std::ofstream(file) << config.dump(2);
        ::setenv("SMF_CONFIG_FILE", file.c_str(), 1);
        nf_test::SpawnedProcess out(SMF_PATH);
        ::unsetenv("SMF_CONFIG_FILE");
        return out;
    }

    void SetUp() override {
        nrf_.emplace(NRF_PATH);
        ASSERT_TRUE(nf_test::wait_tcp_listening(7777));
        for (const auto& [id, type] : {std::pair{"00000000-0000-4000-8000-000000092201", "AMF"},
                                       {"00000000-0000-4000-8000-000000092202", "PCF"},
                                       {"00000000-0000-4000-8000-000000092203", "UPF"}}) {
            if (!near_a_site_ || std::string_view(type) != "UPF") { // its profile comes below
                nf_test::register_test_nf(id, type);
            }
        }
        common_ = {{"pcf_base_url", peer()}, {"amf_base_url", peer()}, {"charging_enabled", false}};
        if (near_a_site_) {
            nf_test::register_test_nf("00000000-0000-4000-8000-000000092204", "EASDF");
            nf_test::register_test_nf("00000000-0000-4000-8000-000000092205", "CHF");
            http2::ClientRequest put;
            put.method = "PUT";
            const std::string upf = "00000000-0000-4000-8000-000000092203";
            put.url = "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/" + upf;
            put.headers.emplace("content-type", "application/json");
            put.body =
                json{
                    {"nfInstanceId", upf},
                    {"nfType", "UPF"},
                    {"nfStatus", "REGISTERED"},
                    {"ipv4Addresses", {"127.0.0.1"}},
                    {"upfInfo",
                     {{"sNssaiUpfInfoList",
                       {{{"sNssai", {{"sst", 1}}},
                         {"dnnUpfInfoList", {{{"dnn", "internet"}, {"dnaiList", {"site-1"}}}}}}}}}}}
                    .dump();
            const auto registered = nf_test::test_af_client().send(put);
            ASSERT_TRUE(registered.has_value());
            ASSERT_LT(registered->status, 300) << registered->body;
            common_["edge_discovery"] = {{"easdf_base_url", peer()},
                                         {"dnns", {"internet"}},
                                         {"sites",
                                          {{{"dnai", "site-1"},
                                            {"domains", {"video.example"}},
                                            {"servers", {"10.99.1.0/24"}},
                                            {"client_subnet", "198.51.100.0/24"},
                                            {"rating_group", 2},
                                            {"five_qi", 8}}}}};
            common_["charging_enabled"] = true;
            common_["chf_base_url"] = peer();
        }
        auto far = common_;
        far["n4u"] = {{"bind_address", "127.0.0.1"}, {"advertised_ipv4", "127.0.0.1"}};
        smf_.emplace(start_smf("smf-of-the-dnn", far));
        auto here = common_;
        here.update({{"port", 7879},
                     {"self_base_url", kISmf},
                     {"metrics_bind_address", "127.0.0.1:9879"},
                     {"pfcp_bind_port", 8816},
                     {"upf_pfcp_port", kISmfUpfPort},
                     {"n4u", {{"bind_address", "127.0.0.2"}, {"advertised_ipv4", "127.0.0.2"}}}});
        i_smf_.emplace(start_smf("i-smf", here));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7779));
        ASSERT_TRUE(nf_test::wait_tcp_listening(7879));
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                return upf_.association_node_id().has_value() &&
                       i_upf_.association_node_id().has_value();
            },
            20s));
        std::this_thread::sleep_for(300ms); // the SMFs have the answers
        nf_test::attach_test_tokens(client_);
    }

    http2::ClientResponse
    post(const std::string& url, const std::string& body, const std::string& type) {
        http2::ClientRequest req;
        req.method = "POST";
        req.url = url;
        req.headers.emplace("content-type", type);
        req.body = body;
        const auto resp = client_.send(req);
        EXPECT_TRUE(resp.has_value()) << url << ": " << (resp.has_value() ? "" : resp.error());
        return resp.has_value() ? *resp : http2::ClientResponse{};
    }
    http2::ClientResponse open(int session, const std::string& dnn, std::uint8_t pti) {
        Bytes request{0x2E, static_cast<std::uint8_t>(session), pti, 0xC1, 0xFF, 0xFF, 0x91};
        if (near_a_site_) { // it asks for a DNS server (TS 24.008 10.5.6.3)
            request.insert(request.end(), {0x7B, 0, 4, 0x80, 0x00, 0x0D, 0});
        }
        const auto body = sbi_core::multipart::encode(
            {{.content_type = "application/json",
              .content_id = std::nullopt,
              .body = json{{"localOffloadingMgtAllowedInd", near_a_site_},
                           {"servingNfId", "00000000-0000-4000-8000-000000092201"},
                           {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                           {"anType", "3GPP_ACCESS"},
                           {"smContextStatusUri", peer() + "/status/" + std::to_string(session)},
                           {"supi", kSupi},
                           {"pduSessionId", session},
                           {"dnn", dnn},
                           {"sNssai", {{"sst", 1}}},
                           {"smfUri", "https://127.0.0.1:1/nsmf-pdusession/v1"},
                           {"additionalSmfUri", {"https://127.0.0.1:7779/nsmf-pdusession/v1"}},
                           {"n1SmMsg", {{"contentId", "n1"}}}}
                          .dump()},
             {.content_type = "application/vnd.3gpp.5gnas",
              .content_id = "n1",
              .body = std::string(request.begin(), request.end())}});
        return post(kISmf + kSessions, body.body, body.content_type_header);
    }
    // The AMF passes on what the UE (N1) or the gNB (N2) says.
    http2::ClientResponse from_ue(const std::string& ref, const Bytes& message) {
        return modify(ref, {{"n1SmMsg", {{"contentId", "x"}}}}, "5gnas", message);
    }
    http2::ClientResponse
    from_gnb(const std::string& ref, const std::string& type, const Bytes& transfer) {
        return modify(
            ref, {{"n2SmInfo", {{"contentId", "x"}}}, {"n2SmInfoType", type}}, "ngap", transfer);
    }
    http2::ClientResponse
    modify(const std::string& ref, const json& what, const std::string& kind, const Bytes& bytes) {
        const auto body = sbi_core::multipart::encode(
            {{.content_type = "application/json", .content_id = std::nullopt, .body = what.dump()},
             {.content_type = "application/vnd.3gpp." + kind,
              .content_id = "x",
              .body = std::string(bytes.begin(), bytes.end())}});
        return post(at_ + kSessions + "/" + ref + "/modify", body.body, body.content_type_header);
    }
    // The PCF starts a voice call with a QoS flow of its own.
    std::string a_call() const {
        const json call{
            {"resourceUri", peer() + "/npcf-smpolicycontrol/v1/sm-policies/1"},
            {"smPolicyDecision",
             {{"pccRules",
               {{"voice",
                 {{"pccRuleId", "voice"},
                  {"precedence", 10},
                  {"flowInfos",
                   {{{"flowDescription", "permit out 17 from 10.9.9.9 5004 to assigned"},
                     {"flowDirection", "BIDIRECTIONAL"}}}},
                  {"refQosData", {"voice"}}}}}},
              {"qosDecs",
               {{"voice",
                 {{"qosId", "voice"},
                  {"5qi", 1},
                  {"maxbrUl", "96 Kbps"},
                  {"maxbrDl", "96 Kbps"},
                  {"gbrUl", "48 Kbps"},
                  {"gbrDl", "48 Kbps"},
                  {"arp",
                   {{"priorityLevel", 2},
                    {"preemptCap", "MAY_PREEMPT"},
                    {"preemptVuln", "NOT_PREEMPTABLE"}}}}}}}}}};
        return call.dump();
    }
    template <typename F> auto locked(const F& read) {
        const std::lock_guard lock(mutex_);
        return read();
    }
    std::size_t told() {
        return locked([this] { return to_ue_.size(); });
    }
    bool wait(const std::function<bool()>& done) {
        return nf_test::wait_until_ready(done, 8s, 20ms);
    }
    static std::string ref_of(const http2::ClientResponse& resp) {
        const auto at = resp.headers.find("location");
        return at == resp.headers.end() ? "" : at->second.substr(at->second.find_last_of('/') + 1);
    }

    // N38: the AMF asks the I-SMF at `to` to take the session over from the one at `at_`.
    http2::ClientResponse take_over(const std::string& to, const std::string& ref, bool active) {
        json body{{"servingNfId", "00000000-0000-4000-8000-000000092201"},
                  {"servingNetwork", {{"mcc", "999"}, {"mnc", "70"}}},
                  {"anType", "3GPP_ACCESS"},
                  {"smContextStatusUri", peer() + "/status/5"},
                  {"supi", kSupi},
                  {"pduSessionId", 5},
                  {"dnn", "internet"},
                  {"sNssai", {{"sst", 1}}},
                  {"smfUri", "https://127.0.0.1:7779/nsmf-pdusession/v1"},
                  {"smContextRef", at_ + kSessions + "/" + ref}};
        if (active) {
            body["upCnxState"] = "ACTIVATING";
        }
        const auto sent = sbi_core::multipart::encode({{.content_type = "application/json",
                                                        .content_id = std::nullopt,
                                                        .body = body.dump()}});
        return post(to + kSessions, sent.body, sent.content_type_header);
    }

    static inline const std::string kISmf = "https://127.0.0.1:7879";
    static inline const std::string kNext = "https://127.0.0.1:7979";
    std::string at_ = kISmf; // the I-SMF that the AMF talks to
    json common_;
    boost::asio::io_context ioc_;
    http2::Server peers_;
    std::mutex mutex_;
    std::vector<ToUe> to_ue_;
    std::vector<std::string> ended_;
    std::vector<json> policies_;
    int policies_ended_ = 0;
    bool near_a_site_ = false; // ADR-0924: with a site, an EASDF and charging
    std::vector<json> dns_contexts_, dns_patches_, charged_, charging_ended_;
    int dns_ended_ = 0;
    std::uint64_t granted_ = 5000000;
    std::jthread thread_;
    nf_test::ScriptedUpf upf_;
    nf_test::ScriptedUpf i_upf_{{boost::asio::ip::address_v4::loopback(), 8816}, kISmfUpfPort};
    http2::Client client_{tls()};
    std::optional<nf_test::SpawnedProcess> nrf_, smf_, i_smf_;
};

TEST_F(ISmf, ASessionThroughAnISmfFromItsStartToItsEnd) {
    // The first SMF of the AMF's list does not answer, the second one does.
    const auto opened = open(5, "internet", 7);
    ASSERT_EQ(opened.status, 201) << opened.body;
    const auto ref = ref_of(opened);
    EXPECT_EQ(json::parse(opened.body).at("smfUri"), "https://127.0.0.1:7779/nsmf-pdusession/v1");

    // The UE gets the answer to its own request, and the gNB the tunnel of the UPF near it.
    ASSERT_EQ(told(), 1U);
    const auto accept = locked([this] { return to_ue_[0]; });
    ASSERT_GT(accept.n1.size(), 8U);
    EXPECT_EQ(Bytes(accept.n1.begin(), accept.n1.begin() + 4), (Bytes{0x2E, 5, 7, 0xC2}));
    EXPECT_TRUE(has(accept.n1, {0x29, 5, 1, 10, 45})) << "an address of the SMF of the DNN";
    EXPECT_TRUE(has(accept.n2, teid(nf_test::kUlTeid + kPortStep)));
    // The two UPFs have each other's tunnel, and only the SMF of the DNN asked the PCF.
    ASSERT_FALSE(upf_.modifications().empty());
    EXPECT_TRUE(has(upf_.modifications().back(), teid(nf_test::kFromAnchorTeid + kPortStep)));
    ASSERT_FALSE(i_upf_.modifications().empty());
    EXPECT_TRUE(has(i_upf_.modifications().back(), teid(nf_test::kUlTeid)));
    EXPECT_FALSE(
        nf_test::ScriptedUpf::creates(i_upf_.establishment(), pfcp_core::IeType::CreateQer));
    ASSERT_EQ(locked([this] { return policies_.size(); }), 1U);

    // The gNB's tunnel.
    EXPECT_EQ(from_gnb(ref,
                       "PDU_RES_SETUP_RSP",
                       {0x00, 0x03, 0xE0, 127, 0, 0, 1, 0x00, 0x00, 0xAA, 0xAB, 0x00, 0x09})
                  .status,
              204);
    EXPECT_TRUE(has(i_upf_.modifications().back(), teid(0xAAAB)));

    // The UE goes idle and comes back.
    const auto json_body = [&](const json& body) {
        return post(kISmf + kSessions + "/" + ref + "/modify", body.dump(), "application/json");
    };
    EXPECT_EQ(json_body({{"upCnxState", "DEACTIVATED"}}).status, 200);
    const auto waiting = told();
    i_upf_.send_downlink_data_report(i_upf_.cp_seid().value());
    ASSERT_TRUE(wait([&] { return told() == waiting + 1; })) << "no paging";
    const auto back = json_body({{"upCnxState", "ACTIVATING"}});
    EXPECT_EQ(back.status, 200);
    const auto tunnel = teid(nf_test::kUlTeid + kPortStep);
    EXPECT_NE(back.body.find(std::string(tunnel.begin(), tunnel.end())), std::string::npos);
    EXPECT_EQ(from_gnb(ref,
                       "PDU_RES_SETUP_RSP",
                       {0x00, 0x03, 0xE0, 127, 0, 0, 1, 0x00, 0x00, 0xAA, 0xAC, 0x00, 0x09})
                  .status,
              204);

    // The PCF starts a call at the SMF of the DNN: the UE and the gNB hear of it, and that SMF's
    // UPF gets the new rule when the gNB has taken it.
    const auto notify =
        locked([this] { return policies_[0].at("notificationUri").get<std::string>(); });
    const auto before = told();
    const auto rules = upf_.modifications().size();
    EXPECT_EQ(post(notify + "/update", a_call(), "application/json").status, 204);
    ASSERT_TRUE(wait([&] { return told() == before + 1; })) << "no command for the UE";
    const auto command = locked([this] { return to_ue_.back(); });
    EXPECT_EQ(Bytes(command.n1.begin(), command.n1.begin() + 4), (Bytes{0x2E, 5, 0, 0xCB}));
    EXPECT_FALSE(command.n2.empty());
    EXPECT_EQ(upf_.modifications().size(), rules) << "before the gNB's answer";
    EXPECT_EQ(from_gnb(ref, "PDU_RES_MOD_RSP", modify_response(1)).status, 204);
    ASSERT_TRUE(wait([&] { return upf_.modifications().size() == rules + 1; }));
    EXPECT_TRUE(
        nf_test::ScriptedUpf::creates(upf_.modifications().back(), pfcp_core::IeType::CreateQer));
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 0, 0xCC}).status, 204);

    // The UE ends the session.
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 9, 0xD1}).status, 204);
    ASSERT_TRUE(wait([&] { return told() == before + 2; })) << "no release command";
    EXPECT_EQ(locked([this] { return to_ue_.back().n1; }), (Bytes{0x2E, 5, 9, 0xD3, 36}));
    EXPECT_FALSE(locked([this] { return to_ue_.back().n2; }).empty());
    EXPECT_TRUE(locked([this] { return ended_; }).empty()) << "the UE has not answered";
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 9, 0xD4}).status, 204);
    ASSERT_TRUE(wait([&] { return locked([this] { return ended_.size() == 1; }); }));
    EXPECT_TRUE(wait([&] { return locked([this] { return policies_ended_ == 1; }); }));
    EXPECT_EQ(upf_.deletions(), 1U);
    EXPECT_EQ(i_upf_.deletions(), 1U);
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 9, 0xD1}).status, 404);
}

TEST_F(ISmf, TheSessionGoesOnAtTheISmfOfTheNextArea) {
    nf_test::ScriptedUpf next_upf{{boost::asio::ip::address_v4::loopback(), 8817}, kNextUpfPort};
    auto there = common_;
    there.update({{"port", 7979},
                  {"self_base_url", kNext},
                  {"metrics_bind_address", "127.0.0.1:9979"},
                  {"pfcp_bind_port", 8817},
                  {"upf_pfcp_port", kNextUpfPort},
                  {"n4u", {{"bind_address", "127.0.0.3"}, {"advertised_ipv4", "127.0.0.3"}}}});
    const auto next_smf = start_smf("next-i-smf", there);
    ASSERT_TRUE(nf_test::wait_tcp_listening(7979));
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return next_upf.association_node_id().has_value(); }, 20s));
    std::this_thread::sleep_for(300ms);

    const auto opened = open(5, "internet", 7);
    ASSERT_EQ(opened.status, 201) << opened.body;
    const auto old_ref = ref_of(opened);
    const auto to_gnb = [&](const std::string& ref, std::uint8_t id) {
        return from_gnb(ref,
                        "PDU_RES_SETUP_RSP",
                        {0x00, 0x03, 0xE0, 127, 0, 0, 1, 0x00, 0x00, 0xAA, id, 0x00, 0x09})
            .status;
    };
    ASSERT_EQ(to_gnb(old_ref, 0xAB), 204);
    ASSERT_EQ(post(kISmf + kSessions + "/" + old_ref + "/modify",
                   json{{"upCnxState", "DEACTIVATED"}}.dump(),
                   "application/json")
                  .status,
              200);

    // A context that is not there: nothing is set up.
    EXPECT_EQ(take_over(kNext, "nobody", true).status, 504);
    EXPECT_EQ(next_upf.establishments(), 0U);

    // The UE comes back with data in the next area.
    const auto moved = take_over(kNext, old_ref, true);
    ASSERT_EQ(moved.status, 201) << moved.body;
    const auto ref = ref_of(moved);
    const auto tunnel = teid(nf_test::kUlTeid + kNextStep);
    EXPECT_NE(moved.body.find("PDU_RES_SETUP_REQ"), std::string::npos);
    EXPECT_NE(moved.body.find(std::string(tunnel.begin(), tunnel.end())), std::string::npos);
    EXPECT_TRUE(has(next_upf.modifications().back(), teid(nf_test::kUlTeid)));
    EXPECT_TRUE(has(upf_.modifications().back(), teid(nf_test::kFromAnchorTeid + kNextStep)))
        << "the UPF of the DNN sends the packets to the new one";
    // The old I-SMF lets go of its own part only.
    EXPECT_EQ(post(kISmf + kSessions + "/" + old_ref + "/release",
                   json{{"ismfReleaseOnly", true}}.dump(),
                   "application/json")
                  .status,
              204);
    EXPECT_EQ(i_upf_.deletions(), 1U);
    EXPECT_EQ(upf_.deletions(), 0U);
    EXPECT_EQ(locked([this] { return policies_ended_; }), 0);
    at_ = kNext;
    EXPECT_EQ(to_gnb(ref, 0xAC), 204);
    EXPECT_TRUE(has(next_upf.modifications().back(), teid(0xAAAC)));

    // The SMF of the DNN tells the new one of a call.
    const auto notify =
        locked([this] { return policies_[0].at("notificationUri").get<std::string>(); });
    const auto before = told();
    EXPECT_EQ(post(notify + "/update", a_call(), "application/json").status, 204);
    ASSERT_TRUE(wait([&] { return told() == before + 1; })) << "no command for the UE";
    const auto rules = upf_.modifications().size();
    EXPECT_EQ(from_gnb(ref, "PDU_RES_MOD_RSP", modify_response(1)).status, 204);
    ASSERT_TRUE(wait([&] { return upf_.modifications().size() == rules + 1; }));
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 0, 0xCC}).status, 204);

    // Back to the first area: the gNB there hears of both QoS flows.
    const auto again = take_over(kISmf, ref, true);
    ASSERT_EQ(again.status, 201) << again.body;
    EXPECT_GT(again.body.size(), moved.body.size());
    EXPECT_EQ(post(kNext + kSessions + "/" + ref + "/release",
                   json{{"ismfReleaseOnly", true}}.dump(),
                   "application/json")
                  .status,
              204);
    EXPECT_EQ(next_upf.deletions(), 1U);
    at_ = kISmf;
    const auto last_ref = ref_of(again);

    // The UE ends the session.
    const auto told_before = told();
    EXPECT_EQ(from_ue(last_ref, {0x2E, 5, 9, 0xD1}).status, 204);
    ASSERT_TRUE(wait([&] { return told() == told_before + 1; })) << "no release command";
    EXPECT_EQ(from_ue(last_ref, {0x2E, 5, 9, 0xD4}).status, 204);
    ASSERT_TRUE(wait([&] { return locked([this] { return ended_.size() == 1; }); }));
    EXPECT_TRUE(wait([&] { return locked([this] { return policies_ended_ == 1; }); }));
    EXPECT_EQ(upf_.deletions(), 1U);
    EXPECT_EQ(i_upf_.deletions(), 2U);
}

// ADR-0924, N88a (TS 23.548 6.10.2): traffic leaves at the I-SMF's UPF, and the anchor SMF pays for
// it out of the quota that its CHF gave.
class ISmfNearASite : public ISmf {
protected:
    ISmfNearASite() { near_a_site_ = true; }

    // The octets that were charged to the site's rating group in these requests.
    static std::uint64_t octets_of_site(const std::vector<json>& requests) {
        std::uint64_t out = 0;
        for (const auto& request : requests) {
            for (const auto& unit : request.value("multipleUnitUsage", json::array())) {
                for (const auto& used : unit.value("usedUnitContainer", json::array())) {
                    if (unit.at("ratingGroup") == 2) {
                        out = std::max(out, used.value("totalVolume", std::uint64_t{0}));
                    }
                }
            }
        }
        return out;
    }
    // The ID in the first Create URR of a message; 0 without one.
    static std::uint32_t urr_in(const Bytes& message, pfcp_core::IeType type) {
        const auto ies = pfcp_core::decode_ies(message);
        const auto* group =
            ies.has_value() ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(type)) : nullptr;
        const auto inner = group != nullptr ? pfcp_core::decode_ies(group->value) : std::nullopt;
        const auto* id =
            inner.has_value()
                ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::UrrId))
                : nullptr;
        return id != nullptr ? static_cast<std::uint32_t>(id->value[2] << 8U | id->value[3]) : 0;
    }
    std::size_t with(nf_test::ScriptedUpf& upf, pfcp_core::IeType type) {
        const auto all = upf.modifications();
        return static_cast<std::size_t>(std::ranges::count_if(
            all, [&](const auto& one) { return nf_test::ScriptedUpf::creates(one, type); }));
    }
    // The EASDF has an answer with a server of the site.
    int dns_answer(const std::string& ref) {
        const auto notify =
            locked([this] { return dns_contexts_.at(0).at("notifyUri").get<std::string>(); });
        EXPECT_NE(notify.find(ref), std::string::npos);
        return post(
                   notify,
                   json{
                       {"eventreportList",
                        {{{"timestamp", "2026-12-27T08:00:00Z"},
                          {"dnsRspReport",
                           {{"fqdn", "cdn.video.example"}, {"easIpv4Addresses", {"10.99.1.5"}}}}}}}}
                       .dump(),
                   "application/json")
            .status;
    }
};

TEST_F(ISmfNearASite, TrafficLeavesThereAndTheAnchorChargesIt) {
    const auto opened = open(5, "internet", 7);
    ASSERT_EQ(opened.status, 201) << opened.body;
    const auto ref = ref_of(opened);
    // The UE's DNS server is the I-SMF's EASDF, which got the UE's address afterwards.
    ASSERT_EQ(told(), 1U);
    const auto accept = locked([this] { return to_ue_[0].n1; });
    EXPECT_TRUE(has(accept, {0x00, 0x0D, 4, 10, 77, 7, 7}));
    ASSERT_EQ(locked([this] { return dns_contexts_.size(); }), 1U) << "the anchor needs none";
    EXPECT_EQ(locked([this] { return dns_contexts_[0].at("ueIpv4Addr"); }), "0.0.0.0");
    ASSERT_EQ(locked([this] { return dns_patches_.size(); }), 1U);
    const auto patch = locked([this] { return dns_patches_[0]; });
    EXPECT_EQ(patch[0].at("path"), "/ueIpv4Addr");
    EXPECT_EQ(patch[0].at("value").get<std::string>().substr(0, 6), "10.45.");
    // The I-SMF's UPF is an uplink classifier now, and the anchor's sends it the packets.
    EXPECT_EQ(i_upf_.establishments(), 2U);
    EXPECT_EQ(i_upf_.deletions(), 1U);
    EXPECT_TRUE(has(upf_.modifications().back(), teid(nf_test::kFromAnchorTeid + kPortStep)));
    EXPECT_EQ(from_gnb(ref,
                       "PDU_RES_SETUP_RSP",
                       {0x00, 0x03, 0xE0, 127, 0, 0, 1, 0x00, 0x00, 0xAA, 0xAB, 0x00, 0x09})
                  .status,
              204);
    EXPECT_TRUE(has(i_upf_.modifications().back(), teid(0xAAAB)));

    // A server of the site: the anchor's rules come, with the quota for it, and then the UE hears.
    const auto before = told();
    EXPECT_EQ(dns_answer(ref), 204);
    ASSERT_TRUE(wait([&] { return told() == before + 1; })) << "no command for the UE";
    EXPECT_EQ(with(i_upf_, pfcp_core::IeType::CreateUrr), 0U) << "before the gNB's answer";
    EXPECT_EQ(locked([this] { return dns_patches_.size(); }), 1U);
    EXPECT_EQ(from_gnb(ref, "PDU_RES_MOD_RSP", modify_response(8)).status, 204);
    ASSERT_TRUE(wait([&] { return with(i_upf_, pfcp_core::IeType::CreateUrr) == 1; }));
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 0, 0xCC}).status, 204);
    ASSERT_TRUE(wait([&] { return locked([this] { return dns_patches_.size() == 2; }); }));
    Bytes rules;
    for (const auto& one : i_upf_.modifications()) {
        if (nf_test::ScriptedUpf::creates(one, pfcp_core::IeType::CreateUrr)) {
            rules = one;
        }
    }
    const auto urr = urr_in(rules, pfcp_core::IeType::CreateUrr);
    EXPECT_GE(urr, 256U);
    const std::string flow = "permit out ip from 10.99.1.0/24 to assigned";
    EXPECT_TRUE(has(rules, Bytes(flow.begin(), flow.end())));
    EXPECT_TRUE(has(rules, {0x00, 0x4C, 0x4B, 0x40})) << "the 5000000 octets of the CHF";
    EXPECT_EQ(with(upf_, pfcp_core::IeType::CreateUrr), 0U);

    // Half of it is used: the anchor charges it and gets more, which reaches the UPF.
    i_upf_.send_usage_report(i_upf_.cp_seid().value(), urr, 0, 4000000);
    ASSERT_TRUE(wait([&] { return with(i_upf_, pfcp_core::IeType::UpdateUrr) == 1; }));
    EXPECT_EQ(locked([this] { return octets_of_site(charged_); }), 4000000U);
    EXPECT_TRUE(wait([&] { return i_upf_.report_responses() == 1; }));
    EXPECT_EQ(urr_in(i_upf_.modifications().back(), pfcp_core::IeType::UpdateUrr), urr);

    // Another I-SMF does not get this session.
    EXPECT_EQ(take_over(kISmf, ref, false).status, 403);

    // The AMF ends it: what was used since then is in the last charging request.
    i_upf_.usage_on_removal({{urr, 4100000}});
    EXPECT_EQ(post(kISmf + kSessions + "/" + ref + "/release", "{}", "application/json").status,
              204);
    ASSERT_TRUE(wait([&] { return locked([this] { return charging_ended_.size() == 1; }); }));
    EXPECT_EQ(locked([this] { return octets_of_site(charging_ended_); }), 4100000U);
    EXPECT_EQ(upf_.deletions(), 1U);
    EXPECT_EQ(i_upf_.deletions(), 2U);
    EXPECT_TRUE(wait([&] { return locked([this] { return dns_ended_ == 1; }); }));
}

// No data beyond the grant: without quota for the site the flow stays closed there.
TEST_F(ISmfNearASite, WithoutQuotaNothingLeavesThereAndTheAnchorEndsIt) {
    const auto opened = open(5, "internet", 7);
    ASSERT_EQ(opened.status, 201) << opened.body;
    const auto ref = ref_of(opened);
    EXPECT_EQ(from_gnb(ref,
                       "PDU_RES_SETUP_RSP",
                       {0x00, 0x03, 0xE0, 127, 0, 0, 1, 0x00, 0x00, 0xAA, 0xAB, 0x00, 0x09})
                  .status,
              204);
    locked([this] { return granted_ = 0; });
    const auto before = told();
    EXPECT_EQ(dns_answer(ref), 204);
    ASSERT_TRUE(wait([&] { return told() == before + 1; }));
    EXPECT_EQ(from_gnb(ref, "PDU_RES_MOD_RSP", modify_response(8)).status, 204);
    ASSERT_TRUE(wait([&] { return with(i_upf_, pfcp_core::IeType::CreateQer) == 1; }));
    bool closed = false;
    for (const auto& one : i_upf_.modifications()) {
        closed = closed || has(one, {0x00, 0x19, 0x00, 0x01, 0x05}); // Gate Status, both ways
    }
    EXPECT_TRUE(closed);

    // The UE ends it at the anchor, which takes its rules back first.
    const auto told_before = told();
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 9, 0xD1}).status, 204);
    ASSERT_TRUE(wait([&] { return told() == told_before + 1; })) << "no release command";
    EXPECT_GE(with(i_upf_, pfcp_core::IeType::RemovePdr), 1U);
    EXPECT_EQ(from_ue(ref, {0x2E, 5, 9, 0xD4}).status, 204);
    ASSERT_TRUE(wait([&] { return locked([this] { return ended_.size() == 1; }); }));
    EXPECT_EQ(i_upf_.deletions(), 2U);
    EXPECT_EQ(upf_.deletions(), 1U);
}

TEST_F(ISmf, TheAmfOrANewSessionEndsItAndARefusalReachesTheUe) {
    // The SMF of the DNN has no addresses for this one: its 5GSM cause is what the UE gets.
    const auto refused = open(6, "no-such-dnn", 3);
    EXPECT_EQ(refused.status, 403);
    const Bytes answer(refused.body.begin(), refused.body.end());
    EXPECT_TRUE(has(answer, {0x2E, 6, 3, 0xC3})) << refused.body;
    EXPECT_FALSE(has(answer, {0x2E, 6, 3, 0xC3, 38})) << "38 is for no answer at all";
    EXPECT_EQ(i_upf_.deletions(), 1U) << "nothing stays at the I-SMF's UPF";

    const auto first = open(5, "internet", 1);
    ASSERT_EQ(first.status, 201) << first.body;
    // The UE lost it and asks again: the old one goes, and nobody tells the AMF of an end.
    const auto second = open(5, "internet", 2);
    ASSERT_EQ(second.status, 201) << second.body;
    EXPECT_TRUE(wait([&] { return locked([this] { return policies_ended_ == 1; }); }));
    EXPECT_TRUE(wait([&] { return i_upf_.deletions() == 2; }));
    EXPECT_TRUE(locked([this] { return ended_; }).empty());
    const auto release = [&](const std::string& ref) {
        return post(kISmf + kSessions + "/" + ref + "/release", "{}", "application/json").status;
    };
    EXPECT_EQ(release(ref_of(first)), 404);

    // Somebody who knows the session's number but not its key.
    const auto stranger =
        post(kISmf + "/nsmf-pdusession/v1/passed-pdu-sessions/" + ref_of(second) + "/key/modify",
             json{{"requestIndication", "NW_REQ_PDU_SES_REL"}}.dump(),
             "application/json");
    EXPECT_EQ(stranger.status, 404);
    EXPECT_EQ(i_upf_.deletions(), 2U);

    EXPECT_EQ(release(ref_of(second)), 204);
    EXPECT_EQ(locked([this] { return policies_ended_; }), 2);
    EXPECT_EQ(upf_.deletions(), 2U);
    EXPECT_EQ(i_upf_.deletions(), 3U);
}

} // namespace
