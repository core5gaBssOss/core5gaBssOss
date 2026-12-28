// ADR-0745 phase 1: a PDU session on DNN "ims" against the real SMF and PCF binaries. Derived from
// TS 23.502 V19.9.0 4.3.2.2.1 (UE-requested PDU Session Establishment): step 7b the PCF's
// SmPolicyDecision carries the IMS voice media PCC rule (config/pcf.json); step 10a the SMF's N4
// Session Establishment Request then carries, beside the session's default PDR 1 / QER 1, the
// rule's uplink PDR (ID 10, the rule's precedence, SDF Filter IE per TS 29.244 8.2.5, the same
// CHOOSE ID F-TEID as PDR 1 per 8.2.3) and its QER (ID 10, the flow's QFI, gate open). With no
// CHF reachable no rating group is granted, so no URR 10 and the voice QER's gate is closed (online
// charging fails closed) -- the granted case is covered by test_smf_pcc_flows (conformance).
//
// ADR-0837: and the flow going away again (TS 23.502 4.3.3.2 from step 1b), with a scripted CHF.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/multipart.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "no_charging.hpp"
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
constexpr std::uint64_t kEndedFlowOctets = 48'000;
constexpr std::uint32_t kEndedFlowSeconds = 95; // ADR-0806: the call lasted 95 s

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
    std::vector<std::vector<std::uint8_t>> establishments() {
        std::lock_guard lock(mutex_);
        return establishments_;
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
                        establishments_.push_back(ie_bytes);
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
                    auto ies = accepted;
                    const auto ies_in = pfcp_core::decode_ies(ie_bytes);
                    for (const auto& ie : ies_in.value_or(std::vector<pfcp_core::Ie>{})) {
                        if (ie.type != static_cast<std::uint16_t>(pfcp_core::IeType::RemoveUrr)) {
                            continue;
                        }
                        // TS 29.244 7.5.5.2: the removed URR's last usage. A Remove URR holds the
                        // URR ID IE, which the report repeats.
                        auto report = ie.value;
                        pfcp_core::encode_ie(report,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::UrSeqn),
                                             pfcp_core::encode_ur_seqn(4));
                        pfcp_core::encode_ie(
                            report,
                            static_cast<std::uint16_t>(pfcp_core::IeType::VolumeMeasurement),
                            pfcp_core::encode_volume_total(kEndedFlowOctets));
                        // ADR-0806: the call's seconds, from a URR that measures duration.
                        pfcp_core::encode_ie(
                            report,
                            static_cast<std::uint16_t>(pfcp_core::IeType::DurationMeasurement),
                            pfcp_core::encode_seconds(kEndedFlowSeconds));
                        pfcp_core::encode_ie(ies,
                                             static_cast<std::uint16_t>(
                                                 pfcp_core::IeType::UsageReportSessionModification),
                                             report);
                    }
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionModificationResponse,
                          ies,
                          cp_seid);
                    break;
                }
                case pfcp_core::MessageType::SessionDeletionRequest: {
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionDeletionResponse,
                          accepted,
                          cp_seid().value_or(0));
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
    std::vector<std::vector<std::uint8_t>> establishments_;
    std::size_t report_responses_ = 0;
    std::optional<pfcp_core::Cause> last_report_cause_;
};

// The Apply Action of the single Update FAR (FAR ID 2) in a modification's IEs.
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

static std::vector<pfcp_core::Ie> grouped(const std::vector<pfcp_core::Ie>& ies,
                                          pfcp_core::IeType type) {
    std::vector<pfcp_core::Ie> out;
    for (const auto& ie : ies) {
        if (ie.type == static_cast<std::uint16_t>(type)) {
            out.push_back(ie);
        }
    }
    return out;
}

static const pfcp_core::Ie* child(const std::vector<pfcp_core::Ie>& ies, pfcp_core::IeType type) {
    return pfcp_core::find_ie(ies, static_cast<std::uint16_t>(type));
}

