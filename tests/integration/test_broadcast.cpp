// ADR-1096: a broadcast from its session to the base stations and back, TS 23.247 7.3.1 to 7.3.3,
// 7.3.5 and 7.3.6. MB-SMF, AMF and NRF are the real programs, the gNBs are scripted.

#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <set>
#include <string>
#include <sw/redis++/redis++.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "TS29522_MBSGroupMsgDelivery.hpp"
#include "TS29580_Nmbsf_MBSUserDataIngestSession_grp.hpp"
#include "TS29580_Nmbsf_MBSUserService.hpp"
#include "ngap_core/broadcast.hpp"
#include "ngap_test_gnb.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace bc = ngap::broadcast;
namespace http2 = sbi_core::http2;

http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}
json tai(const std::string& tac) {
    return {{"plmnId", {{"mcc", "999"}, {"mnc", "70"}}}, {"tac", tac}};
}
json area(const std::vector<std::string>& tacs) {
    json out{{"taiList", json::array()}};
    for (const auto& tac : tacs) {
        out["taiList"].push_back(tai(tac));
    }
    return out;
}
json service(const std::string& quality) {
    return {{"mbsMediaComps", {{"1", {{"mbsMedCompNum", 1}, {"qosRef", quality}}}}}};
}

// A gNB on a thread of its own. It ends with its AMF.
class Station {
public:
    enum class Does { Say_yes, Say_no, Nothing };

    Station(std::uint32_t id, std::uint32_t tac, Does does = Does::Say_yes) : does_(does) {
        ready_ = gnb_.connect("127.0.0.5", 38412) && gnb_.ng_setup(id, tac);
        if (ready_) {
            thread_ = std::thread([this, id] { run(id); });
        }
    }
    ~Station() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    Station(const Station&) = delete;
    Station& operator=(const Station&) = delete;

    bool ready() const { return ready_; }
    void now(Does does) {
        const std::lock_guard lock(mutex_);
        does_ = does;
    }
    // Everything it was asked, in order.
    std::vector<bc::Message> heard() {
        const std::lock_guard lock(mutex_);
        return heard_;
    }
    // Waits for message number `index`.
    bc::Message hear(std::size_t index, std::chrono::seconds longest = 10s) {
        for (const auto until = std::chrono::steady_clock::now() + longest;
             std::chrono::steady_clock::now() < until;
             std::this_thread::sleep_for(20ms)) {
            if (const auto all = heard(); all.size() > index) {
                return all[index];
            }
        }
        ADD_FAILURE() << "message " << index << " never came, there are " << heard().size();
        return {};
    }
    void give_up(const bc::SessionId& session) {
        gnb_.send_raw(bc::encode(
            bc::Message{.procedure = bc::kReleaseRequired, .session = session, .radio_cause = 22}));
    }

private:
    void run(std::uint32_t id) {
        for (;;) {
            const auto pdu = gnb_.receive_raw();
            if (pdu.empty()) {
                return;
            }
            const auto message = bc::read(pdu);
            if (!message.has_value()) {
                continue;
            }
            Does does = Does::Nothing;
            {
                const std::lock_guard lock(mutex_);
                heard_.push_back(*message);
                does = does_;
            }
            if (does == Does::Nothing) {
                continue;
            }
            bc::Message answer{.procedure = message->procedure,
                               .kind = bc::Kind::Done,
                               .session = message->session};
            if (message->procedure != bc::kRelease) {
                if (does == Does::Say_no) {
                    answer.kind = bc::Kind::Failed;
                    answer.radio_cause = 22; // radio-resources-not-available
                } else if (message->procedure == bc::kSetup) {
                    std::vector<bc::Tunnel> tunnels;
                    for (const auto& part : message->areas) {
                        tunnels.push_back({.session = part.session,
                                           .address = {127, 0, 0, 20},
                                           .teid = id + part.session.value_or(0)});
                    }
                    answer.transfer = bc::encode_tunnels(tunnels);
                }
            }
            gnb_.send_raw(bc::encode(answer));
        }
    }

    nf_test::NgapTestGnb gnb_;
    bool ready_ = false;
    std::mutex mutex_;
    Does does_;
    std::vector<bc::Message> heard_;
    std::thread thread_;
};

// Where the stations get their data: the address that they all give, port 2152.
class Air {
public:
    Air() : socket_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        const auto at = address("127.0.0.20", 2152);
        const timeval wait{.tv_sec = 2, .tv_usec = 0};
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        EXPECT_EQ(::bind(socket_, reinterpret_cast<const sockaddr*>(&at), sizeof at), 0);
    }
    ~Air() { ::close(socket_); }
    Air(const Air&) = delete;
    Air& operator=(const Air&) = delete;

    static sockaddr_in address(const std::string& ip, std::uint16_t port) {
        sockaddr_in out{};
        out.sin_family = AF_INET;
        out.sin_port = htons(port);
        ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr);
        return out;
    }
    // An application sends one packet, from 10.1.1.1 to 232.0.0.1, into its tunnel.
    void send(const json& tunnel) const {
        std::vector<std::uint8_t> packet{0x45, 0, 0,   128, 0, 1, 0, 0, 16,   17,   0, 0,   10, 1,
                                         1,    1, 232, 0,   0, 1, 9, 9, 0x13, 0x88, 0, 108, 0,  0};
        packet.resize(128, 0xCD);
        const auto to = address(tunnel.at("ipv4Addr"), tunnel.at("portNumber"));
        ::sendto(socket_,
                 packet.data(),
                 packet.size(),
                 0,
                 reinterpret_cast<const sockaddr*>(&to),
                 sizeof to);
    }
    // The TEIDs of `packets` packets with the QFI `qfi`, in order; fewer when none comes for 2 s.
    std::vector<std::uint32_t> hear(std::size_t packets, int qfi = 1) const {
        std::vector<std::uint32_t> out;
        std::array<std::uint8_t, 2048> got{};
        while (out.size() < packets) {
            const auto size = ::recv(socket_, got.data(), got.size(), 0);
            if (size < 0) {
                break;
            }
            EXPECT_EQ(size, 20 + 128);
            EXPECT_EQ(got[14], qfi);
            out.push_back((std::uint32_t{got[4]} << 24U) | (std::uint32_t{got[5]} << 16U) |
                          (std::uint32_t{got[6]} << 8U) | got[7]);
        }
        std::ranges::sort(out);
        return out;
    }

    // The TEID and the user data of the next packet of a UDP stream; 0 when none comes.
    std::pair<std::uint32_t, std::string> next() const {
        std::array<std::uint8_t, 2048> got{};
        const auto size = ::recv(socket_, got.data(), got.size(), 0);
        if (size < 20 + 28) {
            return {0, ""};
        }
        return {(std::uint32_t{got[4]} << 24U) | (std::uint32_t{got[5]} << 16U) |
                    (std::uint32_t{got[6]} << 8U) | got[7],
                {got.begin() + 20 + 28, got.begin() + size}};
    }

