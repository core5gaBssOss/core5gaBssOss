// ADR-0660: the SMF part of the network triggered service request for downlink data, against the
// real SMF binary. Derived from the call flows of TS 23.502 V19.9.0:
//
// - 4.2.6 (AN release) steps 5-7: Nsmf_PDUSession_UpdateSMContext with upCnxState DEACTIVATED ->
//   N4 Session Modification "Buffering on" (Update FAR, Apply Action BUFF+NOCP) -> 200 with
//   upCnxState DEACTIVATED.
// - 4.2.3.3 steps 2a-3a: the UPF's Data Notification (PFCP Session Report Request with a Downlink
//   Data Report) -> Data Notification Ack (Session Report Response) -> N1N2MessageTransfer with
//   the N2 SM information (PDU_RES_SETUP_REQ), no N1 SM container, and the failure notification
//   URI. A second report while the AMF is paging sends nothing.
// - The N1N2TransferFailure notification (UE_NOT_RESPONDING) -> step 3c, Update FAR DROP.
// - 4.2.3.2 (Service Request): upCnxState ACTIVATING -> 200 with the same N2 SM information.
//
// The UPF is scripted in-process (127.0.0.1:8805; the SMF's own PFCP port is 8806): the real
// UPF has no downlink datapath and so never sends a Downlink Data Report (ADR-0660). The AMF
// (7778) is an in-process stand-in. NRF, SMF and PCF are the real binaries.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
using namespace std::chrono_literals;

constexpr std::uint32_t kUlTeid = 0x00001234;
constexpr std::uint64_t kUpSeid = 0x5500000000000001ULL;

class IoContextThread {
public:
    explicit IoContextThread(boost::asio::io_context& ioc) : ioc_(ioc) {
        thread_ = std::thread([&ioc] { ioc.run(); });
    }
    ~IoContextThread() {
        ioc_.stop();
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    IoContextThread(const IoContextThread&) = delete;
    IoContextThread& operator=(const IoContextThread&) = delete;

private:
    boost::asio::io_context& ioc_;
    std::thread thread_;
};

// A scripted N4 peer: answers Association Setup, Session Establishment (UP F-SEID, one Created
// PDR with an allocated F-TEID) and Session Modification (accepted, IEs recorded), and can send a
// Session Report Request.
class ScriptedUpf {
public:
    ScriptedUpf()
        : socket_(
              ioc_,
              boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 8805)) {
        timeval timeout{.tv_sec = 0, .tv_usec = 200000};
        setsockopt(socket_.native_handle(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        thread_ = std::thread([this] { loop(); });
    }
    ~ScriptedUpf() {
        stop_ = true;
        // Asio's synchronous receive_from waits in poll() on a would-block, so SO_RCVTIMEO never
        // returns control to the loop; one datagram to our own port wakes it to see stop_.
        boost::system::error_code ignored;
        boost::asio::ip::udp::socket waker(ioc_, boost::asio::ip::udp::v4());
        waker.send_to(boost::asio::buffer("x", 1), socket_.local_endpoint(ignored), 0, ignored);
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    ScriptedUpf(const ScriptedUpf&) = delete;
    ScriptedUpf& operator=(const ScriptedUpf&) = delete;

    std::optional<std::uint64_t> cp_seid() {
        std::lock_guard lock(mutex_);
        return cp_seid_;
    }
    std::vector<std::vector<std::uint8_t>> modifications() {
        std::lock_guard lock(mutex_);
        return modifications_;
    }
    std::size_t report_responses() {
        std::lock_guard lock(mutex_);
        return report_responses_;
    }
    std::optional<pfcp_core::Cause> last_report_response_cause() {
        std::lock_guard lock(mutex_);
        return last_report_cause_;
    }

    // A PFCP Session Report Request with Report Type DLDR and a Downlink Data Report naming the
    // downlink PDR (ID 2), to the SMF's PFCP port.
    void send_downlink_data_report(std::uint64_t cp_seid) {
        std::vector<std::uint8_t> report;
        pfcp_core::encode_ie(report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                             pfcp_core::encode_pdr_id(2));
        std::vector<std::uint8_t> ies;
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::ReportType),
                             pfcp_core::encode_report_type_downlink_data_report());
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::DownlinkDataReport), report);
        pfcp_core::Header header;
        header.has_seid = true;
        header.seid = cp_seid;
        header.message_type = pfcp_core::MessageType::SessionReportRequest;
        header.sequence_number = next_sequence_++;
        auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        pdu.insert(pdu.end(), ies.begin(), ies.end());
        socket_.send_to(boost::asio::buffer(pdu),
                        boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"),
                                                       pfcp_core::kSmfCpFunctionPfcpPort));
    }