// An "ims" PDU session through the SMF's own API, retried until the scripted UPF got an N4 session.
// Returns the smContextRef, empty when none came about.
static std::string
create_ims_session(sbi_core::http2::Client& client, const std::string& token, ScriptedUpf& upf) {
    std::string location;
    bool created = false;
    for (int attempt = 0; attempt < 60 && !created; ++attempt) {
        const auto pdu_session_id = 6;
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
                {"dnn", "ims"},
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
        create.url = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts";
        create.headers.emplace("content-type", encoded.content_type_header);
        create.headers.emplace("authorization", "Bearer " + token);
        create.body = encoded.body;
        const auto resp = client.send(create);
        created = resp.has_value() && resp->status == 201 && !upf.establishments().empty();
        if (!created) {
            std::this_thread::sleep_for(250ms);
        } else if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
            location = it->second;
        }
    }
    return location.substr(location.rfind('/') + 1);
}

TEST(SmfVoiceSdfFlow, ImsSessionCarriesTheVoicePccRuleAsAnSdfPdrAndQer) {
    boost::asio::io_context amf_ioc;
    sbi_core::http2::Server amf(amf_ioc, "127.0.0.1", 7778, test_tls());
    amf.add_route("POST",
                  "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                  [&](const sbi_core::http2::Request&) {
                      sbi_core::http2::Response resp;
                      resp.status = 200;
                      resp.headers.emplace("content-type", "application/json");
                      resp.body = json{{"cause", "N1_N2_TRANSFER_INITIATED"}}.dump();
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

    ASSERT_FALSE(create_ims_session(client, token, upf).empty())
        << "no ims PDU session got an N4 session from the scripted UPF";

    const auto request = pfcp_core::decode_ies(upf.establishments().back());
    ASSERT_TRUE(request.has_value());
    std::optional<std::vector<std::uint8_t>> default_f_teid;
    std::optional<std::vector<pfcp_core::Ie>> voice_pdr;
    for (const auto& pdr_ie : grouped(*request, pfcp_core::IeType::CreatePdr)) {
        const auto pdr = pfcp_core::decode_ies(pdr_ie.value);
        ASSERT_TRUE(pdr.has_value());
        const auto* id = child(*pdr, pfcp_core::IeType::PdrId);
        ASSERT_NE(id, nullptr);
        const auto pdr_id = pfcp_core::decode_pdr_id(id->value);
        const auto* pdi_ie = child(*pdr, pfcp_core::IeType::Pdi);
        ASSERT_NE(pdi_ie, nullptr);
        const auto pdi = pfcp_core::decode_ies(pdi_ie->value);
        ASSERT_TRUE(pdi.has_value());
        const auto* f_teid = child(*pdi, pfcp_core::IeType::FTeid);
        if (pdr_id == 1u && f_teid != nullptr) {
            default_f_teid = f_teid->value;
        }
        if (pdr_id == 10u) {
            voice_pdr = *pdi;
            ASSERT_NE(child(*pdr, pfcp_core::IeType::Precedence), nullptr);
            const auto* qer = child(*pdr, pfcp_core::IeType::QerId);
            ASSERT_NE(qer, nullptr);
            EXPECT_EQ(pfcp_core::decode_qer_id(qer->value), 10u);
            EXPECT_EQ(child(*pdr, pfcp_core::IeType::UrrId), nullptr)
                << "no CHF grant, so the voice PDR must not reference a URR";
        }
    }
    ASSERT_TRUE(voice_pdr.has_value()) << "no Create PDR 10 for the ims-voice-media PCC rule";
    ASSERT_TRUE(default_f_teid.has_value());
    EXPECT_EQ(*default_f_teid, (std::vector<std::uint8_t>{0x0D, 0x01}))
        << "the default PDR asks for the shared F-TEID by CHOOSE ID 1 (TS 29.244 8.2.3)";
    const auto* voice_f_teid = child(*voice_pdr, pfcp_core::IeType::FTeid);
    ASSERT_NE(voice_f_teid, nullptr);
    EXPECT_EQ(voice_f_teid->value, *default_f_teid);
    EXPECT_FALSE(grouped(*voice_pdr, pfcp_core::IeType::SdfFilter).empty());

    bool voice_qer = false;
    for (const auto& qer_ie : grouped(*request, pfcp_core::IeType::CreateQer)) {
        const auto qer = pfcp_core::decode_ies(qer_ie.value);
        ASSERT_TRUE(qer.has_value());
        const auto* id = child(*qer, pfcp_core::IeType::QerId);
        if (id != nullptr && pfcp_core::decode_qer_id(id->value) == 10u) {
            voice_qer = true;
            // No CHF in this test, so rating group 2 has no units: online charging fails closed.
            const auto* gate_ie = child(*qer, pfcp_core::IeType::GateStatus);
            ASSERT_NE(gate_ie, nullptr);
            const auto gate = pfcp_core::decode_gate_status(gate_ie->value);
            ASSERT_TRUE(gate.has_value());
            EXPECT_TRUE(gate->ul_closed);
            EXPECT_TRUE(gate->dl_closed);
        }
    }
    EXPECT_TRUE(voice_qer) << "no Create QER 10 for the voice flow";
}

namespace {

std::vector<std::uint8_t> hex(const std::string& text) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(text.substr(i, 2), nullptr, 16)));
    }
    return out;
}

