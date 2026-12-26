// ADR-0910, N50: an authority warns and the gNBs of the area broadcast it (TS 23.041 9A.2). The
// gNBs are scripted; CBCF, AMF and NRF are real.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "warning_answers.hpp"

#include <gtest/gtest.h>

namespace {

using nf_test::NgapTestGnb;
using nlohmann::json;
namespace warning = ngap::warning;

constexpr const char* kCbcf = "https://127.0.0.1:7836/cbcf/v1/warnings";
constexpr const char* kTransfer = "https://127.0.0.1:7778/namf-comm/v1/non-ue-n2-messages/transfer";
constexpr std::uint32_t kFirst = 0x000910, kSecond = 0x000911;

json tracking_area(const char* tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}
json request(const std::string& text = "Leave the coast.") {
    return {
        {"messageIdentifier", 4380}, {"text", text}, {"language", "en"}, {"repetitionSeconds", 10}};
}

class PublicWarning : public ::testing::Test {
protected:
    void SetUp() override {
        cbcf_config = config("cbcf");
        cbcf_config["state_name"] =
            "cbcf-test-" +
            std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        cbcf_config["amf_refresh_seconds"] = 2;
        cbcf_config["amf_retry_seconds"] = 1;
        nrf.emplace(NRF_PATH);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        amf.emplace(AMF_PATH);
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-comm"));
        ASSERT_TRUE(first.connect("127.0.0.5", 38412));
        ASSERT_TRUE(first.ng_setup(kFirst, 1));
        ASSERT_TRUE(second.connect("127.0.0.5", 38412));
        ASSERT_TRUE(second.ng_setup(kSecond, 2));
        start_cbcf();
    }

    static json config(const std::string& nf) {
        std::ifstream in(std::string(CONFIG_DIR) + "/" + nf + ".json");
        return json::parse(in);
    }
    void start_cbcf() {
        cbcf.reset();
        const auto file = ::testing::TempDir() + "warning_cbcf.json";
        std::ofstream(file) << cbcf_config.dump(2);
        ::setenv("CBCF_CONFIG_FILE", file.c_str(), 1);
        cbcf.emplace(CBCF_PATH);
        ::unsetenv("CBCF_CONFIG_FILE");
        ASSERT_TRUE(eventually([] {
            const auto resp = send("GET", "https://127.0.0.1:7836/cbcf/v1/amfs");
            if (resp.status != 200) {
                return false;
            }
            const auto amfs = json::parse(resp.body).at("amfs");
            return amfs.size() == 1 && amfs[0].at("subscribed") == true;
        })) << "the CBCF has no subscription at the AMF";
    }