private:
    void reply(const boost::asio::ip::udp::endpoint& to,
               const pfcp_core::Header& request,
               pfcp_core::MessageType type,
               const std::vector<std::uint8_t>& ies,
               std::uint64_t seid) {
        pfcp_core::Header header;
        header.has_seid = request.has_seid;
        header.seid = seid;
        header.message_type = type;
        header.sequence_number = request.sequence_number;
        auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        pdu.insert(pdu.end(), ies.begin(), ies.end());
        socket_.send_to(boost::asio::buffer(pdu), to);
    }

    void loop() {
        std::vector<std::uint8_t> buffer(65535);
        while (!stop_) {
            boost::asio::ip::udp::endpoint sender;
            boost::system::error_code ec;
            const auto n = socket_.receive_from(boost::asio::buffer(buffer), sender, 0, ec);
            if (ec || n == 0) {
                continue;
            }
            const std::vector<std::uint8_t> bytes(buffer.begin(), buffer.begin() + n);
            std::size_t offset = 0;
            std::uint16_t ies_length = 0;
            const auto header = pfcp_core::decode_header(bytes, offset, ies_length);
            if (!header.has_value() || offset + ies_length > bytes.size()) {
                continue;
            }
            const std::vector<std::uint8_t> ie_bytes(bytes.begin() + offset,
                                                     bytes.begin() + offset + ies_length);
            std::vector<std::uint8_t> accepted;
            pfcp_core::encode_ie(accepted,
                                 static_cast<std::uint16_t>(pfcp_core::IeType::Cause),
                                 pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
            switch (header->message_type) {
                case pfcp_core::MessageType::AssociationSetupRequest: {
                    auto ies = accepted;
                    pfcp_core::encode_ie(ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                                         pfcp_core::encode_node_id_ipv4({127, 0, 0, 1}));
                    pfcp_core::encode_ie(
                        ies,
                        static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                        pfcp_core::encode_recovery_time_stamp(std::time(nullptr)));
                    reply(
                        sender, *header, pfcp_core::MessageType::AssociationSetupResponse, ies, 0);
                    break;
                }
                case pfcp_core::MessageType::SessionEstablishmentRequest: {
                    const auto ies_in = pfcp_core::decode_ies(ie_bytes);
                    const auto* f_seid_ie =
                        ies_in.has_value()
                            ? pfcp_core::find_ie(
                                  *ies_in, static_cast<std::uint16_t>(pfcp_core::IeType::FSeid))
                            : nullptr;
                    const auto cp_f_seid = f_seid_ie != nullptr
                                               ? pfcp_core::decode_f_seid_ipv4(f_seid_ie->value)
                                               : std::nullopt;
                    if (!cp_f_seid.has_value()) {
                        continue;
                    }
                    {
                        std::lock_guard lock(mutex_);
                        cp_seid_ = cp_f_seid->seid;
                    }
                    auto ies = accepted;
                    pfcp_core::encode_ie(ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                                         pfcp_core::encode_f_seid_ipv4({kUpSeid, {127, 0, 0, 1}}));
                    std::vector<std::uint8_t> created_pdr;
                    pfcp_core::encode_ie(created_pdr,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                         pfcp_core::encode_pdr_id(1));
                    pfcp_core::encode_ie(
                        created_pdr,
                        static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                        pfcp_core::encode_f_teid_allocated_ipv4(kUlTeid, {127, 0, 0, 1}));
                    pfcp_core::encode_ie(ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr),
                                         created_pdr);
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionEstablishmentResponse,
                          ies,
                          cp_f_seid->seid);
                    break;
                }
                case pfcp_core::MessageType::SessionModificationRequest: {
                    std::uint64_t cp_seid = 0;
                    {
                        std::lock_guard lock(mutex_);
                        modifications_.push_back(ie_bytes);
                        cp_seid = cp_seid_.value_or(0);
                    }
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionModificationResponse,
                          accepted,
                          cp_seid);
                    break;
                }
                case pfcp_core::MessageType::SessionReportResponse: {
                    const auto ies_in = pfcp_core::decode_ies(ie_bytes);
                    const auto* cause_ie =
                        ies_in.has_value()
                            ? pfcp_core::find_ie(
                                  *ies_in, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
                            : nullptr;
                    std::lock_guard lock(mutex_);
                    ++report_responses_;
                    last_report_cause_ = cause_ie != nullptr
                                             ? pfcp_core::decode_cause(cause_ie->value)
                                             : std::nullopt;
                    break;
                }
                default:
                    break;
            }
        }
    }

    boost::asio::io_context ioc_;
    boost::asio::ip::udp::socket socket_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint32_t> next_sequence_{1};
    std::mutex mutex_;
    std::optional<std::uint64_t> cp_seid_;
    std::vector<std::vector<std::uint8_t>> modifications_;
    std::size_t report_responses_ = 0;
    std::optional<pfcp_core::Cause> last_report_cause_;
};

