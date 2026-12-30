// ADR-0863 (TS 23.502 4.2.6 and 4.2.3.3, UPF part): the real upf process with its real TUN device,
// eBPF program and N3 sockets. This test is the SMF (with the SMF's own message builders), two gNBs
// and the data network, and checks what an idle phone gets: the first packet is reported once,
// every packet arrives once and in order at the gNB the phone came back on, and is counted once.
//
// Needs CAP_NET_ADMIN, CAP_SYS_ADMIN, CAP_BPF and /dev/net/tun; skipped without them.
// scripts/test/upf-datapath-in-container.sh runs it in a container that has them.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/capability.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "dl_data_paging.hpp"
#include "downlink_rule.hpp"
#include "handover.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/gtpu.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"
#include "relay_rules.hpp"
#include "spawn_guard.hpp"
#include "uplink_classifier.hpp"
#include "vn_groups.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Bytes = std::vector<std::uint8_t>;
using Ipv4 = std::array<std::uint8_t, 4>;
using pfcp_core::IeType;

constexpr Ipv4 kUe{10, 45, 0, 2};
constexpr Ipv4 kFirstGnb{127, 0, 0, 3};
constexpr Ipv4 kSecondGnb{127, 0, 0, 4};
constexpr Ipv4 kUpf{127, 0, 0, 2};
constexpr std::uint64_t kCpSeid = 0x4711;

sockaddr_in address(const Ipv4& ip, std::uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl((std::uint32_t{ip[0]} << 24) | (std::uint32_t{ip[1]} << 16) |
                              (std::uint32_t{ip[2]} << 8) | ip[3]);
    return a;
}

class Udp {
public:
    Udp() : fd_(socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {}
    Udp(const Ipv4& ip, std::uint16_t port) : Udp() {
        const auto a = address(ip, port);
        EXPECT_EQ(bind(fd_, reinterpret_cast<const sockaddr*>(&a), sizeof(a)), 0);
    }
    ~Udp() { close(fd_); }
    Udp(const Udp&) = delete;
    Udp& operator=(const Udp&) = delete;

    void send(const Ipv4& ip, std::uint16_t port, const Bytes& data) const {
        const auto a = address(ip, port);
        EXPECT_EQ(
            sendto(
                fd_, data.data(), data.size(), 0, reinterpret_cast<const sockaddr*>(&a), sizeof(a)),
            static_cast<ssize_t>(data.size()));
    }
    std::optional<Bytes> receive(std::chrono::milliseconds wait) const {
        timeval t{.tv_sec = wait.count() / 1000, .tv_usec = (wait.count() % 1000) * 1000};
        setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t));
        Bytes buf(4096);
        sockaddr_in from{};
        socklen_t length = sizeof(from);
        const auto n =
            recvfrom(fd_, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr*>(&from), &length);
        if (n <= 0) {
            return std::nullopt;
        }
        last_port_ = ntohs(from.sin_port);
        buf.resize(static_cast<std::size_t>(n));
        return buf;
    }
    // Where the message that was received last came from.
    std::uint16_t last_port() const { return last_port_; }

private:
    int fd_;
    mutable std::uint16_t last_port_ = 0;
};

bool has_datapath_privileges() {
    const cap_t caps = cap_get_proc();
    bool all = access("/dev/net/tun", R_OK | W_OK) == 0;
    for (const cap_value_t cap : {CAP_NET_ADMIN, CAP_SYS_ADMIN, CAP_BPF}) {
        cap_flag_value_t value = CAP_CLEAR;
        cap_get_flag(caps, cap, CAP_EFFECTIVE, &value);
        all = all && value == CAP_SET;
    }
    cap_free(caps);
    return all;
}