private:
    int socket_;
};

class Broadcast : public ::testing::Test {
protected:
    Broadcast() : client_(test_tls()), listener_(ioc_, "127.0.0.1", 0, test_tls()) {
        listener_.add_route("POST", "/news", [this](const http2::Request& req) {
            const std::lock_guard lock(mutex_);
            for (const auto& one : json::parse(req.body).at("eventList").at("eventReportList")) {
                news_.push_back(one.value("broadcastDelStatus", one.at("eventType")));
            }
            http2::Response done;
            done.status = 204;
            return done;
        });
        listener_.add_route("POST", "/planned", [this](const http2::Request& req) { // of the MBSF
            const std::lock_guard lock(mutex_);
            for (const auto& one : json::parse(req.body).at("eventNotifs")) {
                news_.push_back(one.at("statusEvent"));
            }
            http2::Response done;
            done.status = 204;
            return done;
        });
        listener_.add_route("POST", "/message", [this](const http2::Request& req) { // of the NEF
            const std::lock_guard lock(mutex_);
            news_.push_back(json::parse(req.body).at("delStatus") == true ? "delivered" : "failed");
            http2::Response done;
            done.status = 204;
            return done;
        });
        // A CHF that grants 300 octets at a time, as long as there is credit.
        const std::string charging = "/nchf-convergedcharging/v3/chargingdata";
        for (const std::string what : {"", "/update", "/release"}) {
            listener_.add_route(
                "POST",
                charging + (what.empty() ? "" : "/{ref}" + what),
                [this, what](const http2::Request& req) {
                    const std::lock_guard lock(mutex_);
                    const auto body = json::parse(req.body);
                    charged_.push_back({{"what", what}, {"body", body}});
                    http2::Response done;
                    if (what == "/release") {
                        done.status = 204;
                        return done;
                    }
                    json info{{"ratingGroup", 31}};
                    if (credit_ > 0) {
                        --credit_;
                        info["grantedUnit"] = {{"totalVolume", 300}};
                    } else {
                        info["resultCode"] = "QUOTA_LIMIT_REACHED";
                    }
                    done.status = what.empty() ? 201 : 200;
                    done.headers.emplace("content-type", "application/json");
                    if (what.empty()) {
                        done.headers.emplace("location",
                                             "/nchf-convergedcharging/v3/chargingdata/one");
                    }
                    done.body =
                        json{{"invocationTimeStamp", body.at("invocationTimeStamp")},
                             {"invocationSequenceNumber", body.at("invocationSequenceNumber")},
                             {"multipleUnitInformation", json::array({info})}}
                            .dump();
                    return done;
                });
        }
        listener_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Broadcast() override {
        nef_.reset();
        mbsf_.reset();
        mbstf_.reset();
        mbsmf_.reset();
        upf_.reset();
        amf_.reset(); // the stations end
        stations_.clear();
        guard_.reset();
        ioc_.stop();
        thread_.join();
    }
    void SetUp() override {
        const char* url = std::getenv("TEST_REDIS_URL");
        valkey_ = url != nullptr ? url : "tcp://127.0.0.1:6379";
        try {
            sw::redis::Redis redis(valkey_);
            std::vector<std::string> old;
            for (const char* pattern :
                 {"*mbsmf-air*", "*amf-air*", "*mbstf-air*", "*mbsf-air*", "*nef-air*"}) {
                long long cursor = 0;
                do {
                    cursor = redis.scan(cursor, pattern, 1000, std::back_inserter(old));
                } while (cursor != 0);
            }
            if (!old.empty()) {
                redis.del(old.begin(), old.end());
            }
        } catch (const sw::redis::Error& e) {
            GTEST_SKIP() << "no Valkey: " << e.what();
        }
        settings("amf", "AMF_CONFIG_FILE", {{"state_name", "amf-air"}, {"redis_url", valkey_}});
        mbsmf_settings_ = {
            {"state_name", "mbsmf-air"},
            {"redis_url", valkey_},
            {"policy_control", "own"},
            {"broadcast_response_seconds", 2},
            {"broadcast_retry_seconds", 2},
            {"mbs_user_plane", {{"check_seconds", 1}, {"count_seconds", 1}}},
            {"mbs_charging",
             {{"enabled", true},
              {"chf_base_url", "https://127.0.0.1:" + std::to_string(listener_.local_port())}}},
            {"sweep_interval_ms", 200}};
        settings("mbsmf", "MBSMF_CONFIG_FILE", mbsmf_settings_);
        nrf_.emplace(NRF_PATH);
        nf_test::wait_tcp_listening(7777);
        start_amf();
        mbsmf_.emplace(MBSMF_PATH);
        nf_test::wait_tcp_listening(7862);
        nf_test::attach_test_tokens(client_);
        ASSERT_TRUE(nf_test::wait_until_ready(
            [&] { return send("POST", kTmgi, {{"tmgiNumber", 1}}).status == 200; }, 20s));
    }
    void TearDown() override {
        ::unsetenv("AMF_CONFIG_FILE");
        ::unsetenv("MBSMF_CONFIG_FILE");
        ::unsetenv("MBSTF_CONFIG_FILE");
        ::unsetenv("MBSF_CONFIG_FILE");
        ::unsetenv("NEF_CONFIG_FILE");
    }
    void start_amf() {
        amf_.emplace(AMF_PATH);
        ASSERT_TRUE(nf_test::wait_registered("AMF", "namf-mbs-bc"));
    }
    static void settings(const std::string& nf, const char* variable, const json& more) {
        std::ifstream in(std::string(CONFIG_TEMPLATES) + "/" + nf + ".json");
        auto config = json::parse(in);
        config.merge_patch(more);
        const auto file = std::string(::testing::TempDir()) + nf + "-air-test.json";
        std::ofstream(file) << config.dump();
        ::setenv(variable, file.c_str(), 1);
    }

    struct Answer {
        int status = 0;
        json body;
        std::string location;
    };
    Answer send(const std::string& method, const std::string& url, const json& body = json()) {
        http2::ClientRequest req;
        req.method = method;
        req.url = url;
        if (!body.is_null()) {
            req.headers.emplace("content-type",
                                method != "PATCH" ? "application/json"
                                : body.is_array() ? "application/json-patch+json"
                                                  : "application/merge-patch+json");
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        if (!resp.has_value()) {
            return {};
        }
        const auto at = resp->headers.find("location");
        return {static_cast<int>(resp->status),
                json::parse(resp->body, nullptr, false),
                at == resp->headers.end() ? "" : at->second};
    }
    // Where the session is. It tells the listener when it is on the air.
    std::string start(const json& more) {
        json session{{"serviceType", "BROADCAST"}, {"tmgiAllocReq", true}};
        session.update(more);
        if (!session.contains("mbsSessionSubsc")) {
            session["mbsSessionSubsc"] = {
                {"eventList", json::array({{{"eventType", "BROADCAST_DELIVERY_STATUS"}}})},
                {"notifyUri",
                 "https://127.0.0.1:" + std::to_string(listener_.local_port()) + "/news"}};
        }
        const auto made = send("POST", kSessions, {{"mbsSession", session}});
        EXPECT_EQ(made.status, 201) << made.body;
        made_ = made.status == 201 ? made.body.at("mbsSession") : json();
        return made.location;
    }
    int change(const std::string& at, const std::string& path, const json& value) {
        return send("PATCH", at, json::array({{{"op", "add"}, {"path", path}, {"value", value}}}))
            .status;
    }
    Station&
    station(std::uint32_t id, std::uint32_t tac, Station::Does does = Station::Does::Say_yes) {
        stations_.push_back(std::make_unique<Station>(id, tac, does));
        EXPECT_TRUE(stations_.back()->ready());
        return *stations_.back();
    }
    std::vector<std::string> news() {
        const std::lock_guard lock(mutex_);
        return news_;
    }
    void start_upf() {
        upf_.emplace(UPF_PATH);
        nf_test::wait_tcp_listening(7796);
        ASSERT_TRUE(nf_test::wait_registered("UPF", "nupf-ee"));
    }
    void give_credit(int grants) {
        const std::lock_guard lock(mutex_);
        credit_ = grants;
        charged_.clear();
    }
    std::vector<json> charged() {
        const std::lock_guard lock(mutex_);
        return charged_;
    }
    bool is_released() {
        return nf_test::wait_until_ready(
            [&] {
                const auto all = charged();
                return !all.empty() && all.back().at("what") == "/release";
            },
            15s);
    }
    bool told(const std::vector<std::string>& all, std::chrono::seconds longest = 10s) {
        return nf_test::wait_until_ready([&] { return news() == all; }, longest);
    }

    static constexpr const char* kTmgi = "https://127.0.0.1:7862/nmbsmf-tmgi/v1/tmgi";
    static constexpr const char* kSessions =
        "https://127.0.0.1:7862/nmbsmf-mbssession/v1/mbs-sessions";
    std::string valkey_;
    std::mutex mutex_;
    std::vector<std::string> news_;
    std::vector<json> charged_; // what the CHF got
    int credit_ = 0;            // grants it still gives
    json made_;                 // the last session
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    http2::Client client_;
    http2::Server listener_;
    std::thread thread_;
    std::vector<std::unique_ptr<Station>> stations_;
    std::optional<nf_test::SpawnedProcess> nrf_, amf_, mbsmf_, upf_, mbstf_, mbsf_, nef_;
    json mbsmf_settings_;
};

TEST_F(Broadcast, StartsChangesAndEndsAtTheStationsOfItsArea) {
    auto& first = station(0x100, 1);
    auto& second = station(0x200, 2);
    auto& elsewhere = station(0x300, 3);
    const auto at = start(
        {{"mbsServiceArea", area({"000001", "000002"})}, {"mbsServInfo", service("television")}});
    const auto setup = first.hear(0);
    EXPECT_EQ(setup.procedure, bc::kSetup);
    EXPECT_EQ(second.hear(0), setup);
    const auto service_id = made_.at("tmgi").at("mbsServiceId").get<std::string>();
    EXPECT_EQ(setup.session,
              (bc::SessionId{.plmn = {"999", "70"},
                             .service =
                                 static_cast<std::uint32_t>(std::stoul(service_id, nullptr, 16))}));
    EXPECT_EQ(setup.slice, (bc::Slice{.sst = 1, .sd = 1})) << "the default of the operator";
    EXPECT_EQ(setup.areas,
              (std::vector<bc::Area>{{.tais = {{{"999", "70"}, 1}, {{"999", "70"}, 2}}}}));
    const auto wanted = bc::read_wanted(setup.transfer);
    ASSERT_TRUE(wanted.has_value());
    EXPECT_EQ(
        wanted->flows,
        (std::vector<bc::QosFlow>{
            {.id = 1, .five_qi = 4, .priority = 9, .most = 12'000'000, .guaranteed = 5'000'000}}));
    EXPECT_TRUE(told({"STARTED"}));

    // Another quality, then a smaller area.
    EXPECT_EQ(change(at, "/mbsServInfo", service("radio")), 204);
    const auto other = first.hear(1);
    EXPECT_EQ(other.procedure, bc::kModification);
    EXPECT_TRUE(other.areas.empty());
    EXPECT_EQ(bc::read_wanted(other.transfer).value().flows.at(0).five_qi, 2);
    EXPECT_EQ(second.hear(1), other);
    EXPECT_EQ(change(at, "/mbsServiceArea", area({"000001", "000003"})), 204);
    const auto smaller = first.hear(2);
    EXPECT_EQ(smaller.procedure, bc::kModification);
    EXPECT_EQ(smaller.areas.at(0).tais.at(1).tac, 3U);
    EXPECT_EQ(second.hear(2).procedure, bc::kRelease);
    const auto late = elsewhere.hear(0);
    EXPECT_EQ(late.procedure, bc::kSetup);
    EXPECT_EQ(late.transfer, other.transfer) << "with the quality of now";

    EXPECT_EQ(send("DELETE", at).status, 204);
    EXPECT_EQ(first.hear(3).procedure, bc::kRelease);
    EXPECT_EQ(elsewhere.hear(1).procedure, bc::kRelease);
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(second.heard().size(), 3U);
    EXPECT_EQ(news(), std::vector<std::string>{"STARTED"}) << "its maker ended it";
}

// ADR-1097: TS 23.247 7.1.1.2 steps 14 and 15, 7.3.1 steps 9 and 10.
TEST_F(Broadcast, TheDataGoesToEachStation) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    const json wanted{{"serviceType", "BROADCAST"},
                      {"tmgiAllocReq", true},
                      {"ingressTunAddrReq", true},
                      {"mbsServiceArea", area({"000001"})},
                      {"mbsServInfo", service("radio")}};
    const auto none = send("POST", kSessions, {{"mbsSession", wanted}});
    EXPECT_EQ(none.status, 500) << "there is no UPF: " << none.body;

    start_upf();
    const auto made = send("POST", kSessions, {{"mbsSession", wanted}});
    ASSERT_EQ(made.status, 201) << made.body;
    const auto tunnel = made.body.at("mbsSession").at("ingressTunAddr").at(0);
    EXPECT_GE(tunnel.at("portNumber"), 30000);
    const auto reaches = [&](const std::vector<std::uint32_t>& teids) {
        return nf_test::wait_until_ready(
            [&] {
                air.send(tunnel);
                return air.hear(teids.size()) == teids;
            },
            20s);
    };
    EXPECT_TRUE(reaches({0x100}));
    EXPECT_EQ(change(made.location, "/mbsServiceArea", area({"000001", "000002"})), 204);
    EXPECT_TRUE(reaches({0x100, 0x200})) << "a station more";

    // The MB-SMF starts again: nothing stops meanwhile.
    mbsmf_.reset();
    air.send(tunnel);
    EXPECT_EQ(air.hear(2), (std::vector<std::uint32_t>{0x100, 0x200}));
    mbsmf_.emplace(MBSMF_PATH);
    nf_test::wait_tcp_listening(7862);
    std::this_thread::sleep_for(3s);
    air.send(tunnel);
    EXPECT_EQ(air.hear(2), (std::vector<std::uint32_t>{0x100, 0x200}));

    // The UPF starts again: the application goes on with the same tunnel.
    upf_.reset();
    start_upf();
    EXPECT_TRUE(reaches({0x100, 0x200}));

    EXPECT_EQ(send("DELETE", made.location).status, 204);
    std::this_thread::sleep_for(1s);
    while (!air.hear(1).empty()) { // what came twice while it was tried
    }
    air.send(tunnel);
    EXPECT_TRUE(air.hear(1).empty());
}

// The data does not wait for the next round of the MB-SMF when all stations answer at once.
TEST_F(Broadcast, TheDataComesWithTheAnswerOfTheStations) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    start_upf();
    mbsmf_.reset();
    mbsmf_settings_["sweep_interval_ms"] = 60000;
    settings("mbsmf", "MBSMF_CONFIG_FILE", mbsmf_settings_);
    mbsmf_.emplace(MBSMF_PATH);
    nf_test::wait_tcp_listening(7862);
    const json wanted{{"serviceType", "BROADCAST"},
                      {"tmgiAllocReq", true},
                      {"ingressTunAddrReq", true},
                      {"mbsServiceArea", area({"000001", "000002"})},
                      {"mbsServInfo", service("radio")}};
    Answer made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            made = send("POST", kSessions, {{"mbsSession", wanted}});
            return made.status == 201;
        },
        20s))
        << made.body;
    const auto tunnel = made.body.at("mbsSession").at("ingressTunAddr").at(0);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            air.send(tunnel);
            return air.hear(2).size() == 2;
        },
        10s));
}