// The Apply Action of the single Update FAR (FAR ID 2) in a modification's IEs.
std::optional<std::vector<std::uint8_t>>
update_far_apply_action(const std::vector<std::uint8_t>& ies_bytes) {
    const auto ies = pfcp_core::decode_ies(ies_bytes);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* update_far =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpdateFar));
    if (update_far == nullptr) {
        return std::nullopt;
    }
    const auto inner = pfcp_core::decode_ies(update_far->value);
    if (!inner.has_value()) {
        return std::nullopt;
    }
    const auto* far_id =
        pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::FarId));
    const auto* action =
        pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(pfcp_core::IeType::ApplyAction));
    if (far_id == nullptr || action == nullptr || pfcp_core::decode_far_id(far_id->value) != 2u) {
        return std::nullopt;
    }
    return action->value;
}

struct ReceivedTransfer {
    json data;
    std::vector<sbi_core::multipart::Part> parts;
};

std::optional<std::vector<std::uint8_t>>
part_bytes(const std::vector<sbi_core::multipart::Part>& parts, const std::string& content_id) {
    for (const auto& part : parts) {
        if (part.content_id.has_value() && *part.content_id == content_id) {
            return std::vector<std::uint8_t>(part.body.begin(), part.body.end());
        }
    }
    return std::nullopt;
}

sbi_core::http2::TlsConfig test_tls() {
    return sbi_core::http2::TlsConfig{
        .cert_path = CERTS_DIR "/hello-nf/cert.pem",
        .key_path = CERTS_DIR "/hello-nf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
        .verify = {},
    };
}

std::string fetch_smf_token() {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7777/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body =
        "grant_type=client_credentials&nfInstanceId=" + std::string(nf_test::kTestAfInstanceId) +
        "&scope=nsmf-pdusession&targetNfType=SMF";
    auto resp = nf_test::send_token_request(req);
    if (!resp.has_value() || resp->status != 200) {
        return "";
    }
    return json::parse(resp->body).at("access_token").get<std::string>();
}

template <typename Pred> bool eventually(Pred pred, std::chrono::milliseconds limit = 5000ms) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return pred();
}

} // namespace

