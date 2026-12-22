// ADR-0842: the UDM side of SBI-based SMS (TS 23.540), driven over real nrf/udr/udm processes.
//
// - Nudm_UECM_SendRoutingInfoForSM with the recipient's GPSI (TS 23.540 5.1.2 step 3-4): the UDM
//   resolves it to the SUPI through the UDR's Identity Data and answers with the SMSF the UE
//   registered.
// - Nudm_EE UE_REACHABILITY_FOR_SMS made with a GPSI (TS 23.540 5.1.5 step 11) and
//   UE_MEMORY_AVAILABLE_FOR_SMS: the SMSF's registration / its ueMemoryAvailableInd update
//   notifies the subscriber with a MonitoringReport, and the UDM deletes the subscription
//   (TS 23.540 5.1.8 steps 2-4).
//
// The test process plays the SMS-GMSC: it subscribes, and its in-process HTTP/2 server is the
// callbackReference.
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"
#include "udr_test_provisioning.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

constexpr int kReceiverPort = 19987;
constexpr const char* kUdm = "https://127.0.0.1:7780";
constexpr const char* kUdr = "https://127.0.0.1:7781";

sbi_core::http2::Client make_client() {
    sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    return sbi_core::http2::Client(std::move(tls));
}

sbi_core::http2::ClientResponse send(sbi_core::http2::Client& c,
                                     const std::string& method,
                                     const std::string& url,
                                     const std::string& content_type = "",
                                     const std::string& body = "") {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!content_type.empty()) {
        req.headers.emplace("content-type", content_type);
    }
    req.body = body;
    auto resp = c.send(req);
    if (!resp.has_value()) {
        sbi_core::http2::ClientResponse failed;
        failed.body = resp.error(); // status 0: no answer
        return failed;
    }
    return *resp;
}

// The SMS-GMSC's notification endpoint (TS 29.503 eventOccurrenceNotification callback).
class Receiver {
public:
    Receiver()
        : server_(ioc_,
                  "127.0.0.1",
                  kReceiverPort,
                  sbi_core::http2::TlsConfig{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                                             .key_path = CERTS_DIR "/hello-nf/key.pem",
                                             .ca_path = CERTS_DIR "/ca/ca.crt"}) {
        server_.add_route("POST", "/ee-notify", [this](const sbi_core::http2::Request& req) {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                notes_.push_back(json::parse(req.body, nullptr, false));
            }
            cv_.notify_all();
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
        server_.start();
        thread_ = std::thread([this] { ioc_.run(); });
    }
    ~Receiver() {
        ioc_.stop();
        thread_.join();
    }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;

    static std::string url() {
        return "https://127.0.0.1:" + std::to_string(kReceiverPort) + "/ee-notify";
    }
    // Waits for the n-th notification (1-based) and returns it; null when it never came.
    json wait_for(std::size_t n, std::chrono::seconds limit) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_.wait_for(lock, limit, [&] { return notes_.size() >= n; })) {
            return nullptr;
        }
        return notes_.at(n - 1);
    }
    std::size_t count() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return notes_.size();
    }

private:
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<json> notes_;
};

json ee_subscription(const std::string& event_type) {
    return json{{"callbackReference", Receiver::url()},
                {"monitoringConfigurations", json{{"1", json{{"eventType", event_type}}}}}};
}

} // namespace