void add(Bytes& out, IeType type, const Bytes& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

class UpfIdleDatapath : public ::testing::Test {
protected:
    void SetUp() override {
        if (!has_datapath_privileges()) {
            GTEST_SKIP() << "no CAP_NET_ADMIN, CAP_SYS_ADMIN, CAP_BPF or /dev/net/tun";
        }
        std::ifstream in(UPF_CONFIG_TEMPLATE);
        auto cfg = nlohmann::json::parse(in);
        cfg["advertised_ipv4"] = "127.0.0.2";
        cfg["oauth2_required"] = false; // no NRF here
        cfg["dl_buffering"] = {{"max_age_seconds", 3}, {"report_again_seconds", 2}};
        const std::string path = std::string(::testing::TempDir()) + "upf_idle.json";
        std::ofstream(path) << cfg.dump(2);
        ::setenv("UPF_CONFIG_FILE", path.c_str(), 1);
        upf.emplace(UPF_PATH);
        ::unsetenv("UPF_CONFIG_FILE");
        ASSERT_TRUE(nf_test::wait_until_ready(
            [this] {
                Bytes ies;
                add(ies, IeType::RecoveryTimeStamp, pfcp_core::encode_recovery_time_stamp(1));
                return request(pfcp_core::MessageType::HeartbeatRequest, std::nullopt, ies, 200ms)
                    .has_value();
            },
            20s));
        establish();
    }

    // Sends one PFCP request and returns the IEs of its answer. Reports that arrive are kept.
    std::optional<std::vector<pfcp_core::Ie>> request(pfcp_core::MessageType type,
                                                      std::optional<std::uint64_t> seid,
                                                      const Bytes& ies,
                                                      std::chrono::milliseconds wait = 3000ms) {
        pfcp_core::Header header;
        header.message_type = type;
        header.has_seid = seid.has_value();
        header.seid = seid.value_or(0);
        header.sequence_number = ++sequence;
        auto bytes = pfcp_core::encode_header(header, static_cast<std::uint16_t>(ies.size()));
        bytes.insert(bytes.end(), ies.begin(), ies.end());
        n4.send({127, 0, 0, 1}, 8805, bytes);
        const auto until = std::chrono::steady_clock::now() + wait;
        while (std::chrono::steady_clock::now() < until) {
            if (const auto answer = take(50ms); answer.has_value()) {
                return answer;
            }
        }
        return std::nullopt;
    }
    // One PFCP message: a Session Report Request goes to `reports`, anything else is returned.
    std::optional<std::vector<pfcp_core::Ie>> take(std::chrono::milliseconds wait) {
        const auto msg = n4.receive(wait);
        if (!msg.has_value()) {
            return std::nullopt;
        }
        std::size_t offset = 0;
        std::uint16_t length = 0;
        const auto header = pfcp_core::decode_header(*msg, offset, length);
        const Bytes ies(msg->begin() + static_cast<std::ptrdiff_t>(offset), msg->end());
        if (header.has_value() &&
            header->message_type == pfcp_core::MessageType::SessionReportRequest) {
            EXPECT_EQ(header->seid, kCpSeid);
            const auto pdrs = smf::dl_paging::downlink_data_report_pdr_ids(ies);
            EXPECT_TRUE(pdrs.has_value()) << "not a Downlink Data Report";
            reports.push_back(pdrs.value_or(std::vector<std::uint16_t>{}));
            // Answered as the SMF does: the UPF repeats a report without an answer (ADR-0873).
            pfcp_core::Header response;
            response.message_type = pfcp_core::MessageType::SessionReportResponse;
            response.has_seid = true;
            response.seid = up_seid;
            response.sequence_number = header->sequence_number;
            Bytes cause;
            add(cause, IeType::Cause, pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted));
            auto bytes =
                pfcp_core::encode_header(response, static_cast<std::uint16_t>(cause.size()));
            bytes.insert(bytes.end(), cause.begin(), cause.end());
            n4.send({127, 0, 0, 1}, n4.last_port(), bytes);
            return std::nullopt;
        }
        const auto decoded = pfcp_core::decode_ies(ies);
        return decoded.has_value() ? std::make_optional(*decoded) : std::nullopt;
    }
    std::size_t reports_after(std::chrono::milliseconds wait) {
        const auto until = std::chrono::steady_clock::now() + wait;
        while (std::chrono::steady_clock::now() < until) {
            take(50ms);
        }
        return reports.size();
    }

    static bool accepted(const std::optional<std::vector<pfcp_core::Ie>>& ies) {
        const auto* cause =
            ies.has_value() ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(IeType::Cause))
                            : nullptr;
        return cause != nullptr &&
               cause->value == pfcp_core::encode_cause(pfcp_core::Cause::RequestAccepted);
    }

    // The rules of a session, after its Node ID and F-SEID; sets up_seid.
    std::optional<std::vector<pfcp_core::Ie>> establish_with(const Bytes& rules) {
        Bytes ies;
        add(ies, IeType::NodeId, pfcp_core::encode_node_id_ipv4({127, 0, 0, 1}));
        pfcp_core::FSeid cp;
        cp.seid = kCpSeid;
        cp.ipv4 = {127, 0, 0, 1};
        add(ies, IeType::FSeid, pfcp_core::encode_f_seid_ipv4(cp));
        ies.insert(ies.end(), rules.begin(), rules.end());
        auto answer = request(pfcp_core::MessageType::SessionEstablishmentRequest, 0, ies);
        const auto* seid =
            accepted(answer)
                ? pfcp_core::find_ie(*answer, static_cast<std::uint16_t>(IeType::FSeid))
                : nullptr;
        if (seid == nullptr) {
            return std::nullopt;
        }
        up_seid = pfcp_core::decode_f_seid_ipv4(seid->value)->seid;
        return answer;
    }

    void establish() {
        Bytes pdi;
        add(pdi,
            IeType::SourceInterface,
            pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
        add(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4());
        Bytes pdr;
        add(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(1));
        add(pdr, IeType::Precedence, pfcp_core::encode_precedence(100));
        add(pdr, IeType::Pdi, pdi);
        add(pdr, IeType::FarId, pfcp_core::encode_far_id(1));
        Bytes far;
        add(far, IeType::FarId, pfcp_core::encode_far_id(1));
        add(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
        Bytes urr;
        add(urr, IeType::UrrId, pfcp_core::encode_urr_id(1));
        add(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
        add(urr, IeType::ReportingTriggers, pfcp_core::encode_reporting_triggers_volume());
        add(urr, IeType::VolumeThreshold, pfcp_core::encode_volume_total(1'000'000));
        add(urr, IeType::VolumeQuota, pfcp_core::encode_volume_total(2'000'000));
        Bytes rules;
        add(rules, IeType::CreatePdr, pdr);
        add(rules, IeType::CreateFar, far);
        add(rules, IeType::CreateUrr, urr);
        ASSERT_TRUE(establish_with(rules).has_value());
    }
    // Asks for the forwarding of a handover and returns the UPF's tunnel for it.
    std::optional<std::uint32_t> forward_to(std::uint32_t teid, const Ipv4& gnb) {
        const auto answer = request(pfcp_core::MessageType::SessionModificationRequest,
                                    up_seid,
                                    smf::handover::build_forwarding_ies({teid, gnb}));
        const auto* created =
            accepted(answer)
                ? pfcp_core::find_ie(*answer, static_cast<std::uint16_t>(IeType::CreatedPdr))
                : nullptr;
        const auto inner =
            created != nullptr ? pfcp_core::decode_ies(created->value) : std::nullopt;
        const auto* f_teid =
            inner.has_value()
                ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(IeType::FTeid))
                : nullptr;
        const auto tunnel = f_teid != nullptr
                                ? pfcp_core::decode_f_teid_allocated_ipv4(f_teid->value)
                                : std::nullopt;
        return tunnel.has_value() ? std::optional(tunnel->teid) : std::nullopt;
    }
    static Bytes with_teid(Bytes gtpu, std::uint32_t teid) {
        for (std::size_t i = 0; i < 4; ++i) {
            gtpu.at(4 + i) = static_cast<std::uint8_t>(teid >> (24 - 8 * i));
        }
        return gtpu;
    }
    bool modify(const Bytes& ies) {
        return accepted(request(pfcp_core::MessageType::SessionModificationRequest, up_seid, ies));
    }
    // What the SMF sends once the gNB has the phone (again).
    bool active_at(const Ipv4& gnb, std::uint32_t gnb_teid) {
        return modify(smf::build_downlink_rule_ies(gnb_teid, gnb, kUe, 9, 1, true));
    }

    // One packet from the data network to the phone.
    void to_phone(const std::string& text) {
        dn.send(kUe, 9999, Bytes(text.begin(), text.end()));
        sent_octets += 28 + text.size(); // IPv4 and UDP headers
    }
    // The text of the next G-PDU at a gNB, with its TEID.
    static std::string
    at(const Udp& gnb, std::uint32_t teid, std::chrono::milliseconds wait = 1500ms) {
        const auto g = gnb.receive(wait);
        constexpr std::size_t kHeaders = 16 + 28;
        if (!g.has_value() || g->size() < kHeaders) {
            return "";
        }
        EXPECT_EQ((std::uint32_t{(*g)[4]} << 24) | (std::uint32_t{(*g)[5]} << 16) |
                      (std::uint32_t{(*g)[6]} << 8) | (*g)[7],
                  teid);
        return {g->begin() + kHeaders, g->end()};
    }

    Udp n4{{127, 0, 0, 1}, 0};
    Udp first_gnb{kFirstGnb, 2152};
    Udp second_gnb{kSecondGnb, 2152};
    Udp dn;
    std::vector<std::vector<std::uint16_t>> reports;
    std::uint64_t up_seid = 0;
    std::uint64_t sent_octets = 0;
    std::uint32_t sequence = 0;
    std::optional<nf_test::SpawnedProcess> upf;
};

} // namespace