// ADR-1098: a provider gives a file to the MBSTF, and each base station gets it. TS 26.502 6.
TEST_F(Broadcast, AFileGoesToEachStation) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    start_upf();
    settings("mbstf", "MBSTF_CONFIG_FILE", {{"state_name", "mbstf-air"}, {"redis_url", valkey_}});
    mbstf_.emplace(MBSTF_PATH);
    nf_test::wait_tcp_listening(7863);
    give_credit(100);
    const auto at = start({{"ingressTunAddrReq", true},
                           {"mbsServiceArea", area({"000001", "000002"})},
                           {"mbsServInfo", service("radio")}});
    ASSERT_TRUE(told({"STARTED"}));
    json session{{"distSessionId", "film"},
                 {"distSessionState", "ACTIVE"},
                 {"mbUpfTunAddr", made_.at("ingressTunAddr").at(0)},
                 {"upTrafficFlowInfo",
                  {{"destIpAddr", {{"ipv4Addr", "232.0.0.1"}}},
                   {"srcIpAddr", {{"ipv4Addr", "10.1.1.1"}}},
                   {"portNumber", 5005},
                   {"transportSessionId", 7}}},
                 {"mbr", "300 Kbps"},
                 {"objDistributionData",
                  {{"objDistributionOperatingMode", "SINGLE"},
                   {"objAcquisitionMethod", "PUSH"},
                   {"objAcquisitionIdPush", "news.txt"}}}};
    const std::string sessions = "https://127.0.0.1:7863/nmbstf-distsession/v1/dist-sessions";
    Answer made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            made = send("POST", sessions, {{"distSession", session}});
            return made.status == 201;
        },
        15s))
        << made.body;
    const auto base = made.body.at("distSession")
                          .at("objDistributionData")
                          .at("objIngestBaseUrl")
                          .get<std::string>();
    http2::ClientRequest put;
    put.method = "PUT";
    put.url = base + "news.txt";
    put.headers.emplace("content-type", "text/plain");
    put.body = "the news of today";
    const auto taken = client_.send(put);
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->status, 204);
    std::set<std::uint32_t> files;
    std::set<std::uint32_t> tables;
    const auto last = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < last && (files.size() < 2 || tables.size() < 2)) {
        const auto [teid, data] = air.next();
        if (data.ends_with("the news of today")) {
            files.insert(teid);
        } else if (data.contains("news.txt\"")) {
            tables.insert(teid);
        }
    }
    EXPECT_EQ(files, (std::set<std::uint32_t>{0x100, 0x200}));
    EXPECT_EQ(tables, (std::set<std::uint32_t>{0x100, 0x200}));
    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_EQ(send("DELETE", at).status, 204);
}