// What the SMF sent to a scripted SBI peer, in order.
template <typename T> class Received {
public:
    void add(T value) {
        std::lock_guard lock(mutex_);
        values_.push_back(std::move(value));
    }
    std::vector<T> all() {
        std::lock_guard lock(mutex_);
        return values_;
    }

private:
    std::mutex mutex_;
    std::vector<T> values_;
};

struct N1N2Transfer {
    std::vector<std::uint8_t> n1;
    std::vector<std::uint8_t> n2;
};

std::size_t removals(const std::vector<std::uint8_t>& message, pfcp_core::IeType type) {
    const auto ies = pfcp_core::decode_ies(message);
    return ies.has_value() ? grouped(*ies, type).size() : 0;
}

// Octets reported on rating group 2 in a ChargingDataRequest.
std::optional<std::int64_t> voice_octets(const json& request) {
    std::optional<std::int64_t> octets;
    for (const auto& usage : request.value("multipleUnitUsage", json::array())) {
        if (usage.at("ratingGroup") == 2) {
            for (const auto& used : usage.value("usedUnitContainer", json::array())) {
                octets = octets.value_or(0) + used.value("totalVolume", std::int64_t{0});
            }
        }
    }
    return octets;
}

// ADR-0806: seconds reported on rating group 2 (UsedUnitContainer.time).
std::optional<std::int64_t> voice_seconds(const json& request) {
    std::optional<std::int64_t> seconds;
    for (const auto& usage : request.value("multipleUnitUsage", json::array())) {
        if (usage.at("ratingGroup") == 2) {
            for (const auto& used : usage.value("usedUnitContainer", json::array())) {
                if (used.contains("time")) {
                    seconds = seconds.value_or(0) + used.at("time").get<std::int64_t>();
                }
            }
        }
    }
    return seconds;
}

} // namespace