TEST(SmfDlDataPaging, AnReleaseBuffersAndADownlinkDataReportPagesTheUe) {
    std::mutex mutex;
    std::vector<ReceivedTransfer> received;

    boost::asio::io_context amf_ioc;
    sbi_core::http2::Server amf(amf_ioc, "127.0.0.1", 7778, test_tls());
    amf.add_route(
        "POST",
        "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
        [&](const sbi_core::http2::Request& req) {
            ReceivedTransfer r;
            if (const auto ct = req.headers.find("content-type"); ct != req.headers.end()) {
                if (auto parts = sbi_core::multipart::parse(ct->second, req.body);
                    parts.has_value()) {
                    r.parts = *parts;
                    for (const auto& part : r.parts) {
                        if (part.content_type == "application/json") {
                            r.data = json::parse(part.body, nullptr, false);
                        }
                    }
                }
            }
            const bool paging = !r.data.contains("n1MessageContainer");
            {
                std::lock_guard lock(mutex);
                received.push_back(std::move(r));
            }
            // TS 29.518 5.2.2.3.1: 202 ATTEMPTING_TO_REACH_UE for a CM-IDLE UE.
            sbi_core::http2::Response resp;
            resp.status = paging ? 202 : 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body =
                json{{"cause", paging ? "ATTEMPTING_TO_REACH_UE" : "N1_N2_TRANSFER_INITIATED"}}
                    .dump();
            return resp;
        });
    amf.start();
    IoContextThread amf_thread(amf_ioc);

    ScriptedUpf upf;

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    std::this_thread::sleep_for(200ms);
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f1", "AMF");
    // The SMF discovers its UPF through the NRF; this profile points it at the scripted one.
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0) << "failed to fork smf";
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0) << "failed to fork pcf";

    sbi_core::http2::Client client(test_tls());
    ASSERT_TRUE(eventually(
        [&] {
            sbi_core::http2::ClientRequest probe;
            probe.method = "GET";
            probe.url =
                "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/nonexistent/retrieve";
            return client.send(probe).has_value();
        },
        10000ms))
        << "smf never became reachable";
    {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent";
        ASSERT_TRUE(nf_test::wait_until_ready([&] { return client.send(probe).has_value(); },
                                              std::chrono::seconds(5)))
            << "pcf never became reachable";
    }
    const std::string token = fetch_smf_token();
    ASSERT_FALSE(token.empty());
    const std::string api = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";

    // Establish a PDU session; retry until the N4 association is up and the session got its N4
    // session (the establishment transfer then carries N2 SM information).
    std::string ref;
    for (int attempt = 0; attempt < 60 && ref.empty(); ++attempt) {
        const auto pdu_session_id = 5;
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body =
            json{
                {"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                {"servingNetwork", json{{"mcc", "999"}, {"mnc", "70"}}},
                {"anType", "3GPP_ACCESS"},
                {"smContextStatusUri", "https://example.com/sm-status"},
                {"supi", "imsi-999700000000660"},
                {"pduSessionId", pdu_session_id},
                {"dnn", "internet"},
                {"sNssai", json{{"sst", 1}}},
                {"n1SmMsg", json{{"contentId", "n1SmMsg"}}},
            }
                .dump();
        sbi_core::multipart::Part n1_part;
        n1_part.content_type = "application/vnd.3gpp.5gnas";
        n1_part.content_id = "n1SmMsg";
        const std::vector<std::uint8_t> establishment_request{
            0x2E, static_cast<std::uint8_t>(pdu_session_id), 0x01, 0xC1};
        n1_part.body.assign(establishment_request.begin(), establishment_request.end());
        const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
        sbi_core::http2::ClientRequest create;
        create.method = "POST";
        create.url = api;
        create.headers.emplace("content-type", encoded.content_type_header);
        create.headers.emplace("authorization", "Bearer " + token);
        create.body = encoded.body;
        const auto resp = client.send(create);
        if (resp.has_value() && resp->status == 201 && upf.cp_seid().has_value()) {
            const auto loc = resp->headers.find("location");
            if (loc != resp->headers.end()) {
                ref = loc->second.substr(loc->second.rfind('/') + 1);
            }
        }
        if (ref.empty()) {
            std::this_thread::sleep_for(250ms);
        }
    }
    ASSERT_FALSE(ref.empty()) << "no PDU session got an N4 session from the scripted UPF";
    const auto cp_seid = upf.cp_seid();
    ASSERT_TRUE(cp_seid.has_value());
    std::size_t transfers_after_establishment = 0;
    {
        std::lock_guard lock(mutex);
        transfers_after_establishment = received.size();
    }
    const auto modifications_before = upf.modifications().size();

    auto modify = [&](const json& body) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = api + "/" + ref + "/modify";
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace("authorization", "Bearer " + token);
        req.body = body.dump();
        return client.send(req);
    };

    // 4.2.6 steps 5-7: deactivation turns buffering on at the UPF.
    const auto deactivated = modify(json{{"upCnxState", "DEACTIVATED"}});
    ASSERT_TRUE(deactivated.has_value());
    ASSERT_EQ(deactivated->status, 200) << deactivated->body;
    EXPECT_EQ(json::parse(deactivated->body).value("upCnxState", ""), "DEACTIVATED");
    {
        const auto mods = upf.modifications();
        ASSERT_EQ(mods.size(), modifications_before + 1);
        EXPECT_EQ(update_far_apply_action(mods.back()), (std::vector<std::uint8_t>{0x0C}))
            << "step 6a should be Update FAR 2 with Apply Action BUFF+NOCP";
    }

    // 4.2.3.3 steps 2a-3a.
    upf.send_downlink_data_report(*cp_seid);
    ASSERT_TRUE(eventually([&] { return upf.report_responses() >= 1; }))
        << "no Session Report Response (step 2b)";
    EXPECT_EQ(upf.last_report_response_cause(), pfcp_core::Cause::RequestAccepted);
    ASSERT_TRUE(eventually([&] {
        std::lock_guard lock(mutex);
        return received.size() > transfers_after_establishment;
    })) << "no N1N2MessageTransfer after the Downlink Data Report (step 3a)";
    ReceivedTransfer paging;
    {
        std::lock_guard lock(mutex);
        paging = received.back();
    }
    EXPECT_FALSE(paging.data.contains("n1MessageContainer"));
    EXPECT_EQ(paging.data.value("pduSessionId", 0), 5);
    const auto& sm_info = paging.data.at("n2InfoContainer").at("smInfo");
    EXPECT_EQ(sm_info.at("n2InfoContent").at("ngapIeType"), "PDU_RES_SETUP_REQ");
    EXPECT_EQ(sm_info.at("sNssai").at("sst"), 1);
    const auto failure_uri = paging.data.value("n1n2FailureTxfNotifURI", std::string{});
    ASSERT_FALSE(failure_uri.empty());
    const auto paging_n2 =
        part_bytes(paging.parts,
                   sm_info.at("n2InfoContent").at("ngapData").at("contentId").get<std::string>());
    ASSERT_TRUE(paging_n2.has_value());
    EXPECT_FALSE(paging_n2->empty());

    // The AMF is paging: a second report is acknowledged but sends nothing more.
    upf.send_downlink_data_report(*cp_seid);
    ASSERT_TRUE(eventually([&] { return upf.report_responses() >= 2; }));
    std::this_thread::sleep_for(1s);
    {
        std::lock_guard lock(mutex);
        EXPECT_EQ(received.size(), transfers_after_establishment + 1);
    }

    // Paging timed out: the AMF's N1N2TransferFailure notification -> step 3c, discard.
    {
        sbi_core::http2::ClientRequest notify;
        notify.method = "POST";
        notify.url = failure_uri;
        notify.headers.emplace("content-type", "application/json");
        notify.body = json{{"cause", "UE_NOT_RESPONDING"},
                           {"n1n2MsgDataUri", "https://127.0.0.1:7778/n1n2/1"}}
                          .dump();
        const auto resp = client.send(notify);
        ASSERT_TRUE(resp.has_value());
        EXPECT_EQ(resp->status, 204) << resp->body;
        const auto mods = upf.modifications();
        ASSERT_EQ(mods.size(), modifications_before + 2);
        EXPECT_EQ(update_far_apply_action(mods.back()), (std::vector<std::uint8_t>{0x01}))
            << "step 3c should be Update FAR 2 with Apply Action DROP";
    }

    // 4.2.3.2: the UE's Service Request -> the same N2 SM information for the gNB.
    const auto activating = modify(json{{"upCnxState", "ACTIVATING"}});
    ASSERT_TRUE(activating.has_value());
    ASSERT_EQ(activating->status, 200) << activating->body;
    const auto ct = activating->headers.find("content-type");
    ASSERT_NE(ct, activating->headers.end());
    const auto parts = sbi_core::multipart::parse(ct->second, activating->body);
    ASSERT_TRUE(parts.has_value());
    json updated;
    for (const auto& part : *parts) {
        if (part.content_type == "application/json") {
            updated = json::parse(part.body);
        }
    }
    EXPECT_EQ(updated.value("upCnxState", ""), "ACTIVATING");
    EXPECT_EQ(updated.value("n2SmInfoType", ""), "PDU_RES_SETUP_REQ");
    EXPECT_EQ(part_bytes(*parts, "n2SmInfo"), paging_n2);
}