// ADR-1099: a provider plans a broadcast at the MBSF and pushes its file; the MBSF does the rest.
TEST_F(Broadcast, AProviderPlansIt) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    start_upf();
    give_credit(100);
    for (const auto& [nf, variable] :
         {std::pair{"mbstf", "MBSTF_CONFIG_FILE"}, std::pair{"mbsf", "MBSF_CONFIG_FILE"}}) {
        settings(nf,
                 variable,
                 {{"state_name", std::string(nf) + "-air"},
                  {"redis_url", valkey_},
                  {"notification_retry_ms", 200}});
    }
    mbstf_.emplace(MBSTF_PATH);
    mbsf_.emplace(MBSF_PATH);
    nf_test::wait_tcp_listening(7864);
    ASSERT_TRUE(nf_test::wait_registered("MBSTF", "nmbstf-distsession"));
    ASSERT_TRUE(nf_test::wait_registered("MBSF", "nmbsf-mbs-us"));
    const std::string mbsf = "https://127.0.0.1:7864";
    const auto planned =
        send("POST",
             mbsf + "/nmbsf-mbs-us/v1/mbs-user-services",
             {{"extServiceIds", {"https://tv.example/news"}},
              {"servType", "BROADCAST"},
              {"servClass", "urn:oma:bcast:oma_bsc:st:1.0"},
              {"servAnnModes", {"PASSED_BACK"}},
              {"servNameDescs", json::array({{{"servName", "News"}, {"language", "eng"}}})}});
    ASSERT_EQ(planned.status, 201) << planned.body;
    const auto sessions = mbsf + "/nmbsf-mbs-ud-ingest/v1/sessions";
    json ingest{{"mbsUserServId", planned.location.substr(planned.location.rfind('/') + 1)},
                {"mbsDisSessInfos",
                 {{"text",
                   {{"distrMethod", "OBJECT"},
                    {"maxContBitRate", "300 Kbps"},
                    {"tgtServAreas", area({"000001", "000002"})},
                    {"objDistrInfo",
                     {{"operatingMode", "SINGLE"},
                      {"objAcqMethod", "PUSH"},
                      {"objAcqIds", {"news.txt"}}}}}}}}};
    auto too_much = ingest;
    too_much["mbsDisSessInfos"]["text"]["maxContBitRate"] = "900 Mbps";
    const auto no = send("POST", sessions, too_much);
    EXPECT_EQ(no.status, 403) << no.body;
    EXPECT_EQ(no.body.at("causes").at("text").at("cause"), "MBS_SERVICE_INFO_NOT_AUTHORIZED");

    auto of_company = service("radio");
    of_company["afAppId"] = "tv-company"; // who pays for the data
    ingest["mbsDisSessInfos"]["text"]["mbsServInfo"] = of_company;
    const auto made = send("POST", sessions, ingest);
    ASSERT_EQ(made.status, 201) << made.body;
    const auto& part = made.body.at("mbsDisSessInfos").at("text");
    EXPECT_EQ(part.at("mbsDistSessState"), "ACTIVE");
    const auto subscribed = send(
        "POST",
        mbsf + "/nmbsf-mbs-ud-ingest/v1/status-subscriptions",
        {{"mbsIngSessionId", made.location.substr(made.location.rfind('/') + 1)},
         {"eventSubscs", json::array({{{"statusEvent", "DIST_SESS_STARTED"}}})},
         {"notifUri", "https://127.0.0.1:" + std::to_string(listener_.local_port()) + "/planned"}});
    ASSERT_EQ(subscribed.status, 201) << subscribed.body;

    http2::ClientRequest put;
    put.method = "PUT";
    put.url = part.at("objDistrInfo").at("objIngUri").get<std::string>() + "news.txt";
    put.headers.emplace("content-type", "text/plain");
    put.body = "the news of today";
    // The base stations take the broadcast a moment after the answer, and a file goes out once.
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] { return !stations_[0]->heard().empty() && !stations_[1]->heard().empty(); }, 10s));
    std::this_thread::sleep_for(1s);
    const auto taken = client_.send(put);
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->status, 204);
    std::set<std::uint32_t> files;
    const auto last = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < last && files.size() < 2) {
        const auto [teid, data] = air.next();
        if (data.ends_with("the news of today")) {
            files.insert(teid);
        }
    }
    EXPECT_EQ(files, (std::set<std::uint32_t>{0x100, 0x200}));
    EXPECT_TRUE(told({"DIST_SESS_STARTED"}));

    const auto changed = send("PUT", made.location, made.body);
    ASSERT_EQ(changed.status, 200) << changed.body;
    http2::ClientRequest get; // what the phones need to hear it
    get.method = "GET";
    get.url = changed.body.at("mbsUserServiceAnmt")
                  .at("distributionSessionDescriptions")
                  .at(0)
                  .at("sessionDescriptionLocator");
    const auto sdp = client_.send(get);
    ASSERT_TRUE(sdp.has_value());
    EXPECT_NE(sdp->body.find("a=mbs-servicetype:broadcast "), std::string::npos) << sdp->body;

    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_EQ(send("GET", made.location).status, 404);
    EXPECT_TRUE(is_released()) << "the MB-SMF ends its session too, and its bill";
}