// The call's QoS flow ends with its PCC rule: off the UPF, off the UE and the AN, and its last
// usage to the CHF, at once and again in the session's Release, which is what the CHF settles.
TEST(SmfVoiceSdfFlow, ARemovedPccRuleTakesItsFlowOffTheUpfTheUeAndTheAnAndIsCharged) {
    boost::asio::io_context amf_ioc;
    sbi_core::http2::Server amf(amf_ioc, "127.0.0.1", 7778, test_tls());
    Received<N1N2Transfer> transfers;
    std::atomic<bool> ue_reachable{false};
    amf.add_route(
        "POST",
        "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
        [&](const sbi_core::http2::Request& req) {
            const auto parts =
                sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
            if (parts.has_value()) {
                transfers.add(
                    {part_bytes(*parts, "n1Message").value_or(std::vector<std::uint8_t>{}),
                     part_bytes(*parts, "n2SmInfo").value_or(std::vector<std::uint8_t>{})});
            }
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body = json{{"cause",
                              ue_reachable ? "N1_N2_TRANSFER_INITIATED" : "N1_MSG_NOT_TRANSFERRED"}}
                            .dump();
            return resp;
        });
    amf.start();
    IoContextThread amf_thread(amf_ioc);

    // Grants 1 MB on the session's rating group and on the voice one.
    boost::asio::io_context chf_ioc;
    sbi_core::http2::Server chf(chf_ioc, "127.0.0.1", 7784, test_tls());
    Received<json> updates;
    Received<json> releases;
    const auto grants = [] {
        json info = json::array();
        for (const int rating_group : {1, 2}) {
            info.push_back({{"ratingGroup", rating_group},
                            {"resultCode", "SUCCESS"},
                            {"grantedUnit", {{"totalVolume", 1'000'000}}}});
        }
        return json{{"invocationTimeStamp", "2026-12-20T00:00:00Z"},
                    {"invocationSequenceNumber", 1},
                    {"multipleUnitInformation", info}}
            .dump();
    };
    const std::string charging_data = "/nchf-convergedcharging/v3/chargingdata";
    chf.add_route("POST", charging_data, [&](const sbi_core::http2::Request&) {
        sbi_core::http2::Response resp;
        resp.status = 201;
        resp.headers.emplace("content-type", "application/json");
        resp.headers.emplace("location", "https://127.0.0.1:7784" + charging_data + "/voice-1");
        resp.body = grants();
        return resp;
    });
    chf.add_route(
        "POST", charging_data + "/{ref}/update", [&](const sbi_core::http2::Request& req) {
            updates.add(json::parse(req.body));
            sbi_core::http2::Response resp;
            resp.status = 200;
            resp.headers.emplace("content-type", "application/json");
            resp.body = grants();
            return resp;
        });
    chf.add_route(
        "POST", charging_data + "/{ref}/release", [&](const sbi_core::http2::Request& req) {
            releases.add(json::parse(req.body));
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
    chf.start();
    IoContextThread chf_thread(chf_ioc);

    ScriptedUpf upf;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    std::this_thread::sleep_for(200ms);
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f1", "AMF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000063f0", "CHF");
    nf_test::SpawnedProcess pcf(PCF_PATH);
    ASSERT_GT(pcf.pid(), 0) << "failed to fork pcf";
    const nf_test::WithCharging charging;
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0) << "failed to fork smf";
    ASSERT_TRUE(nf_test::wait_tcp_listening(7783));
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));

    sbi_core::http2::Client client(test_tls());
    const std::string token = fetch_smf_token();
    ASSERT_FALSE(token.empty());
    const auto ref = create_ims_session(client, token, upf);
    ASSERT_FALSE(ref.empty()) << "no ims PDU session got an N4 session from the scripted UPF";
    const auto context = "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/" + ref;
    ASSERT_EQ(removals(upf.establishments().back(), pfcp_core::IeType::CreateUrr), 2U)
        << "the CHF granted both rating groups, so the voice flow has its own URR";

    const auto notify = [&](const json& decision) {
        sbi_core::http2::ClientRequest request;
        request.method = "POST";
        request.url = context + "/pcf-notify/update";
        request.headers.emplace("content-type", "application/json");
        request.body = json{
            {"resourceUri",
             "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/"
             "sm-policies/1"},
            {"smPolicyDecision",
             decision}}.dump();
        const auto resp = client.send(request);
        return resp.has_value() ? resp->status : 0;
    };
    const json removed{{"pccRules", {{"ims-voice-media", nullptr}}}};

    // The flow ends while the AMF cannot reach the UE.
    const auto before = upf.modifications().size();
    const auto told = transfers.all().size(); // the Establishment Accepts
    ASSERT_EQ(notify(removed), 204);
    const auto modifications = upf.modifications();
    ASSERT_EQ(modifications.size(), before + 1);
    EXPECT_EQ(removals(modifications.back(), pfcp_core::IeType::RemovePdr), 1U)
        << "the uplink SDF PDR; the downlink one is only made with the first downlink FAR";
    EXPECT_EQ(removals(modifications.back(), pfcp_core::IeType::RemoveQer), 1U);
    EXPECT_EQ(removals(modifications.back(), pfcp_core::IeType::RemoveUrr), 1U);
    ASSERT_TRUE(eventually([&] { return !updates.all().empty(); }));
    const auto update = updates.all().front();
    EXPECT_EQ(voice_octets(update), std::optional<std::int64_t>(kEndedFlowOctets)) << update;
    EXPECT_EQ(voice_seconds(update), std::optional<std::int64_t>(kEndedFlowSeconds))
        << "a per-minute call is charged up to its end (ADR-0806)";
    EXPECT_EQ(update.at("multipleUnitUsage")[0].at("usedUnitContainer")[0].at("triggers")[0],
              (json{{"triggerType", "FINAL"}, {"triggerCategory", "IMMEDIATE_REPORT"}}));
    ASSERT_EQ(transfers.all().size(), told + 1);

    // The next notification carries the release the UE and the AN missed (TS 23.502 4.3.3.2 1d),
    // and nothing is removed from the UPF or charged a second time.
    ue_reachable = true;
    ASSERT_EQ(notify(removed), 204);
    EXPECT_EQ(upf.modifications().size(), before + 1);
    ASSERT_EQ(transfers.all().size(), told + 2);
    const auto sent = transfers.all().back();
    EXPECT_EQ(sent.n1, hex("2e0600cb7a000402000140790003014000"))
        << "rule 2 and QFI 1 (5QI 1) deleted";
    EXPECT_EQ(sent.n2, hex("00000100890003000280")) << "QFI 1 released, NAS normal release";
    ASSERT_EQ(notify(removed), 204);
    EXPECT_EQ(transfers.all().size(), told + 2) << "once told, nothing is left to send";
    EXPECT_EQ(updates.all().size(), 1U);

    // The PDU session ends: its Release has the ended call's octets too.
    // The first tries, before the UPF was there, were released when the next one came (ADR-0962).
    const auto earlier = releases.all().size();
    sbi_core::http2::ClientRequest release;
    release.method = "POST";
    release.url = context + "/release";
    release.headers.emplace("content-type", "application/json");
    release.headers.emplace("authorization", "Bearer " + token);
    release.body = "{}";
    const auto released = client.send(release);
    ASSERT_TRUE(released.has_value());
    EXPECT_EQ(released->status, 204);
    ASSERT_TRUE(eventually([&] { return releases.all().size() == earlier + 1; }));
    EXPECT_EQ(voice_octets(releases.all().back()), std::optional<std::int64_t>(kEndedFlowOctets))
        << releases.all().back();
    EXPECT_EQ(voice_seconds(releases.all().back()), std::optional<std::int64_t>(kEndedFlowSeconds))
        << releases.all().back();
}