// ADR-0789: a Downlink Data Report runs on the SMF's DL report queue, which main() joins when it
// returns after SIGTERM; it no longer runs on a detached thread. The stand-in AMF holds its 202 for
// 4 s, and SIGTERM goes to the SMF as soon as the AMF has the N1N2MessageTransfer. The SMF must
// still be running when the AMF answers (its worker was joined, not abandoned), and then exit
// normally with status 0. A detached thread let the SMF exit in about a second, with the request
// still open.
TEST(SmfDlDataPaging, SigtermWaitsForTheDownlinkDataReportInFlightAndExitsCleanly) {
    constexpr auto kAmfHold = 4s;
    std::atomic<bool> amf_received{false};
    std::atomic<bool> amf_answered{false};

    boost::asio::io_context amf_ioc;
    sbi_core::http2::Server amf(amf_ioc, "127.0.0.1", 7778, test_tls());
    amf.add_route(
        "POST",
        "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
        [&](const sbi_core::http2::Request& req) {
            json data;
            if (const auto ct = req.headers.find("content-type"); ct != req.headers.end()) {
                if (auto parts = sbi_core::multipart::parse(ct->second, req.body);
                    parts.has_value()) {
                    for (const auto& part : *parts) {
                        if (part.content_type == "application/json") {
                            data = json::parse(part.body, nullptr, false);
                        }
                    }
                }
            }
            const bool paging = !data.contains("n1MessageContainer");
            if (paging) {
                amf_received = true;
                std::this_thread::sleep_for(kAmfHold);
                amf_answered = true;
            }
            sbi_core::http2::Response resp;
            resp.status = paging ? 202 : 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body =
                json{{"cause", paging ? "ATTEMPTING_TO_REACH_UE" : "N1_N2_TRANSFER_INITIATED"}}
                    .dump();
            return resp;
        });
    amf.start();
    IoContextThread amf_thread(amf_ioc);

    ScriptedUpf upf;

    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    std::this_thread::sleep_for(200ms);
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f1", "AMF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0) << "failed to fork smf";
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0) << "failed to fork pcf";

    sbi_core::http2::Client client(test_tls());
    ASSERT_TRUE(eventually(
        [&] {
            sbi_core::http2::ClientRequest probe;
            probe.method = "GET";
            probe.url =
                "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/nonexistent/retrieve";
            return client.send(probe).has_value();
        },
        10000ms))
        << "smf never became reachable";
    {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = "https://127.0.0.1:7783/npcf-am-policy-control/v1/policies/nonexistent";
        ASSERT_TRUE(nf_test::wait_until_ready([&] { return client.send(probe).has_value(); },
                                              std::chrono::seconds(5)))
            << "pcf never became reachable";
    }
    const std::string token = fetch_smf_token();
    ASSERT_FALSE(token.empty());
    const std::string api = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";

    // The same PDU session as the test above, then 4.2.6's deactivation (buffering on).
    std::string ref;
    for (int attempt = 0; attempt < 60 && ref.empty(); ++attempt) {
        const auto pdu_session_id = 5;
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body =
            json{
                {"servingNfId", "00000000-0000-4000-8000-0000000000aa"},
                {"servingNetwork", json{{"mcc", "999"}, {"mnc", "70"}}},
                {"anType", "3GPP_ACCESS"},
                {"smContextStatusUri", "https://example.com/sm-status"},
                {"supi", "imsi-999700000000661"},
                {"pduSessionId", pdu_session_id},
                {"dnn", "internet"},
                {"sNssai", json{{"sst", 1}}},
                {"n1SmMsg", json{{"contentId", "n1SmMsg"}}},
            }
                .dump();
        sbi_core::multipart::Part n1_part;
        n1_part.content_type = "application/vnd.3gpp.5gnas";
        n1_part.content_id = "n1SmMsg";
        const std::vector<std::uint8_t> establishment_request{
            0x2E, static_cast<std::uint8_t>(pdu_session_id), 0x01, 0xC1};
        n1_part.body.assign(establishment_request.begin(), establishment_request.end());
        const auto encoded = sbi_core::multipart::encode({json_part, n1_part});
        sbi_core::http2::ClientRequest create;
        create.method = "POST";
        create.url = api;
        create.headers.emplace("content-type", encoded.content_type_header);
        create.headers.emplace("authorization", "Bearer " + token);
        create.body = encoded.body;
        const auto resp = client.send(create);
        if (resp.has_value() && resp->status == 201 && upf.cp_seid().has_value()) {
            const auto loc = resp->headers.find("location");
            if (loc != resp->headers.end()) {
                ref = loc->second.substr(loc->second.rfind('/') + 1);
            }
        }
        if (ref.empty()) {
            std::this_thread::sleep_for(250ms);
        }
    }
    ASSERT_FALSE(ref.empty()) << "no PDU session got an N4 session from the scripted UPF";
    const auto cp_seid = upf.cp_seid();
    ASSERT_TRUE(cp_seid.has_value());
    {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = api + "/" + ref + "/modify";
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace("authorization", "Bearer " + token);
        req.body = json{{"upCnxState", "DEACTIVATED"}}.dump();
        const auto deactivated = client.send(req);
        ASSERT_TRUE(deactivated.has_value());
        ASSERT_EQ(deactivated->status, 200) << deactivated->body;
    }

    // 4.2.3.3 steps 2a-3a, with the AMF holding its answer.
    upf.send_downlink_data_report(*cp_seid);
    ASSERT_TRUE(eventually([&] { return amf_received.load(); }))
        << "no N1N2MessageTransfer after the Downlink Data Report (step 3a)";
    ASSERT_FALSE(amf_answered.load());

    const auto sigterm_at = std::chrono::steady_clock::now();
    ASSERT_EQ(kill(smf.pid(), SIGTERM), 0);
    const auto deadline = sigterm_at + kAmfHold + nf_test::readiness_timeout(5s);
    bool exited = false;
    bool answered_before_exit = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const bool answered = amf_answered.load();
        siginfo_t info{};
        // WNOWAIT: only look; wait_for_exit() below reaps it and reads the status.
        if (waitid(P_PID, static_cast<id_t>(smf.pid()), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
            info.si_pid == smf.pid()) {
            exited = true;
            answered_before_exit = answered;
            break;
        }
        std::this_thread::sleep_for(20ms);
    }
    ASSERT_TRUE(exited) << "smf still running after SIGTERM";
    EXPECT_TRUE(answered_before_exit)
        << "smf exited while its N1N2MessageTransfer was still open: the Downlink Data Report "
           "worker was not joined";
    const int status = smf.wait_for_exit();
    ASSERT_TRUE(WIFEXITED(status)) << "smf did not exit normally (signal "
                                   << (WIFSIGNALED(status) ? WTERMSIG(status) : 0) << ")";
    EXPECT_EQ(WEXITSTATUS(status), 0);
}