TEST_F(UpfIdleDatapath, AnIdlePhoneIsReportedOnceAndGetsEveryPacketOnceAndInOrder) {
    ASSERT_TRUE(active_at(kFirstGnb, 0x11));
    to_phone("active");
    ASSERT_EQ(at(first_gnb, 0x11), "active");

    ASSERT_TRUE(modify(smf::dl_paging::build_buffering_on_ies()));
    for (const char* text : {"one", "two", "three"}) {
        to_phone(text);
    }
    EXPECT_EQ(reports_after(1000ms), 1u);
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(reports[0], std::vector<std::uint16_t>{smf::kDlPdrId});
    EXPECT_EQ(at(first_gnb, 0x11, 100ms), "") << "sent although the phone is idle";

    // The phone answers the paging at another gNB.
    ASSERT_TRUE(active_at(kSecondGnb, 0x22));
    to_phone("four");
    for (const char* text : {"one", "two", "three", "four"}) {
        EXPECT_EQ(at(second_gnb, 0x22), text);
    }
    EXPECT_EQ(at(second_gnb, 0x22, 300ms), "") << "a packet came twice";
    EXPECT_EQ(at(first_gnb, 0x11, 100ms), "");

    // Each was counted when it was delivered, once.
    const auto deleted = request(pfcp_core::MessageType::SessionDeletionRequest, up_seid, Bytes{});
    ASSERT_TRUE(accepted(deleted));
    const auto* report = pfcp_core::find_ie(
        *deleted, static_cast<std::uint16_t>(IeType::UsageReportSessionDeletion));
    ASSERT_NE(report, nullptr);
    const auto fields = pfcp_core::decode_ies(report->value);
    const auto* volume =
        pfcp_core::find_ie(*fields, static_cast<std::uint16_t>(IeType::VolumeMeasurement));
    ASSERT_NE(volume, nullptr);
    EXPECT_EQ(volume->value, pfcp_core::encode_volume_measurement(sent_octets, 0, sent_octets));
}

