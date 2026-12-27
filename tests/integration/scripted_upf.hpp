#pragma once

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <optional>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <utility>
#include <vector>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

namespace nf_test {

inline constexpr std::uint32_t kUlTeid = 0x00001234;
inline constexpr std::uint64_t kUpSeid = 0x5500000000000001ULL;
// ADR-0922: the PDR for packets from an anchor UPF, and the TEID that this UPF gives it.
inline constexpr std::uint16_t kFromAnchorPdr = 3;
inline constexpr std::uint32_t kFromAnchorTeid = 0x00005678;
// ADR-0882: the PDR of indirect forwarding and the TEID this UPF gives it.
inline constexpr std::uint16_t kForwardingPdr = 6;
inline constexpr std::uint32_t kForwardingTeid = 0x0000A6A6;

// A scripted N4 peer: answers Association Setup, Session Establishment (UP F-SEID, one Created
// PDR with an allocated F-TEID) and Session Modification (accepted, IEs recorded), and can send a
// Session Report Request.
class ScriptedUpf {
public:
    // `smf`: where this UPF sends its own requests, the SMF's PFCP address and port. The TEIDs of a
    // UPF on another port than 8805 are higher by the difference.
    explicit ScriptedUpf(
        boost::asio::ip::udp::endpoint smf = {boost::asio::ip::address_v4::loopback(),
                                              pfcp_core::kSmfCpFunctionPfcpPort},
        std::uint16_t port = 8805)
        : smf_(std::move(smf)),
          socket_(ioc_,
                  boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port)),
          teid_offset_(port - 8805U) {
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

    // From here on it answers nothing, as a UPF that lost its power.
    void fall_silent() { silent_ = true; }
    // From here on its Recovery Time Stamp says that it started again.
    void start_again() { started_at_ += 60; }

    std::optional<std::uint64_t> cp_seid() {
        std::lock_guard lock(mutex_);
        return cp_seid_;
    }
    std::optional<pfcp_core::FSeid> cp_f_seid() {
        std::lock_guard lock(mutex_);
        return cp_f_seid_;
    }
    // The Node ID of the last Association Setup Request.
    std::optional<std::array<std::uint8_t, 4>> association_node_id() {
        std::lock_guard lock(mutex_);
        return association_node_id_;
    }
    // The Usage Reports in its answer to a Session Deletion Request, by URR ID.
    void final_usage(std::vector<std::pair<std::uint32_t, std::uint64_t>> octets) {
        std::lock_guard lock(mutex_);
        final_usage_ = std::move(octets);
    }
    // The Usage Reports in its answer to a Session Modification Request with a Remove URR.
    void usage_on_removal(std::vector<std::pair<std::uint32_t, std::uint64_t>> octets) {
        std::lock_guard lock(mutex_);
        usage_on_removal_ = std::move(octets);
    }
    std::size_t deletions() {
        std::lock_guard lock(mutex_);
        return deletions_;
    }
    // The IEs of the last Session Establishment Request.
    // How many Session Establishment Requests came.
    std::size_t establishments() {
        const std::scoped_lock lock(mutex_);
        return establishments_;
    }
    std::vector<std::uint8_t> establishment() {
        std::lock_guard lock(mutex_);
        return establishment_;
    }
    std::vector<std::vector<std::uint8_t>> modifications() {
        std::lock_guard lock(mutex_);
        return modifications_;
    }
    std::size_t report_responses() {
        std::lock_guard lock(mutex_);
        return report_responses_;
    }
    // The SEID in the header of the last Session Report Response.
    std::uint64_t last_report_response_seid() {
        std::lock_guard lock(mutex_);
        return last_report_seid_;
    }
    // The Recovery Time Stamps of the SMF's Association Setup Request and of its answer to this
    // UPF's Heartbeat Request.
    std::optional<std::time_t> association_recovery() {
        std::lock_guard lock(mutex_);
        return association_recovery_;
    }
    std::optional<std::time_t> heartbeat_recovery() {
        std::lock_guard lock(mutex_);
        return heartbeat_recovery_;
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
        send_report(cp_seid, ies);
    }

    // A PFCP Session Report Request with one Usage Report, as nfs/upf sends it.
    void send_usage_report(std::uint64_t cp_seid,
                           std::uint32_t urr_id,
                           std::uint32_t ur_seqn,
                           std::uint64_t total_octets) {
        std::vector<std::uint8_t> report;
        pfcp_core::encode_ie(report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrrId),
                             pfcp_core::encode_urr_id(urr_id));
        pfcp_core::encode_ie(report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UrSeqn),
                             pfcp_core::encode_ur_seqn(ur_seqn));
        pfcp_core::encode_ie(report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::UsageReportTrigger),
                             pfcp_core::encode_usage_report_trigger_volth());
        pfcp_core::encode_ie(report,
                             static_cast<std::uint16_t>(pfcp_core::IeType::VolumeMeasurement),
                             pfcp_core::encode_volume_measurement(total_octets, total_octets, 0));
        std::vector<std::uint8_t> ies;
        pfcp_core::encode_ie(ies,
                             static_cast<std::uint16_t>(pfcp_core::IeType::ReportType),
                             pfcp_core::encode_report_type_usage_report());
        pfcp_core::encode_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::UsageReport), report);
        send_report(cp_seid, ies);
    }

    // Whether a message has an IE of this type, for example a Create QER.
    static bool creates(const std::vector<std::uint8_t>& ie_bytes, pfcp_core::IeType type) {
        const auto ies = pfcp_core::decode_ies(ie_bytes);
        return ies.has_value() &&
               pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(type)) != nullptr;
    }