// ADR-1101: a company outside plans its broadcast for later, and the NEF starts again meanwhile.
TEST_F(Broadcast, ACompanyOutsidePlansIt) {
    settings("mbsf", "MBSF_CONFIG_FILE", {{"state_name", "mbsf-air"}, {"redis_url", valkey_}});
    settings("nef", "NEF_CONFIG_FILE", {{"state_name", "nef-air"}, {"redis_url", valkey_}});
    mbsf_.emplace(MBSF_PATH);
    nef_.emplace(NEF_PATH);
    nf_test::wait_tcp_listening(7864);
    nf_test::wait_tcp_listening(7790);
    ASSERT_TRUE(nf_test::wait_registered("MBSF", "nmbsf-mbs-us"));
    const std::string nef = "https://127.0.0.1:7790";
    const json news{{"extServiceIds", {"https://tv.example/news"}},
                    {"servType", "BROADCAST"},
                    {"servClass", "urn:oma:bcast:oma_bsc:st:1.0"},
                    {"servAnnModes", {"PASSED_BACK"}},
                    {"servNameDescs", json::array({{{"servName", "News"}, {"language", "eng"}}})}};
    Answer service;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            service = send("POST", nef + "/3gpp-mbs-us/v1/mbs-user-services", news);
            return service.status == 201;
        },
        20s))
        << service.body;
    EXPECT_NO_THROW(service.body.get<sbi_gen::MBSUserService>());
    const auto soon = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const json wanted{{"mbsUserServId", service.location.substr(service.location.rfind('/') + 1)},
                      {"actPeriods",
                       json::array({{{"startTime", sbi_core::format_rfc3339(soon + 3600s)},
                                     {"stopTime", sbi_core::format_rfc3339(soon + 7200s)}}})},
                      {"mbsDisSessInfos",
                       {{"text",
                         {{"distrMethod", "OBJECT"},
                          {"maxContBitRate", "300 Kbps"},
                          {"tgtServAreas", area({"000001"})},
                          {"objDistrInfo",
                           {{"operatingMode", "SINGLE"},
                            {"objAcqMethod", "PUSH"},
                            {"objAcqIds", {"news.txt"}}}}}}}}};
    const auto made = send("POST", nef + "/3gpp-mbs-ud-ingest/v1/sessions", wanted);
    ASSERT_EQ(made.status, 201) << made.body;
    EXPECT_NO_THROW(made.body.get<sbi_gen::MBSUserDataIngSession>());
    EXPECT_EQ(made.body.at("mbsDisSessInfos").at("text").at("mbsDistSessState"), "INACTIVE");
    EXPECT_TRUE(made.body.at("mbsDisSessInfos").at("text").contains("mbsServInfo"));

    nef_.reset();
    nef_.emplace(NEF_PATH);
    nf_test::wait_tcp_listening(7790);
    ASSERT_TRUE(
        nf_test::wait_until_ready([&] { return send("GET", made.location).status == 200; }, 20s));
    EXPECT_EQ(send("GET", nef + "/3gpp-mbs-us/v1/mbs-user-services").body.size(), 1U);
    EXPECT_EQ(send("DELETE", service.location).status, 403) << "it has a session";
    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_EQ(send("GET", made.location).status, 404);
    EXPECT_EQ(send("DELETE", service.location).status, 204);
}