TEST_F(UpfIdleDatapath, APhoneThatDoesNotAnswerGetsNothingOld) {
    ASSERT_TRUE(active_at(kFirstGnb, 0x11));
    ASSERT_TRUE(modify(smf::dl_paging::build_buffering_on_ies()));
    to_phone("not answered");
    EXPECT_EQ(reports_after(500ms), 1u);
    // The AMF did not reach it: the SMF has the packets discarded, and no report comes any more.
    ASSERT_TRUE(modify(smf::dl_paging::build_discard_ies()));
    to_phone("unreachable");
    EXPECT_EQ(reports_after(500ms), 1u);
    ASSERT_TRUE(active_at(kFirstGnb, 0x33));
    EXPECT_EQ(at(first_gnb, 0x33, 300ms), "");

    // Paging refused for the moment: reported again after 2 s; what is older than 3 s is not sent.
    ASSERT_TRUE(modify(smf::dl_paging::build_buffering_on_ies()));
    to_phone("too old");
    EXPECT_EQ(reports_after(2200ms), 2u);
    to_phone("in time");
    EXPECT_EQ(reports_after(1300ms), 3u);
    ASSERT_TRUE(active_at(kFirstGnb, 0x44));
    EXPECT_EQ(at(first_gnb, 0x44), "in time");
    EXPECT_EQ(at(first_gnb, 0x44, 300ms), "");
}

// ADR-0882, TS 23.502 4.9.1.3.3: the phone changes from the first gNB to the second while data
// comes down to it.
TEST_F(UpfIdleDatapath, AHandoverEndsTheOldTunnelAndForwardsWhatItStillGot) {
    ASSERT_TRUE(active_at(kFirstGnb, 0x11));
    to_phone("before");
    const auto before = first_gnb.receive(1500ms);
    ASSERT_TRUE(before.has_value());

    // The first gNB has let the phone go and sends on what it still gets, unchanged.
    const auto forwarding = forward_to(0x77, kSecondGnb);
    ASSERT_TRUE(forwarding.has_value()) << "no tunnel for the packets to forward";
    first_gnb.send(kUpf, 2152, with_teid(*before, *forwarding));
    EXPECT_EQ(second_gnb.receive(1500ms), with_teid(*before, 0x77));

    // The phone is there: the old tunnel ends with an End Marker, the new packets go to the new
    // one.
    ASSERT_TRUE(modify(smf::handover::build_switch_ies({0x22, kSecondGnb}, true)));
    const auto end = first_gnb.receive(1500ms);
    ASSERT_TRUE(end.has_value()) << "no End Marker on the old tunnel";
    EXPECT_EQ(*end, (Bytes{0x30, 254, 0, 0, 0, 0, 0, 0x11}));
    first_gnb.send(kUpf, 2152, with_teid(*end, *forwarding));
    EXPECT_EQ(second_gnb.receive(1500ms), with_teid(*end, 0x77));
    to_phone("after");
    EXPECT_EQ(at(second_gnb, 0x22), "after");
    EXPECT_FALSE(first_gnb.receive(100ms).has_value());

    // The tunnel for forwarding goes, the session stays.
    ASSERT_TRUE(modify(smf::handover::build_forwarding_removal_ies()));
    first_gnb.send(kUpf, 2152, with_teid(*before, *forwarding));
    EXPECT_FALSE(second_gnb.receive(300ms).has_value()) << "forwarded without a rule";
    to_phone("still there");
    EXPECT_EQ(at(second_gnb, 0x22), "still there");

    // What was forwarded was counted once, when it first came from the data network.
    const auto deleted = request(pfcp_core::MessageType::SessionDeletionRequest, up_seid, Bytes{});
    ASSERT_TRUE(accepted(deleted));
    const auto* report = pfcp_core::find_ie(
        *deleted, static_cast<std::uint16_t>(IeType::UsageReportSessionDeletion));
    ASSERT_NE(report, nullptr);
    const auto fields = pfcp_core::decode_ies(report->value);
    const auto* volume =
        pfcp_core::find_ie(*fields, static_cast<std::uint16_t>(IeType::VolumeMeasurement));
    ASSERT_NE(volume, nullptr);
    EXPECT_EQ(volume->value, pfcp_core::encode_volume_measurement(sent_octets, 0, sent_octets));
}

// ADR-0908: a session that sends its packets on to the anchor UPF ends while they come. Each one
// goes to the anchor or nowhere: one that left here would be in nobody's bill.
TEST_F(UpfIdleDatapath, NoPacketForTheAnchorLeavesHereWhenTheSessionEnds) {
    const auto left_here = [] {
        std::uint64_t packets = 0; // what the UPF wrote to its N6 device, the kernel received
        std::ifstream("/sys/class/net/upf-tun0/statistics/rx_packets") >> packets;
        return packets;
    };
    std::ifstream device("/sys/class/net/upf-tun0/statistics/rx_packets");
    ASSERT_TRUE(device.good());
    const Udp anchor{{127, 0, 0, 5}, 2152};

    std::atomic<std::uint32_t> teid{0};
    std::atomic<bool> stop{false};
    std::thread phone([&] { // without a pause, on the tunnel of the session of the moment
        const Udp gnb;
        while (!stop.load()) {
            if (const auto now = teid.load(); now != 0) {
                Bytes g{0x34, 255, 0, 36, 0, 0, 0, 0, 0, 0, 0, 0x85, 1, 0x10, 9, 0}; // QFI 9
                const Bytes ip{0x45, 0, 0,   28, 0,   0, 0,    0, 64,   17, 0, 0, 10, 45,
                               0,    2, 198, 51, 100, 5, 0x10, 0, 0x20, 0,  0, 8, 0,  0};
                g.insert(g.end(), ip.begin(), ip.end());
                gnb.send(kUpf, 2152, with_teid(g, now));
            }
        }
    });
    const auto before = left_here();
    int reached = 0;
    int sessions = 0;
    for (; sessions < 400 && !HasFailure(); ++sessions) {
        smf::ulcl::Session session;
        session.anchor = {0xabcd, {127, 0, 0, 5}};
        session.ue = kUe;
        session.qfi = 9;
        const auto answer = establish_with(smf::ulcl::establishment_rules(session));
        if (!answer.has_value()) {
            ADD_FAILURE() << "session " << sessions << " not established";
            break;
        }
        const auto* created =
            pfcp_core::find_ie(*answer, static_cast<std::uint16_t>(IeType::CreatedPdr));
        const auto inner =
            created != nullptr ? pfcp_core::decode_ies(created->value) : std::nullopt;
        const auto* f_teid =
            inner.has_value()
                ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(IeType::FTeid))
                : nullptr;
        const auto tunnel = f_teid != nullptr
                                ? pfcp_core::decode_f_teid_allocated_ipv4(f_teid->value)
                                : std::nullopt;
        if (!tunnel.has_value()) {
            ADD_FAILURE() << "no tunnel";
            break;
        }
        teid = tunnel->teid;
        std::this_thread::sleep_for(3ms);
        EXPECT_TRUE(
            accepted(request(pfcp_core::MessageType::SessionDeletionRequest, up_seid, Bytes{})));
        while (anchor.receive(1ms).has_value()) {
            ++reached;
        }
    }
    stop = true;
    phone.join();
    EXPECT_GT(reached, sessions) << "the test sent too little";
    EXPECT_EQ(left_here() - before, 0u) << "of " << reached << " for the anchor";
}