TEST(UdmSmsRoutingIntegration, GpsiRoutingInfoAndSmsReachabilityNotifications) {
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    nf_test::wait_tcp_listening(7777);
    nf_test::SpawnedProcess udr(UDR_PATH);
    ASSERT_GT(udr.pid(), 0) << "failed to fork udr";
    nf_test::wait_tcp_listening(7781);
    nf_test::SpawnedProcess udm(UDM_PATH);
    ASSERT_GT(udm.pid(), 0) << "failed to fork udm";
    nf_test::wait_tcp_listening(7780);

    auto c = make_client();
    nf_test::attach_test_tokens(c);
    Receiver gmsc;

    // A subscriber and GPSI of this run only (ADR-0565: the UDR takes identity data only for a
    // provisioned user), so a lab UDR that earlier runs left data in cannot match.
    const auto run = std::to_string(1000000 + ::getpid() % 1000000).substr(1); // 6 digits
    const std::string supi = "imsi-999708842" + run;
    const std::string msisdn = "99971842" + run;
    const std::string gpsi = "msisdn-" + msisdn;
    const auto provisioned = nf_test::provision_subscriber(supi, msisdn);
    ASSERT_TRUE(provisioned.has_value()) << provisioned.error();
    const auto ident = send(
        c,
        "PATCH",
        std::string(kUdr) + "/nudr-dr/v2/subscription-data/" + gpsi + "/identity-data",
        "application/json-patch+json",
        json::array({json{{"op", "add"}, {"path", "/supiList"}, {"value", json::array({supi})}}})
            .dump());
    ASSERT_TRUE(ident.status == 200 || ident.status == 204) << ident.status << " " << ident.body;

    // An unknown GPSI: no SUPI at the UDR -> 404 USER_NOT_FOUND, for routing and for EE.
    {
        const auto r =
            send(c,
                 "POST",
                 std::string(kUdm) +
                     "/nudm-uecm/v1/msisdn-99979999999/registrations/send-routing-info-sm",
                 "application/json",
                 "{}");
        EXPECT_EQ(r.status, 404) << r.body;
        EXPECT_NE(r.body.find("USER_NOT_FOUND"), std::string::npos) << r.body;
        const auto e = send(c,
                            "POST",
                            std::string(kUdm) + "/nudm-ee/v1/msisdn-99979999999/ee-subscriptions",
                            "application/json",
                            ee_subscription("UE_REACHABILITY_FOR_SMS").dump());
        EXPECT_EQ(e.status, 404) << e.body;
    }

    // TS 23.540 5.1.5 step 11: the SMS-GMSC subscribes by GPSI while no SMSF is registered.
    const auto sub = send(c,
                          "POST",
                          std::string(kUdm) + "/nudm-ee/v1/" + gpsi + "/ee-subscriptions",
                          "application/json",
                          ee_subscription("UE_REACHABILITY_FOR_SMS").dump());
    ASSERT_EQ(sub.status, 201) << sub.body;
    const auto sub_id =
        json::parse(sub.body).at("eeSubscription").at("subscriptionId").get<std::string>();

    // No SMSF registered yet: no routing information (TS 23.540 5.1.5 step 4).
    {
        const auto r = send(c,
                            "POST",
                            std::string(kUdm) + "/nudm-uecm/v1/" + gpsi +
                                "/registrations/send-routing-info-sm",
                            "application/json",
                            "{}");
        EXPECT_EQ(r.status, 404) << r.body;
    }

    // TS 23.540 5.1.8 step 2: the SMSF registers for the UE (under the SUPI) ...
    const json smsf_reg{{"smsfInstanceId", "5a3f7c1e-8d2b-4e6a-9c10-00000000005f"},
                        {"plmnId", json{{"mcc", "999"}, {"mnc", "70"}}}};
    {
        const auto r =
            send(c,
                 "PUT",
                 std::string(kUdm) + "/nudm-uecm/v1/" + supi + "/registrations/smsf-3gpp-access",
                 "application/json",
                 smsf_reg.dump());
        ASSERT_TRUE(r.status == 201 || r.status == 200) << r.status << " " << r.body;
    }
    // ... and steps 3-4: the SMS-GMSC is notified, with the GPSI it subscribed with.
    const json note = gmsc.wait_for(1, std::chrono::seconds(10));
    ASSERT_TRUE(note.is_array()) << note.dump();
    ASSERT_EQ(note.size(), 1U) << note.dump();
    EXPECT_EQ(note.at(0).at("referenceId"), 1);
    EXPECT_EQ(note.at(0).at("eventType"), "UE_REACHABILITY_FOR_SMS");
    EXPECT_EQ(note.at(0).at("reachabilityForSmsReport").at("smsfAccessType"), "3GPP_ACCESS");
    EXPECT_EQ(note.at(0).at("gpsi"), gpsi);
    EXPECT_TRUE(note.at(0).contains("timeStamp"));

    // The UDM deleted the subscription once it had notified (step 4).
    {
        const auto r = send(
            c, "DELETE", std::string(kUdm) + "/nudm-ee/v1/" + gpsi + "/ee-subscriptions/" + sub_id);
        EXPECT_EQ(r.status, 404) << r.body;
    }

    // TS 23.540 5.1.2 steps 3-4: routing information by GPSI names the registered SMSF.
    {
        const auto r = send(c,
                            "POST",
                            std::string(kUdm) + "/nudm-uecm/v1/" + gpsi +
                                "/registrations/send-routing-info-sm",
                            "application/json",
                            "{}");
        ASSERT_EQ(r.status, 200) << r.body;
        const auto j = json::parse(r.body);
        EXPECT_EQ(j.at("supi"), supi);
        EXPECT_EQ(j.at("smsf3Gpp").at("smsfInstanceId"), smsf_reg.at("smsfInstanceId"));
    }

    // UE_MEMORY_AVAILABLE_FOR_SMS, subscribed by SUPI: the SMSF's Nudm_UECM_Update with
    // ueMemoryAvailableInd (TS 23.540 5.1.8 step 2) notifies it.
    {
        const auto s = send(c,
                            "POST",
                            std::string(kUdm) + "/nudm-ee/v1/" + supi + "/ee-subscriptions",
                            "application/json",
                            ee_subscription("UE_MEMORY_AVAILABLE_FOR_SMS").dump());
        ASSERT_EQ(s.status, 201) << s.body;
        // An update without the indication notifies nobody.
        const auto quiet = send(
            c,
            "PATCH",
            std::string(kUdm) + "/nudm-uecm/v1/" + supi + "/registrations/smsf-3gpp-access",
            "application/merge-patch+json",
            json{{"smsfInstanceId", smsf_reg.at("smsfInstanceId")}, {"ueMemoryAvailableInd", false}}
                .dump());
        ASSERT_EQ(quiet.status, 204) << quiet.body;
        const auto p = send(
            c,
            "PATCH",
            std::string(kUdm) + "/nudm-uecm/v1/" + supi + "/registrations/smsf-3gpp-access",
            "application/merge-patch+json",
            json{{"smsfInstanceId", smsf_reg.at("smsfInstanceId")}, {"ueMemoryAvailableInd", true}}
                .dump());
        ASSERT_EQ(p.status, 204) << p.body;
        const json mem = gmsc.wait_for(2, std::chrono::seconds(10));
        ASSERT_TRUE(mem.is_array()) << mem.dump();
        EXPECT_EQ(mem.at(0).at("eventType"), "UE_MEMORY_AVAILABLE_FOR_SMS");
        EXPECT_FALSE(mem.at(0).contains("gpsi")) << "subscribed by SUPI";
        EXPECT_FALSE(mem.at(0).contains("reachabilityForSmsReport"));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(gmsc.count(), 2U) << "one notification per subscription, then none";

    // Clean up the UDM state this test made (its process ends with the test anyway).
    send(c,
         "DELETE",
         std::string(kUdm) + "/nudm-uecm/v1/" + supi + "/registrations/smsf-3gpp-access");
}