// ADR-1103: TS 23.247 7.5.1. A message to meters goes from a company to both base stations.
TEST_F(Broadcast, AMessageReachesAGroup) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    start_upf();
    give_credit(100);
    for (const auto& [nf, variable] : {std::pair{"mbstf", "MBSTF_CONFIG_FILE"},
                                       std::pair{"mbsf", "MBSF_CONFIG_FILE"},
                                       std::pair{"nef", "NEF_CONFIG_FILE"}}) {
        json own{{"state_name", std::string(nf) + "-air"}, {"redis_url", valkey_}};
        if (std::string(nf) == "nef") {
            own["group_message_repeat_seconds"] = 2;
            own["application_functions"] = json::object();
        } else {
            own["notification_retry_ms"] = 200;
        }
        settings(nf, variable, own);
    }
    mbstf_.emplace(MBSTF_PATH);
    mbsf_.emplace(MBSF_PATH);
    nef_.emplace(NEF_PATH);
    nf_test::wait_tcp_listening(7864);
    nf_test::wait_tcp_listening(7790);
    ASSERT_TRUE(nf_test::wait_registered("MBSTF", "nmbstf-distsession"));
    ASSERT_TRUE(nf_test::wait_registered("MBSF", "nmbsf-mbs-us"));
    const std::string deliveries = "https://127.0.0.1:7790/3gpp-mbs-group-msg/v1/deliveries";
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const json wanted{
        {"afId", "tv-company"},
        {"extGroupId", "meters@power.example"},
        {"payload", "b2ZmIHBlYWsgZnJvbSBub3c="}, // "off peak from now"
        {"mbsServArea", area({"000001", "000002"})},
        {"startTime", sbi_core::format_rfc3339(now)},
        {"endTime", sbi_core::format_rfc3339(now + 1h)},
        {"notifUri", "https://127.0.0.1:" + std::to_string(listener_.local_port()) + "/message"}};
    Answer made;
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            made = send("POST", deliveries, wanted);
            return made.status == 201;
        },
        20s))
        << made.body;
    EXPECT_NO_THROW(made.body.get<sbi_gen::MbsGroupMsgDel>());
    EXPECT_TRUE(made.body.contains("mbsUserServAnmt")) << made.body;
    const auto heard = [&](const std::string& text) {
        std::set<std::uint32_t> who;
        const auto last = std::chrono::steady_clock::now() + 20s;
        while (std::chrono::steady_clock::now() < last && who.size() < 2) {
            const auto [teid, data] = air.next();
            if (data.ends_with(text)) {
                who.insert(teid);
            }
        }
        return who;
    };
    const std::set<std::uint32_t> both{0x100, 0x200};
    EXPECT_EQ(heard("off peak from now"), both);
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] { return send("GET", made.location).body.value("delStatus", false); }, 10s));
    EXPECT_TRUE(told({"delivered"}));
    EXPECT_EQ(heard("off peak from now"), both) << "again, for those that slept";

    EXPECT_EQ(send("PATCH", made.location, {{"payload", "cGVhayBub3c="}}).status, 200);
    EXPECT_EQ(heard("peak now"), both);
    EXPECT_TRUE(told({"delivered", "delivered"}));
    EXPECT_EQ(send("DELETE", made.location).status, 204);
    EXPECT_TRUE(is_released());
    EXPECT_EQ(send("GET", made.location).status, 404);
}