private:
    void send_report(std::uint64_t cp_seid, const std::vector<std::uint8_t>& ies) {
        pfcp_core::Header header;
        header.has_seid = true;
        header.seid = cp_seid;
        header.message_type = pfcp_core::MessageType::SessionReportRequest;
        header.sequence_number = next_sequence_++;
        auto pdu = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        pdu.insert(pdu.end(), ies.begin(), ies.end());
        socket_.send_to(boost::asio::buffer(pdu), smf_);
    }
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

    static void add_usage(std::vector<std::uint8_t>& ies,
                          pfcp_core::IeType as,
                          const std::vector<std::pair<std::uint32_t, std::uint64_t>>& usage) {
        for (const auto& [urr_id, octets] : usage) {
            std::vector<std::uint8_t> report;
            const auto put = [&report](pfcp_core::IeType type, const auto& value) {
                pfcp_core::encode_ie(report, static_cast<std::uint16_t>(type), value);
            };
            put(pfcp_core::IeType::UrrId, pfcp_core::encode_urr_id(urr_id));
            put(pfcp_core::IeType::UrSeqn, pfcp_core::encode_ur_seqn(9));
            put(pfcp_core::IeType::VolumeMeasurement,
                pfcp_core::encode_volume_measurement(octets, octets, 0));
            pfcp_core::encode_ie(ies, static_cast<std::uint16_t>(as), report);
        }
    }

    // ADR-0882: the SMF asks for the tunnel of indirect forwarding.
    static bool creates_pdr(const std::vector<std::uint8_t>& ie_bytes, std::uint16_t pdr_id) {
        const auto ies = pfcp_core::decode_ies(ie_bytes);
        for (const auto& ie : ies.value_or(std::vector<pfcp_core::Ie>{})) {
            if (ie.type != static_cast<std::uint16_t>(pfcp_core::IeType::CreatePdr)) {
                continue;
            }
            const auto inner = pfcp_core::decode_ies(ie.value);
            const auto* id = inner.has_value()
                                 ? pfcp_core::find_ie(
                                       *inner, static_cast<std::uint16_t>(pfcp_core::IeType::PdrId))
                                 : nullptr;
            if (id != nullptr && id->value == pfcp_core::encode_pdr_id(pdr_id)) {
                return true;
            }
        }
        return false;
    }

    static std::optional<std::time_t> recovery_in(const std::vector<pfcp_core::Ie>& ies) {
        const auto* ie = pfcp_core::find_ie(
            ies, static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp));
        return ie != nullptr ? pfcp_core::decode_recovery_time_stamp(ie->value) : std::nullopt;
    }

    void loop() {
        std::vector<std::uint8_t> buffer(65535);
        while (!stop_) {
            boost::asio::ip::udp::endpoint sender;
            boost::system::error_code ec;
            const auto n = socket_.receive_from(boost::asio::buffer(buffer), sender, 0, ec);
            if (ec || n == 0 || silent_) {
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
                case pfcp_core::MessageType::HeartbeatRequest: {
                    std::vector<std::uint8_t> ies;
                    pfcp_core::encode_ie(
                        ies,
                        static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                        pfcp_core::encode_recovery_time_stamp(started_at_));
                    reply(sender, *header, pfcp_core::MessageType::HeartbeatResponse, ies, 0);
                    break;
                }
                case pfcp_core::MessageType::AssociationSetupRequest: {
                    if (const auto ies_in = pfcp_core::decode_ies(ie_bytes); ies_in.has_value()) {
                        if (const auto* node = pfcp_core::find_ie(
                                *ies_in, static_cast<std::uint16_t>(pfcp_core::IeType::NodeId));
                            node != nullptr) {
                            std::lock_guard lock(mutex_);
                            association_node_id_ = pfcp_core::decode_node_id_ipv4(node->value);
                        }
                        std::lock_guard lock(mutex_);
                        association_recovery_ = recovery_in(*ies_in);
                    }
                    // A UPF may send its own Heartbeat Request at any time, here with the number
                    // of the SMF's request, as Open5GS's does.
                    std::vector<std::uint8_t> heartbeat;
                    pfcp_core::encode_ie(
                        heartbeat,
                        static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                        pfcp_core::encode_recovery_time_stamp(started_at_));
                    reply(sender, *header, pfcp_core::MessageType::HeartbeatRequest, heartbeat, 0);
                    auto ies = accepted;
                    pfcp_core::encode_ie(ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::NodeId),
                                         pfcp_core::encode_node_id_ipv4({127, 0, 0, 1}));
                    pfcp_core::encode_ie(
                        ies,
                        static_cast<std::uint16_t>(pfcp_core::IeType::RecoveryTimeStamp),
                        pfcp_core::encode_recovery_time_stamp(started_at_));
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
                        cp_f_seid_ = cp_f_seid;
                        establishment_ = ie_bytes;
                        ++establishments_;
                    }
                    auto ies = accepted;
                    pfcp_core::encode_ie(ies,
                                         static_cast<std::uint16_t>(pfcp_core::IeType::FSeid),
                                         pfcp_core::encode_f_seid_ipv4({kUpSeid, {127, 0, 0, 1}}));
                    std::vector<std::pair<std::uint16_t, std::uint32_t>> created{{1, kUlTeid}};
                    if (creates_pdr(ie_bytes, kFromAnchorPdr)) {
                        created.emplace_back(kFromAnchorPdr, kFromAnchorTeid);
                    }
                    for (const auto& [pdr_id, teid] : created) {
                        std::vector<std::uint8_t> created_pdr;
                        pfcp_core::encode_ie(created_pdr,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                             pfcp_core::encode_pdr_id(pdr_id));
                        pfcp_core::encode_ie(created_pdr,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                                             pfcp_core::encode_f_teid_allocated_ipv4(
                                                 teid + teid_offset_, {127, 0, 0, 1}));
                        pfcp_core::encode_ie(
                            ies,
                            static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr),
                            created_pdr);
                    }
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
                    if (creates_pdr(ie_bytes, kForwardingPdr)) {
                        auto ies = accepted;
                        std::vector<std::uint8_t> created;
                        pfcp_core::encode_ie(created,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::PdrId),
                                             pfcp_core::encode_pdr_id(kForwardingPdr));
                        pfcp_core::encode_ie(created,
                                             static_cast<std::uint16_t>(pfcp_core::IeType::FTeid),
                                             pfcp_core::encode_f_teid_allocated_ipv4(
                                                 kForwardingTeid, {127, 0, 0, 1}));
                        pfcp_core::encode_ie(
                            ies,
                            static_cast<std::uint16_t>(pfcp_core::IeType::CreatedPdr),
                            created);
                        reply(sender,
                              *header,
                              pfcp_core::MessageType::SessionModificationResponse,
                              ies,
                              cp_seid);
                        break;
                    }
                    auto ies = accepted;
                    if (creates(ie_bytes, pfcp_core::IeType::RemoveUrr)) {
                        const std::lock_guard lock(mutex_);
                        add_usage(ies,
                                  pfcp_core::IeType::UsageReportSessionModification,
                                  usage_on_removal_);
                    }
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionModificationResponse,
                          ies,
                          cp_seid);
                    break;
                }
                case pfcp_core::MessageType::SessionDeletionRequest: {
                    std::uint64_t cp_seid = 0;
                    auto ies = accepted;
                    {
                        std::lock_guard lock(mutex_);
                        ++deletions_;
                        cp_seid = cp_seid_.value_or(0);
                        add_usage(ies, pfcp_core::IeType::UsageReportSessionDeletion, final_usage_);
                    }
                    reply(sender,
                          *header,
                          pfcp_core::MessageType::SessionDeletionResponse,
                          ies,
                          cp_seid);
                    break;
                }
                case pfcp_core::MessageType::HeartbeatResponse: {
                    if (const auto ies_in = pfcp_core::decode_ies(ie_bytes); ies_in.has_value()) {
                        std::lock_guard lock(mutex_);
                        heartbeat_recovery_ = recovery_in(*ies_in);
                    }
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
                    last_report_seid_ = header->seid;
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
    std::atomic<std::time_t> started_at_ = std::time(nullptr);
    std::atomic<bool> silent_ = false;
    boost::asio::ip::udp::endpoint smf_;
    boost::asio::ip::udp::socket socket_;
    const std::uint32_t teid_offset_ = 0;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint32_t> next_sequence_{1};
    std::mutex mutex_;
    std::optional<std::uint64_t> cp_seid_;
    std::optional<pfcp_core::FSeid> cp_f_seid_;
    std::optional<std::array<std::uint8_t, 4>> association_node_id_;
    std::size_t deletions_ = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> final_usage_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> usage_on_removal_;
    std::vector<std::uint8_t> establishment_;
    std::size_t establishments_ = 0;
    std::vector<std::vector<std::uint8_t>> modifications_;
    std::size_t report_responses_ = 0;
    std::uint64_t last_report_seid_ = 0;
    std::optional<std::time_t> association_recovery_;
    std::optional<std::time_t> heartbeat_recovery_;
    std::optional<pfcp_core::Cause> last_report_cause_;
};

} // namespace nf_test