    static bool eventually(const std::function<bool()>& done, int seconds = 20) {
        for (int i = 0; i < seconds * 10; ++i) {
            if (done()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return false;
    }

    // As `who`, by its certificate.
    static sbi_core::http2::ClientResponse send(const char* method,
                                                const std::string& url,
                                                const json& body = {},
                                                const std::string& who = "cbe") {
        const auto dir = std::string(CERTS_DIR) + "/" + who;
        sbi_core::http2::Client client({.cert_path = dir + "/cert.pem",
                                        .key_path = dir + "/key.pem",
                                        .ca_path = CERTS_DIR "/ca/ca.crt",
                                        .verify = {}});
        sbi_core::http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type", "application/json");
            req.body = body.dump();
        }
        return client.send(req).value_or(sbi_core::http2::ClientResponse{});
    }
    static json warn(const json& body) {
        const auto resp = send("POST", kCbcf, body);
        EXPECT_EQ(resp.status, 201) << resp.body;
        return resp.status == 201 ? json::parse(resp.body) : json::object();
    }
    static std::string url_of(const json& made) {
        return std::string(kCbcf) + "/" + made.at("id").get<std::string>();
    }
    static json shown(const std::string& url) { return json::parse(send("GET", url).body); }

    // The next warning message at a gNB; it has `cells` in the area.
    static warning::Message hear(NgapTestGnb& gnb, const std::vector<std::uint64_t>& cells = {}) {
        const auto pdu = gnb.receive_raw();
        const auto message = warning::read(pdu);
        if (!message.has_value()) {
            ADD_FAILURE() << "no warning message, " << pdu.size() << " octets";
            return {};
        }
        gnb.send_raw(nf_test::warning_answer(
            message->procedure, message->message_id, message->serial, cells));
        return *message;
    }

    json cbcf_config;
    std::optional<nf_test::SpawnedProcess> nrf, amf, cbcf;
    NgapTestGnb first, second;
};

} // namespace

TEST_F(PublicWarning, GoesToTheGnbsOfTheAreaAndIsUpdatedAndCancelled) {
    auto r = request();
    r["area"] = {
        {"trackingAreas", json::array({tracking_area("000001"), tracking_area("00abcd")})}};
    const auto made = warn(r);
    const auto url = url_of(made);
    EXPECT_EQ(made.at("serialNumber"), 0x4000);
    EXPECT_EQ(made.at("createdBy"), "cbe");
    auto heard = hear(first, {1, 2});
    EXPECT_EQ(heard.procedure, warning::kWriteReplace);
    EXPECT_EQ(heard.message_id, 4380);
    EXPECT_EQ(heard.serial, 0x4000);
    ASSERT_TRUE(eventually([&] { return shown(url).at("broadcastingCells").size() == 2; }))
        << shown(url);
    EXPECT_EQ(shown(url).at("broadcastingCells")[0].at("nrCellId"), "000000001");

    // An update for all gNBs: first the new text, then the end of the old one.
    EXPECT_EQ(send("PUT", url, request("All clear.")).status, 200);
    heard = hear(first, {1});
    EXPECT_EQ(heard.procedure, warning::kWriteReplace);
    EXPECT_EQ(heard.serial, 0x4001);
    heard = hear(second); // its first message: the one before was not for its tracking area
    EXPECT_EQ(heard.procedure, warning::kWriteReplace);
    EXPECT_EQ(heard.serial, 0x4001);
    heard = hear(first, {1, 2});
    EXPECT_EQ(heard.procedure, warning::kPwsCancel);
    EXPECT_EQ(heard.serial, 0x4000);
    ASSERT_TRUE(eventually([&] {
        const auto now = shown(url);
        return now.at("broadcastingCells").size() == 1 && now.at("nodesWithoutCells").size() == 1;
    })) << shown(url);
    EXPECT_EQ(shown(url).at("nodesWithoutCells")[0].at("gNbId").at("gNBValue"), "00000911");

    EXPECT_EQ(send("DELETE", url).status, 204);
    for (auto* gnb : {&first, &second}) {
        heard = hear(*gnb, {1});
        EXPECT_EQ(heard.procedure, warning::kPwsCancel);
        EXPECT_EQ(heard.serial, 0x4001);
    }
    EXPECT_TRUE(eventually([&] { return shown(url).at("broadcastingCells").empty(); }));
    EXPECT_EQ(shown(url).at("state"), "CANCELLED");
}

TEST_F(PublicWarning, AGnbThatStartsAgainGetsTheWarningsBack) {
    const auto url = url_of(warn(request()));
    hear(first, {1});
    hear(second, {9});
    ASSERT_TRUE(eventually([&] { return shown(url).at("broadcastingCells").size() == 2; }));
    first.send_raw(nf_test::warning_restart(kFirst, {1}));
    ASSERT_TRUE(eventually([&] { return shown(url).at("broadcastingCells").size() == 1; }));
    const auto heard = hear(first, {1});
    EXPECT_EQ(heard.procedure, warning::kWriteReplace);
    EXPECT_EQ(heard.serial, 0x4000);
    EXPECT_TRUE(eventually([&] { return shown(url).at("broadcastingCells").size() == 2; }));
    // The other one has not had it twice: the next that it hears is the cancel.
    EXPECT_EQ(send("DELETE", url).status, 204);
    EXPECT_EQ(hear(second).procedure, warning::kPwsCancel);
}

TEST_F(PublicWarning, AWarningEndsAlsoWhenTheCbcfHasStartedAgain) {
    auto r = request();
    r["broadcasts"] = 1; // over after 10 s
    const auto url = url_of(warn(r));
    hear(first, {1});
    hear(second);
    ASSERT_NO_FATAL_FAILURE(start_cbcf());
    // It does not know what the gNBs have, so they get the same message once more.
    auto heard = hear(first, {1});
    EXPECT_EQ(heard.procedure, warning::kWriteReplace);
    EXPECT_EQ(heard.serial, 0x4000);
    hear(second);
    heard = hear(first, {1});
    EXPECT_EQ(heard.procedure, warning::kPwsCancel);
    EXPECT_EQ(shown(url).at("state"), "ENDED");
}

TEST_F(PublicWarning, AnAmfThatStartsAgainTellsTheCbcfAgain) {
    amf.reset();
    const auto url = url_of(warn(request()));
    amf.emplace(AMF_PATH);
    NgapTestGnb gnb;
    ASSERT_TRUE(gnb.connect("127.0.0.5", 38412));
    ASSERT_TRUE(gnb.ng_setup(kFirst, 1));
    // It may come twice: the CBCF tries the address again, and then finds a new AMF there, which
    // needs the subscription for the answer.
    const auto broadcasts = [&] { return shown(url).at("broadcastingCells").size() == 1; };
    EXPECT_EQ(hear(gnb, {1}).serial, 0x4000);
    if (!eventually(broadcasts, 4)) {
        EXPECT_EQ(hear(gnb, {1}).serial, 0x4000);
        EXPECT_TRUE(eventually(broadcasts, 4)) << shown(url);
    }
}

TEST_F(PublicWarning, OnlyThoseWhoMayWarn) {
    EXPECT_EQ(send("POST", kCbcf, request(), "af").status, 403);
    EXPECT_EQ(send("GET", kCbcf, {}, "af").status, 403);
    auto wrong = request();
    wrong["trackingAreas"] = json::array({tracking_area("000001")});
    const auto resp = send("POST", kCbcf, wrong);
    EXPECT_EQ(resp.status, 400);
    EXPECT_EQ(json::parse(resp.body).at("invalidParams")[0].at("param"), "/trackingAreas");
    EXPECT_EQ(send("GET", std::string(kCbcf) + "/x").status, 404);
    EXPECT_TRUE(shown(kCbcf).at("warnings").empty());
}

// What the AMF answers, TS 29.518 6.1.6.2.42 and 6.1.6.2.47.
TEST_F(PublicWarning, TheAmfSaysWhatItCannotDo) {
    sbi_core::http2::Client client({.cert_path = CERTS_DIR "/af/cert.pem",
                                    .key_path = CERTS_DIR "/af/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
    nf_test::attach_test_tokens(client);
    const auto cancel = warning::encode_cancel(4380, 0x4000, {});
    const auto transfer = [&](const std::function<void(json&)>& change) {
        json data{{"ratSelector", "NR"},
                  {"n2Information",
                   {{"n2InformationClass", "PWS"},
                    {"pwsInfo",
                     {{"messageIdentifier", 4380},
                      {"serialNumber", 0x4000},
                      {"pwsContainer",
                       {{"ngapMessageType", warning::kPwsCancel},
                        {"ngapData", {{"contentId", "n2"}}}}}}}}}};
        change(data);
        const auto body = sbi_core::multipart::encode(
            {{"application/json", std::nullopt, data.dump()},
             {"application/vnd.3gpp.ngap", "n2", std::string(cancel.begin(), cancel.end())}});
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = kTransfer;
        req.headers.emplace("content-type", body.content_type_header);
        req.body = body.body;
        const auto resp = client.send(req).value_or(sbi_core::http2::ClientResponse{});
        return std::pair{resp.status, json::parse(resp.body, nullptr, false)};
    };

    auto [status, body] = transfer([](json& d) {
        d["taiList"] = json::array({tracking_area("000001"), tracking_area("00ABCD")});
        d["n2Information"]["pwsInfo"]["sendRanResponse"] = true;
        d["n2Information"]["pwsInfo"]["nfId"] = "00000000-0000-4000-8000-000000000910";
    });
    EXPECT_EQ(status, 200) << body;
    EXPECT_EQ(body.at("pwsRspData").at("unknownTaiList"), json::array({tracking_area("00ABCD")}));
    EXPECT_EQ(body.at("pwsRspData").at("ngapMessageType"), warning::kPwsCancel);
    EXPECT_EQ(hear(first).procedure, warning::kPwsCancel);

    std::tie(status, body) =
        transfer([](json& d) { d["taiList"] = json::array({tracking_area("00abcd")}); });
    EXPECT_EQ(status, 404);
    EXPECT_EQ(body.at("pwsErrorInfo").at("namfCause"), 4);
    EXPECT_EQ(body.at("error").at("cause"), "CONTEXT_NOT_FOUND");

    std::tie(status, body) =
        transfer([](json& d) { d["n2Information"]["pwsInfo"]["serialNumber"] = 1; });
    EXPECT_EQ(status, 400);
    EXPECT_EQ(body.at("pwsErrorInfo").at("namfCause"), 2);

    std::tie(status, body) = transfer([](json& d) { d.erase("ratSelector"); });
    EXPECT_EQ(status, 400);
    EXPECT_EQ(body.at("pwsErrorInfo").at("namfCause"), 6);

    // One gNB by its ID.
    std::tie(status, body) = transfer([](json& d) {
        d.erase("ratSelector");
        d["globalRanNodeList"] =
            json::array({{{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}},
                          {"gNbId", {{"bitLength", 32}, {"gNBValue", "00000911"}}}}});
    });
    EXPECT_EQ(status, 200) << body;
    EXPECT_EQ(hear(second).procedure, warning::kPwsCancel);
}