// ADR-1097: TS 32.279 5.2.2.2.
TEST_F(Broadcast, TheProviderPaysForWhatWasSent) {
    const Air air;
    station(0x100, 1);
    station(0x200, 2);
    start_upf();
    auto of_company = service("radio");
    of_company["afAppId"] = "tv-company";
    const json more{{"ingressTunAddrReq", true},
                    {"mbsServiceArea", area({"000001", "000002"})},
                    {"mbsServInfo", of_company}};

    json wanted{{"serviceType", "BROADCAST"}, {"tmgiAllocReq", true}};
    wanted.update(more);
    const auto poor = send("POST", kSessions, {{"mbsSession", wanted}});
    EXPECT_EQ(poor.status, 403) << poor.body;
    EXPECT_EQ(poor.body.value("cause", ""), "MBS_POLICY_CONTEXT_DENIED");
    EXPECT_TRUE(is_released());

    give_credit(100);
    const auto at = start(more);
    const auto tunnel = made_.at("ingressTunAddr").at(0);
    ASSERT_TRUE(told({"STARTED"}));
    std::size_t heard = 0; // packets, by both base stations
    ASSERT_TRUE(nf_test::wait_until_ready(
        [&] {
            air.send(tunnel);
            const auto got = air.hear(2).size();
            heard += got;
            return got == 2;
        },
        15s));
    std::this_thread::sleep_for(1500ms);
    const auto before = charged().size();
    for (int i = 0; i < 20; ++i) {
        air.send(tunnel);
        std::this_thread::sleep_for(20ms); // the flow has a limit
    }
    heard += air.hear(40).size();
    EXPECT_GE(heard, 40U);
    EXPECT_TRUE(nf_test::wait_until_ready([&] { return charged().size() > before; }, 10s))
        << "it asks for more while the session runs";
    air.send(tunnel);
    heard += air.hear(2).size();
    EXPECT_EQ(send("DELETE", at).status, 204);
    ASSERT_TRUE(is_released());

    std::uint64_t used = 0;
    std::uint64_t granted = 0;
    int number = 0;
    for (const auto& one : charged()) {
        const auto& body = one.at("body");
        EXPECT_EQ(body.at("tenantIdentifier"), "tv-company");
        EXPECT_EQ(body.at("nfConsumerIdentification").at("nodeFunctionality"), "MB_SMF");
        EXPECT_EQ(body.at("invocationSequenceNumber"), ++number);
        EXPECT_EQ(body.at("mBSSessionChargingInformation").at("mBSServiceType"), "BROADCAST");
        EXPECT_EQ(body.at("mBSSessionChargingInformation").at("mBSSessionID").at("tmgi"),
                  made_.at("tmgi"));
        const auto& usage = body.at("multipleUnitUsage").at(0);
        EXPECT_EQ(usage.at("ratingGroup"), 31);
        if (usage.contains("usedUnitContainer")) {
            used += usage.at("usedUnitContainer").at(0).at("downlinkVolume").get<std::uint64_t>();
        }
        if (one.at("what") != "/release") {
            granted += 300;
        }
        EXPECT_LE(used, granted) << "nothing is used that was not granted before";
    }
    EXPECT_EQ(used, heard / 2 * 128) << "once, not for each of the two base stations";

    // The credit ends while it is on the air.
    give_credit(1);
    const auto short_one = start(more);
    const auto other = made_.at("ingressTunAddr").at(0);
    ASSERT_TRUE(told({"STARTED", "TERMINATED", "STARTED"}) || told({"STARTED", "STARTED"}));
    for (int i = 0; i < 5; ++i) {
        air.send(other);
    }
    EXPECT_TRUE(nf_test::wait_until_ready(
        [&] {
            const auto all = news();
            return all.back() == "TERMINATED";
        },
        15s));
    EXPECT_TRUE(is_released());
    EXPECT_EQ(send("DELETE", short_one).status, 404);
}