// ADR-0953: the CHF's first grant takes a policy counter over a step, so the PCF's new decision (TS
// 29.512 4.2.3.2) comes while the SMF still sets the session up. Its rate applies from the first
// packet on, and its PCC rules as soon as the session is there.
TEST(SmfVoiceSdfFlow, ADecisionThatComesDuringTheSetUpIsApplied) {
    boost::asio::io_context amf_ioc;
    sbi_core::http2::Server amf(amf_ioc, "127.0.0.1", 7778, test_tls());
    amf.add_route("POST",
                  "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                  [&](const sbi_core::http2::Request&) {
                      sbi_core::http2::Response resp;
                      resp.status = 200;
                      resp.headers.emplace("content-type", "application/json");
                      resp.body = json{{"cause", "N1_N2_TRANSFER_INITIATED"}}.dump();
                      return resp;
                  });
    amf.start();
    IoContextThread amf_thread(amf_ioc);

    const auto rate = [](const char* both) {
        return json{
            {"r1",
             {{"sessRuleId", "r1"}, {"authSessAmbr", {{"uplink", both}, {"downlink", both}}}}}};
    };
    boost::asio::io_context pcf_ioc;
    sbi_core::http2::Server pcf(pcf_ioc, "127.0.0.1", 7783, test_tls());
    Received<std::string> notification_uris;
    const std::string policies = "/npcf-smpolicycontrol/v1/sm-policies";
    pcf.add_route("POST", policies, [&](const sbi_core::http2::Request& req) {
        notification_uris.add(json::parse(req.body).at("notificationUri").get<std::string>());
        json decision =
            json::parse(std::ifstream(CONFIG_DIR "/pcf.json")).at("dnn_policy_decisions").at(0);
        decision = decision.at("smPolicyDecision");
        decision["sessRules"] = rate("10 Mbps");
        sbi_core::http2::Response resp;
        resp.status = 201;
        resp.headers.emplace("content-type", "application/json");
        resp.headers.emplace("location", "https://127.0.0.1:7783" + policies + "/p1");
        resp.body = decision.dump();
        return resp;
    });
    pcf.start();
    IoContextThread pcf_thread(pcf_ioc);

    sbi_core::http2::Client client(test_tls());
    const auto notify = [&](const json& decision) {
        sbi_core::http2::ClientRequest request;
        request.method = "POST";
        request.url = notification_uris.all().back() + "/update";
        request.headers.emplace("content-type", "application/json");
        request.body = json{
            {"resourceUri", "https://127.0.0.1:7783" + policies + "/p1"},
            {"smPolicyDecision",
             decision}}.dump();
        const auto resp = client.send(request);
        return resp.has_value() ? resp->status : 0;
    };

    boost::asio::io_context chf_ioc;
    sbi_core::http2::Server chf(chf_ioc, "127.0.0.1", 7784, test_tls());
    Received<int> answers;
    const std::string charging_data = "/nchf-convergedcharging/v3/chargingdata";
    chf.add_route("POST", charging_data, [&](const sbi_core::http2::Request&) {
        answers.add(
            notify({{"sessRules", rate("1 Mbps")}, {"pccRules", {{"ims-voice-media", nullptr}}}}));
        json info = json::array();
        for (const int rating_group : {1, 2}) {
            info.push_back({{"ratingGroup", rating_group},
                            {"resultCode", "SUCCESS"},
                            {"grantedUnit", {{"totalVolume", 1'000'000}}}});
        }
        sbi_core::http2::Response resp;
        resp.status = 201;
        resp.headers.emplace("content-type", "application/json");
        resp.headers.emplace("location", "https://127.0.0.1:7784" + charging_data + "/early-1");
        resp.body = json{
            {"invocationTimeStamp", "2026-12-28T00:00:00Z"},
            {"invocationSequenceNumber", 1},
            {"multipleUnitInformation",
             info}}.dump();
        return resp;
    });
    chf.start();
    IoContextThread chf_thread(chf_ioc);

    ScriptedUpf upf;
    nf_test::SpawnedProcess nrf(NRF_PATH);
    ASSERT_GT(nrf.pid(), 0) << "failed to fork nrf";
    std::this_thread::sleep_for(200ms);
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000064f1", "AMF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000066f0", "UPF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000063f0", "CHF");
    nf_test::register_test_nf("00000000-0000-4000-8000-0000000062f0", "PCF");
    const nf_test::WithCharging charging;
    nf_test::SpawnedProcess smf(SMF_PATH);
    ASSERT_GT(smf.pid(), 0) << "failed to fork smf";
    ASSERT_TRUE(nf_test::wait_tcp_listening(7779));

    const std::string token = fetch_smf_token();
    ASSERT_FALSE(token.empty());
    ASSERT_FALSE(create_ims_session(client, token, upf).empty())
        << "no ims PDU session got an N4 session from the scripted UPF";
    ASSERT_FALSE(answers.all().empty());
    EXPECT_EQ(answers.all().back(), 204);

    // The UL and DL rate of the session's QER 1 in the last message that has it.
    const auto session_rate = [](const std::vector<std::vector<std::uint8_t>>& messages,
                                 pfcp_core::IeType type) {
        std::optional<std::pair<std::uint64_t, std::uint64_t>> found;
        for (const auto& message : messages) {
            for (const auto& ie : grouped(
                     pfcp_core::decode_ies(message).value_or(std::vector<pfcp_core::Ie>{}), type)) {
                const auto qer =
                    pfcp_core::decode_ies(ie.value).value_or(std::vector<pfcp_core::Ie>{});
                const auto* id = child(qer, pfcp_core::IeType::QerId);
                const auto* mbr = child(qer, pfcp_core::IeType::Mbr);
                if (id != nullptr && mbr != nullptr && pfcp_core::decode_qer_id(id->value) == 1U) {
                    const auto rates = pfcp_core::decode_mbr(mbr->value);
                    found = {rates->ul_kbps, rates->dl_kbps};
                }
            }
        }
        return found;
    };
    using Rates = std::pair<std::uint64_t, std::uint64_t>;
    EXPECT_EQ(session_rate({upf.establishments().back()}, pfcp_core::IeType::CreateQer),
              std::optional(Rates(1000, 1000)))
        << "the rate of the decision that came during the set-up";
    EXPECT_TRUE(eventually([&] {
        const auto all = upf.modifications();
        return std::ranges::any_of(
            all, [](const auto& m) { return removals(m, pfcp_core::IeType::RemovePdr) == 1U; });
    })) << "the voice rule that the decision removes";

    // Later ones are applied at once.
    ASSERT_EQ(notify({{"sessRules", rate("3 Mbps")}}), 204);
    EXPECT_EQ(session_rate(upf.modifications(), pfcp_core::IeType::UpdateQer),
              std::optional(Rates(3000, 3000)));
}