// ADR-0942: what the NWDAF is told of a session has the flows with a URR of their own in it, also
// after such a flow has gone, and says how much each had.
TEST_F(UpfIdleDatapath, TheUsageReportHasTheSessionAndItsFlows) {
    ASSERT_TRUE(active_at(kFirstGnb, 0x11));
    const std::string flow = "permit out 17 from any to assigned 9998";
    Bytes pdi;
    add(pdi,
        IeType::SourceInterface,
        pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
    add(pdi, IeType::UeIpAddress, pfcp_core::encode_ue_ip_address_ipv4(kUe, true));
    pfcp_core::SdfFilter filter;
    filter.flow_description = flow;
    add(pdi, IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
    Bytes pdr;
    add(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(20));
    add(pdr, IeType::Precedence, pfcp_core::encode_precedence(10));
    add(pdr, IeType::Pdi, pdi);
    add(pdr, IeType::FarId, pfcp_core::encode_far_id(smf::kDlFarId));
    add(pdr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    Bytes urr;
    add(urr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    add(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
    add(urr, IeType::ReportingTriggers, pfcp_core::encode_reporting_triggers_volume());
    add(urr, IeType::VolumeQuota, pfcp_core::encode_volume_total(1'000'000));
    Bytes ies;
    add(ies, IeType::CreatePdr, pdr);
    add(ies, IeType::CreateUrr, urr);
    ASSERT_TRUE(modify(ies));

    sbi_core::http2::Client client({.cert_path = CERTS_DIR "/upf/cert.pem",
                                    .key_path = CERTS_DIR "/upf/key.pem",
                                    .ca_path = CERTS_DIR "/ca/ca.crt",
                                    .verify = {}});
    using nlohmann::json;
    const auto told = [&] {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = "https://127.0.0.1:7796/nupf-ee/v1/ee-subscriptions";
        req.headers.emplace("content-type", "application/json");
        const json event{{"type", "USER_DATA_USAGE_MEASURES"},
                         {"immediateFlag", true},
                         {"measurementTypes", json::array({"VOLUME_MEASUREMENT"})},
                         {"granularityOfMeasurement", "PER_FLOW"}};
        req.body = json{{"subscription",
                         {{"eventList", json::array({event})},
                          {"eventNotifyUri", "https://127.0.0.1:1/none"},
                          {"notifyCorrelationId", "c"},
                          {"nfId", "00000000-0000-4000-8000-000000000001"},
                          {"ueIpAddress", {{"ipv4Addr", "10.45.0.2"}}},
                          {"eventReportingMode", {{"trigger", "ONE_TIME"}}}}}}
                       .dump();
        const auto resp = client.send(req);
        EXPECT_TRUE(resp.has_value() && resp->status == 201) << (resp ? resp->body : resp.error());
        const auto body = json::parse(resp ? resp->body : "{}");
        return body.contains("reportList")
                   ? body.at("reportList").at(0).at("userDataUsageMeasurements")
                   : json();
    };
    const auto octets = [](std::size_t n) { return std::to_string(n) + " B"; };

    to_phone("web page");
    ASSERT_EQ(at(first_gnb, 0x11), "web page");
    for (int i = 0; i < 2; ++i) {
        dn.send(kUe, 9998, Bytes(100, 'v'));
        ASSERT_EQ(at(first_gnb, 0x11).size(), 100U);
    }
    const auto before = told();
    ASSERT_EQ(before.size(), 2U) << before;
    EXPECT_EQ(before.at(0).at("volumeMeasurement").at("dlVolume"), octets(sent_octets + 256));
    EXPECT_EQ(before.at(1).at("flowInfo").at("flowDescription"), flow);
    EXPECT_EQ(before.at(1).at("volumeMeasurement").at("dlVolume"), octets(256));

    Bytes gone_pdr;
    add(gone_pdr, IeType::PdrId, pfcp_core::encode_pdr_id(20));
    Bytes gone_urr;
    add(gone_urr, IeType::UrrId, pfcp_core::encode_urr_id(10));
    Bytes removal;
    add(removal, IeType::RemovePdr, gone_pdr);
    add(removal, IeType::RemoveUrr, gone_urr);
    ASSERT_TRUE(modify(removal));
    EXPECT_EQ(told(), before) << "a call that ended is still in the volume";
}

// ADR-0922 (TS 23.502 4.3.2.2.2): this UPF passes the sessions of two visitors on. Their home
// networks gave both the same address, which a phone of this network has too.
TEST_F(UpfIdleDatapath, VisitorsWithOneAddressEachReachTheirOwnNetwork) {
    const auto left_here = [] {
        std::uint64_t packets = 0;
        std::ifstream("/sys/class/net/upf-tun0/statistics/rx_packets") >> packets;
        return packets;
    };
    ASSERT_TRUE(active_at(kFirstGnb, 0x11)); // our own phone, kUe
    const std::array<Udp, 2> homes{Udp{{127, 0, 0, 5}, 2152}, Udp{{127, 0, 0, 6}, 2152}};
    const std::array<Ipv4, 2> home_ip{Ipv4{127, 0, 0, 5}, Ipv4{127, 0, 0, 6}};
    const Bytes up{0x45, 0, 0,   28, 0,   0, 0,    0, 64,   17, 0, 0, 10, 45,
                   0,    2, 198, 51, 100, 5, 0x10, 0, 0x20, 0,  0, 8, 0,  0};
    const Bytes down{0x45, 0, 0,  28, 0, 0, 0,    0, 64,   17, 0, 0, 198, 51,
                     100,  5, 10, 45, 0, 2, 0x20, 0, 0x10, 0,  0, 8, 0,   0};
    const auto g_pdu =
        [](std::uint32_t teid, std::uint8_t type, std::uint8_t qfi, const Bytes& ip) {
            Bytes g{0x34, 255, 0, 36, 0, 0, 0, 0, 0, 0, 0, 0x85, 1, type, qfi, 0};
            g.insert(g.end(), ip.begin(), ip.end());
            return with_teid(g, teid);
        };
    constexpr std::uint8_t kUl = 0x10;
    constexpr std::uint8_t kDl = 0x00;
    struct Visitor {
        std::uint64_t seid = 0;
        std::uint32_t n3 = 0;
        std::uint32_t n9 = 0;
    };
    std::array<Visitor, 2> visitors;
    for (auto& v : visitors) {
        const auto answer = establish_with(smf::relay::establishment_rules());
        ASSERT_TRUE(answer.has_value());
        v.seid = up_seid;
        for (const auto& ie : *answer) {
            if (ie.type != static_cast<std::uint16_t>(IeType::CreatedPdr)) {
                continue;
            }
            const auto parts = pfcp_core::decode_ies(ie.value).value();
            const auto id = pfcp_core::decode_pdr_id(
                pfcp_core::find_ie(parts, static_cast<std::uint16_t>(IeType::PdrId))->value);
            const auto tunnel = pfcp_core::decode_f_teid_allocated_ipv4(
                pfcp_core::find_ie(parts, static_cast<std::uint16_t>(IeType::FTeid))->value);
            (id == smf::relay::kFromGnbPdrId ? v.n3 : v.n9) = tunnel->teid;
        }
        ASSERT_NE(v.n3, 0u);
        ASSERT_NE(v.n9, 0u);
    }
    // Before the home network is known, the packets go nowhere.
    const auto before = left_here();
    first_gnb.send(kUpf, 2152, g_pdu(visitors[0].n3, kUl, 5, up));
    for (const auto& home : homes) {
        EXPECT_FALSE(home.receive(200ms).has_value());
    }
    EXPECT_EQ(left_here(), before) << "a visitor's packet left in the visited network";

    for (std::size_t i = 0; i < 2; ++i) {
        up_seid = visitors[i].seid;
        const auto n = static_cast<std::uint32_t>(i);
        ASSERT_TRUE(modify(smf::relay::uplink_to({0xa0 + n, home_ip[i]})));
        ASSERT_TRUE(modify(smf::relay::downlink_to({0x70 + n, kFirstGnb})));
    }
    // Two QoS flows of each, both ways, unchanged.
    for (std::size_t i = 0; i < 2; ++i) {
        const auto n = static_cast<std::uint32_t>(i);
        for (const std::uint8_t qfi : {std::uint8_t{5}, std::uint8_t{9}}) {
            first_gnb.send(kUpf, 2152, g_pdu(visitors[i].n3, kUl, qfi, up));
            EXPECT_EQ(homes[i].receive(1500ms), g_pdu(0xa0 + n, kUl, qfi, up));
            EXPECT_FALSE(homes[1 - i].receive(50ms).has_value()) << "at the other network";
            homes[i].send(kUpf, 2152, g_pdu(visitors[i].n9, kDl, qfi, down));
            EXPECT_EQ(first_gnb.receive(1500ms), g_pdu(0x70 + n, kDl, qfi, down));
        }
    }
    EXPECT_EQ(left_here(), before);
    to_phone("own"); // what comes from N6 is for our own phone
    EXPECT_EQ(at(first_gnb, 0x11), "own");

    // An idle visitor is paged like any other phone.
    ASSERT_TRUE(modify(smf::dl_paging::build_buffering_on_ies()));
    homes[1].send(kUpf, 2152, g_pdu(visitors[1].n9, kDl, 5, down));
    EXPECT_EQ(reports_after(500ms), 1u);
    ASSERT_FALSE(reports.empty());
    EXPECT_EQ(reports[0], std::vector<std::uint16_t>{smf::ulcl::kFromAnchorPdrId});
    ASSERT_TRUE(modify(smf::relay::downlink_to({0x80, kSecondGnb})));
    EXPECT_EQ(second_gnb.receive(1500ms), g_pdu(0x80, kDl, 5, down));

    // The end of one is not the end of the other.
    ASSERT_TRUE(
        accepted(request(pfcp_core::MessageType::SessionDeletionRequest, up_seid, Bytes{})));
    first_gnb.send(kUpf, 2152, g_pdu(visitors[1].n3, kUl, 5, up));
    EXPECT_FALSE(homes[1].receive(200ms).has_value());
    first_gnb.send(kUpf, 2152, g_pdu(visitors[0].n3, kUl, 5, up));
    EXPECT_EQ(homes[0].receive(1500ms), g_pdu(0xa0, kUl, 5, up));
    EXPECT_EQ(left_here(), before);
}

// ADR-0929, TS 23.501 5.8.2.13: a 5G VN group with two members at this UPF and one at another,
// which is the test's third address here.
TEST_F(UpfIdleDatapath, MembersOfA5gVnGroupReachEachOtherHereAndOverN19AndNobodyElse) {
    constexpr Ipv4 kAnna{10, 45, 0, 21};
    constexpr Ipv4 kBen{10, 45, 0, 22};
    constexpr Ipv4 kCleo{10, 45, 0, 23};
    const Udp other_upf({127, 0, 0, 5}, 2152);
    const smf::vn::Group group{"plant-1", "plant", {{"sst", 1}}, /*n6=*/false};

    const auto tunnel_in = [](const std::vector<pfcp_core::Ie>& answer) -> std::uint32_t {
        const auto* created =
            pfcp_core::find_ie(answer, static_cast<std::uint16_t>(IeType::CreatedPdr));
        const auto inner =
            created != nullptr ? pfcp_core::decode_ies(created->value) : std::nullopt;
        const auto* f_teid =
            inner.has_value()
                ? pfcp_core::find_ie(*inner, static_cast<std::uint16_t>(IeType::FTeid))
                : nullptr;
        const auto tunnel = f_teid != nullptr
                                ? pfcp_core::decode_f_teid_allocated_ipv4(f_teid->value)
                                : std::nullopt;
        return tunnel.has_value() ? tunnel->teid : 0;
    };
    struct Phone {
        std::uint64_t seid = 0;
        std::uint32_t uplink_teid = 0;
    };
    const auto phone = [&](const Ipv4& ue, std::uint32_t gnb_teid, const Ipv4& gnb) {
        Bytes pdi;
        add(pdi,
            IeType::SourceInterface,
            pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Access));
        add(pdi, IeType::FTeid, pfcp_core::encode_f_teid_choose_ipv4());
        add(pdi, IeType::UeIpAddress, pfcp_core::encode_ue_ip_address_ipv4(ue, false));
        Bytes pdr;
        add(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(1));
        add(pdr, IeType::Precedence, pfcp_core::encode_precedence(100));
        add(pdr, IeType::Pdi, pdi);
        add(pdr, IeType::FarId, pfcp_core::encode_far_id(1));
        add(pdr, IeType::UrrId, pfcp_core::encode_urr_id(1));
        Bytes to_group;
        add(to_group,
            IeType::DestinationInterface,
            pfcp_core::encode_destination_interface(
                pfcp_core::InterfaceValue::VnInternalDestination));
        add(to_group, IeType::NetworkInstance, Bytes(group.instance.begin(), group.instance.end()));
        Bytes far;
        add(far, IeType::FarId, pfcp_core::encode_far_id(1));
        add(far, IeType::ApplyAction, pfcp_core::encode_apply_action_forward());
        add(far, IeType::ForwardingParameters, to_group);
        Bytes urr;
        add(urr, IeType::UrrId, pfcp_core::encode_urr_id(1));
        add(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
        add(urr, IeType::ReportingTriggers, pfcp_core::encode_reporting_triggers_volume());
        add(urr, IeType::VolumeThreshold, pfcp_core::encode_volume_total(1'000'000));
        add(urr, IeType::VolumeQuota, pfcp_core::encode_volume_total(2'000'000));
        Bytes rules;
        add(rules, IeType::CreatePdr, pdr);
        add(rules, IeType::CreateFar, far);
        add(rules, IeType::CreateUrr, urr);
        const auto answer = establish_with(rules);
        EXPECT_TRUE(answer.has_value());
        Phone made{up_seid, answer.has_value() ? tunnel_in(*answer) : 0};
        EXPECT_NE(made.uplink_teid, 0u);
        EXPECT_TRUE(modify(smf::build_downlink_rule_ies(gnb_teid,
                                                        gnb,
                                                        pfcp_core::UeAddresses(ue, std::nullopt),
                                                        9,
                                                        1,
                                                        true,
                                                        1,
                                                        smf::VnMember{group.instance, group.n6})));
        return made;
    };
    const auto anna = phone(kAnna, 0xA1, kFirstGnb);
    const auto ben = phone(kBen, 0xB1, kSecondGnb);

    const auto session = establish_with(smf::vn::group_rules(group));
    ASSERT_TRUE(session.has_value());
    const auto group_seid = up_seid;
    const auto n19_teid = tunnel_in(*session);
    ASSERT_NE(n19_teid, 0u);
    ASSERT_TRUE(modify(smf::vn::change_rules(group,
                                             {.remove_pdrs = {},
                                              .remove_fars = {},
                                              .peers = {{10, {0xC19, {127, 0, 0, 5}}}},
                                              .members = {{10, kCleo, 10}}})));

    // An IPv4 packet with UDP, without checksums: nobody but this test reads it.
    const auto packet = [](const Ipv4& from, const Ipv4& to, const std::string& text) {
        const auto length = static_cast<std::uint8_t>(28 + text.size());
        Bytes p{0x45, 0, 0, length, 0, 0, 0, 0, 64, 17, 0, 0};
        p.insert(p.end(), from.begin(), from.end());
        p.insert(p.end(), to.begin(), to.end());
        p.insert(p.end(), {0x27, 0x0F, 0x27, 0x0F, 0, static_cast<std::uint8_t>(8 + text.size())});
        p.insert(p.end(), {0, 0});
        p.insert(p.end(), text.begin(), text.end());
        return p;
    };
    const auto send_up = [&](const Udp& gnb, std::uint32_t teid, const Bytes& p) {
        gnb.send(kUpf, 2152, pfcp_core::gtpu::g_pdu(teid, p));
    };

    // At one UPF.
    send_up(first_gnb, anna.uplink_teid, packet(kAnna, kBen, "to Ben"));
    EXPECT_EQ(at(second_gnb, 0xB1), "to Ben");
    // To the other UPF, without a PDU Session Container, and from there.
    const auto to_cleo = packet(kAnna, kCleo, "to Cleo");
    send_up(first_gnb, anna.uplink_teid, to_cleo);
    EXPECT_EQ(other_upf.receive(1500ms), pfcp_core::gtpu::g_pdu(0xC19, to_cleo));
    other_upf.send(kUpf, 2152, pfcp_core::gtpu::g_pdu(n19_teid, packet(kCleo, kAnna, "from Cleo")));
    EXPECT_EQ(at(first_gnb, 0xA1), "from Cleo");
    // What comes over N19 does not go back there.
    other_upf.send(kUpf, 2152, pfcp_core::gtpu::g_pdu(n19_teid, to_cleo));
    EXPECT_FALSE(other_upf.receive(300ms).has_value()) << "a loop between UPFs";
    // Nobody else: neither out to N6, nor in from there.
    send_up(first_gnb, anna.uplink_teid, packet(kAnna, {198, 51, 100, 7}, "to a stranger"));
    dn.send(kAnna, 9999, Bytes{'x'});
    EXPECT_EQ(at(first_gnb, 0xA1, 300ms), "") << "from N6 into a group without N6";

    // Ben is idle: the packet waits, the SMF is told, and it comes when Ben is back.
    up_seid = ben.seid;
    ASSERT_TRUE(modify(smf::dl_paging::build_buffering_on_ies()));
    send_up(first_gnb, anna.uplink_teid, packet(kAnna, kBen, "wake up"));
    EXPECT_EQ(reports_after(700ms), 1u);
    EXPECT_EQ(at(second_gnb, 0xB1, 100ms), "");
    ASSERT_TRUE(modify(smf::handover::build_switch_ies({0xB2, kSecondGnb}, false)));
    EXPECT_EQ(at(second_gnb, 0xB2), "wake up");

    const auto usage_of = [&](const Phone& p) -> Bytes {
        const auto deleted =
            request(pfcp_core::MessageType::SessionDeletionRequest, p.seid, Bytes{});
        EXPECT_TRUE(accepted(deleted));
        const auto ies = deleted.value_or(std::vector<pfcp_core::Ie>{});
        const auto* report =
            pfcp_core::find_ie(ies, static_cast<std::uint16_t>(IeType::UsageReportSessionDeletion));
        const auto fields = report != nullptr ? pfcp_core::decode_ies(report->value) : std::nullopt;
        const auto* volume =
            fields.has_value()
                ? pfcp_core::find_ie(*fields, static_cast<std::uint16_t>(IeType::VolumeMeasurement))
                : nullptr;
        return volume != nullptr ? volume->value : Bytes{};
    };
    // Each phone's own packets are on its own bill. The one that was discarded is on none.
    const std::uint64_t anna_up = 3 * 28 + 6 + 7 + 7;
    const std::uint64_t anna_down = 28 + 9;
    const std::uint64_t ben_down = 2 * 28 + 6 + 7;
    EXPECT_EQ(usage_of(ben), pfcp_core::encode_volume_measurement(ben_down, 0, ben_down));
    // Ben is gone, the group is still there.
    send_up(first_gnb, anna.uplink_teid, packet(kAnna, kBen, "to Ben"));
    EXPECT_FALSE(second_gnb.receive(300ms).has_value());
    EXPECT_EQ(usage_of(anna),
              pfcp_core::encode_volume_measurement(anna_up + anna_down, anna_up, anna_down));

    // Without its group-level session the UPF has no N19 tunnel any more.
    EXPECT_TRUE(
        accepted(request(pfcp_core::MessageType::SessionDeletionRequest, group_seid, Bytes{})));
    EXPECT_FALSE(
        accepted(request(pfcp_core::MessageType::SessionDeletionRequest, group_seid, Bytes{})));
}