TEST_F(Broadcast, TheAreasOfOneServiceAreTogether) {
    auto& first = station(0x100, 1);
    const auto at = start({{"mbsServiceArea", area({"000001"})}, {"locationDependent", true}});
    const auto setup = first.hear(0);
    ASSERT_EQ(setup.areas.size(), 1U);
    EXPECT_EQ(setup.areas[0].session, 1);
    EXPECT_EQ(bc::read_wanted(setup.transfer).value().flows,
              (std::vector<bc::QosFlow>{{.id = 1, .five_qi = 9, .priority = 15}}))
        << "no quality was asked for";

    auto& second = station(0x200, 2);
    const json same{{"mbsSessionId", {{"tmgi", made_.at("tmgi")}}},
                    {"tmgiAllocReq", false},
                    {"mbsServiceArea", area({"000002"})},
                    {"locationDependent", true}};
    const auto other = start(same);
    EXPECT_EQ(made_.at("areaSessionId"), 2);
    const auto both = second.hear(0);
    EXPECT_EQ(both.procedure, bc::kSetup);
    ASSERT_EQ(both.areas.size(), 2U);
    EXPECT_EQ(both.areas[1].session, 2);
    EXPECT_EQ(first.hear(1).procedure, bc::kModification);
    EXPECT_TRUE(told({"STARTED", "STARTED"}));

    EXPECT_EQ(send("DELETE", other).status, 204);
    EXPECT_EQ(second.hear(1).procedure, bc::kRelease);
    EXPECT_EQ(first.hear(2).areas.size(), 1U);
    EXPECT_EQ(send("DELETE", at).status, 204);
    EXPECT_EQ(first.hear(3).procedure, bc::kRelease);
}

TEST_F(Broadcast, IsTriedAgainUntilAStationTakesIt) {
    auto& only = station(0x100, 1, Station::Does::Say_no);
    start({{"mbsServiceArea", area({"000001"})}});
    EXPECT_EQ(only.hear(0).procedure, bc::kSetup);
    EXPECT_EQ(only.hear(1).procedure, bc::kSetup) << "after broadcast_retry_seconds";
    EXPECT_TRUE(news().empty());
    only.now(Station::Does::Say_yes);
    EXPECT_TRUE(told({"STARTED"}));

    // It cannot go on: the last one, so the broadcast is over, and begins again later.
    const auto before = only.heard().size();
    only.give_up(only.heard().back().session);
    EXPECT_EQ(only.hear(before).procedure, bc::kRelease);
    EXPECT_TRUE(told({"STARTED", "TERMINATED", "STARTED"}, 15s)) << json(news());
    EXPECT_EQ(only.hear(before + 1).procedure, bc::kSetup);
}

TEST_F(Broadcast, ASilentStationDoesNotStopTheOthers) {
    auto& first = station(0x100, 1);
    auto& silent = station(0x200, 2, Station::Does::Nothing);
    start({{"mbsServiceArea", area({"000001", "000002"})}});
    EXPECT_EQ(silent.hear(0).procedure, bc::kSetup);
    EXPECT_TRUE(news().empty()) << "not all have answered";
    EXPECT_TRUE(told({"STARTED"})) << "after broadcast_response_seconds";
    silent.now(Station::Does::Say_yes);
    EXPECT_EQ(silent.hear(1).procedure, bc::kSetup) << "it is asked again";
    std::this_thread::sleep_for(3s); // the second request can have come before its change of mind
    const auto asked = silent.heard().size();
    EXPECT_LE(asked, 3U);
    std::this_thread::sleep_for(3s);
    EXPECT_EQ(silent.heard().size(), asked) << "and then no more";
    EXPECT_EQ(first.heard().size(), 1U);
}

TEST_F(Broadcast, OutlivesRestarts) {
    auto& first = station(0x100, 1);
    start({{"mbsServiceArea", area({"000001", "000002"})}, {"mbsServInfo", service("radio")}});
    const auto setup = first.hear(0);
    EXPECT_TRUE(told({"STARTED"}));

    // A station that comes later, and the first one again.
    EXPECT_EQ(station(0x200, 2).hear(0), setup);
    EXPECT_EQ(station(0x100, 1).hear(0), setup);

    // The MB-SMF again: nothing is asked twice, and it still knows how to end it.
    mbsmf_.reset();
    mbsmf_.emplace(MBSMF_PATH);
    nf_test::wait_tcp_listening(7862);
    std::this_thread::sleep_for(3s);
    EXPECT_EQ(stations_[1]->heard().size(), 1U);

    // The AMF again: the stations come back and have the broadcast again.
    amf_.reset();
    stations_.clear();
    start_amf();
    auto& back = station(0x100, 1);
    EXPECT_EQ(back.hear(0), setup);
    EXPECT_EQ(news(), std::vector<std::string>{"STARTED"});
}

} // namespace
