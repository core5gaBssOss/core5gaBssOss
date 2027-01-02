// The MB-UPF part of the UPF (ADR-1097): TS 29.244 V19.6.0 5.34.2, TS 38.415 V19.2.0 5.5.2.1. The
// base stations are sockets on loopback addresses.

#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <netinet/in.h>
#include <optional>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "mbs.hpp"
#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/session_ies.hpp"

#include <gtest/gtest.h>

namespace {

using pfcp_core::IeType;
using Octets = std::vector<std::uint8_t>;
namespace n4mb = pfcp_core::mbs;

constexpr std::uint16_t kFirstPort = 31950;
constexpr n4mb::Ipv4 kUpf{127, 0, 0, 1};

void put(Octets& out, IeType type, const Octets& value) {
    pfcp_core::encode_ie(out, static_cast<std::uint16_t>(type), value);
}

class Station {
public:
    explicit Station(std::uint8_t last) : address{127, 0, 9, last} {
        socket_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(2152);
        std::memcpy(&at.sin_addr, address.data(), 4);
        const timeval wait{.tv_sec = 1, .tv_usec = 0};
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        EXPECT_EQ(::bind(socket_, reinterpret_cast<const sockaddr*>(&at), sizeof at), 0);
    }
    ~Station() { ::close(socket_); }
    Station(const Station&) = delete;
    Station& operator=(const Station&) = delete;

    Octets hear() const {
        Octets out(2048);
        const auto size = ::recv(socket_, out.data(), out.size(), 0);
        out.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
        return out;
    }
    bool silent() const {
        std::uint8_t one = 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        return ::recv(socket_, &one, 1, MSG_DONTWAIT) < 0;
    }
    const n4mb::Ipv4 address;

private:
    int socket_ = -1;
};

// An IPv4 packet with UDP to `port`, from the maker of the data.
Octets packet(std::uint16_t port, std::size_t content = 100) {
    Octets out(28 + content, 0xAB);
    const auto total = static_cast<std::uint16_t>(out.size());
    const Octets head{0x45,
                      0,
                      static_cast<std::uint8_t>(total >> 8U),
                      static_cast<std::uint8_t>(total),
                      0,
                      1,
                      0,
                      0,
                      16,
                      17,
                      0,
                      0,
                      10,
                      1,
                      1,
                      1,
                      232,
                      0,
                      0,
                      1,
                      0x13,
                      0x88,
                      static_cast<std::uint8_t>(port >> 8U),
                      static_cast<std::uint8_t>(port)};
    std::copy(head.begin(), head.end(), out.begin());
    return out;
}

void send(std::uint16_t port, const Octets& data) {
    const int socket = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    std::memcpy(&to.sin_addr, kUpf.data(), 4);
    EXPECT_EQ(
        ::sendto(
            socket, data.data(), data.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to),
        static_cast<ssize_t>(data.size()));
    ::close(socket);
}

n4mb::Control control() {
    n4mb::Control out;
    out.session.tmgi = n4mb::tmgi_octets("000002", "999", "70");
    return out;
}

struct Flow {
    std::uint16_t pdr = 1;
    std::uint32_t precedence = 255;
    std::uint8_t qfi = 1;
    std::string filter;
    std::uint64_t kbps = 0;
};

// As an MB-SMF asks for it: a PDR and a QER for each flow, one FAR and one URR.
Octets establishment(const n4mb::Control& who,
                     const std::vector<Flow>& flows,
                     const n4mb::LocalIngressTunnel& tunnel = {.choose = true}) {
    Octets ies;
    put(ies, IeType::MbsSessionN4mbControlInformation, n4mb::encode(who));
    for (const auto& flow : flows) {
        Octets pdi;
        put(pdi,
            IeType::SourceInterface,
            pfcp_core::encode_source_interface(pfcp_core::InterfaceValue::Core));
        put(pdi, IeType::LocalIngressTunnel, n4mb::encode(tunnel));
        if (!flow.filter.empty()) {
            pfcp_core::SdfFilter filter;
            filter.flow_description = flow.filter;
            put(pdi, IeType::SdfFilter, pfcp_core::encode_sdf_filter(filter));
        }
        Octets pdr;
        put(pdr, IeType::PdrId, pfcp_core::encode_pdr_id(flow.pdr));
        put(pdr, IeType::Precedence, pfcp_core::encode_precedence(flow.precedence));
        put(pdr, IeType::Pdi, pdi);
        put(pdr, IeType::FarId, pfcp_core::encode_far_id(1));
        put(pdr, IeType::UrrId, pfcp_core::encode_urr_id(1));
        put(pdr, IeType::QerId, pfcp_core::encode_qer_id(flow.pdr));
        put(ies, IeType::CreatePdr, pdr);
        Octets qer;
        put(qer, IeType::QerId, pfcp_core::encode_qer_id(flow.pdr));
        put(qer, IeType::GateStatus, pfcp_core::encode_gate_status({}));
        if (flow.kbps > 0) {
            put(qer, IeType::Mbr, pfcp_core::encode_mbr({.ul_kbps = 0, .dl_kbps = flow.kbps}));
        }
        put(qer, IeType::Qfi, pfcp_core::encode_qfi(flow.qfi));
        put(qer, IeType::QerControlIndications, n4mb::encode_insert_sequence_numbers());
        put(ies, IeType::CreateQer, qer);
    }
    Octets far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(1));
    put(far, IeType::ApplyAction, pfcp_core::encode_apply_action_drop());
    put(ies, IeType::CreateFar, far);
    Octets urr;
    put(urr, IeType::UrrId, pfcp_core::encode_urr_id(1));
    put(urr, IeType::MeasurementMethod, pfcp_core::encode_measurement_method_volume());
    put(ies, IeType::CreateUrr, urr);
    return ies;
}

Octets stations(const std::vector<n4mb::Station>& more, const std::vector<std::uint16_t>& less) {
    Octets far;
    put(far, IeType::FarId, pfcp_core::encode_far_id(1));
    put(far, IeType::ApplyAction, n4mb::encode_apply_action_unicast());
    for (const auto& one : more) {
        put(far, IeType::AddMbsUnicastParameters, n4mb::encode(one));
    }
    for (const auto id : less) {
        put(far, IeType::RemoveMbsUnicastParameters, n4mb::encode_remove_station(id));
    }
    Octets ies;
    put(ies, IeType::UpdateFar, far);
    return ies;
}

pfcp_core::Cause cause(const Octets& ies) {
    const auto read = pfcp_core::decode_ies(ies);
    const auto* ie = pfcp_core::find_ie(*read, static_cast<std::uint16_t>(IeType::Cause));
    return pfcp_core::decode_cause(ie->value).value();
}

std::optional<n4mb::LocalIngressTunnel> tunnel_of(const Octets& ies) {
    const auto read = pfcp_core::decode_ies(ies);
    const auto* pdr = pfcp_core::find_ie(*read, static_cast<std::uint16_t>(IeType::CreatedPdr));
    const auto inside = pdr != nullptr ? pfcp_core::decode_ies(pdr->value) : std::nullopt;
    const auto* ie =
        inside.has_value()
            ? pfcp_core::find_ie(*inside, static_cast<std::uint16_t>(IeType::LocalIngressTunnel))
            : nullptr;
    return ie != nullptr ? n4mb::decode_local_ingress_tunnel(ie->value) : std::nullopt;
}

std::uint64_t volume(const Octets& ies, IeType report) {
    const auto read = pfcp_core::decode_ies(ies);
    const auto* ie = pfcp_core::find_ie(*read, static_cast<std::uint16_t>(report));
    const auto inside = ie != nullptr ? pfcp_core::decode_ies(ie->value) : std::nullopt;
    const auto* measured =
        inside.has_value()
            ? pfcp_core::find_ie(*inside, static_cast<std::uint16_t>(IeType::VolumeMeasurement))
            : nullptr;
    return measured != nullptr ? pfcp_core::decode_volume_total(measured->value).value() : 0;
}

upf::mbs::Settings settings(std::size_t most = 2) {
    return {.advertised = kUpf,
            .bind = kUpf,
            .first_port = kFirstPort,
            .most = most,
            .most_stations = 2};
}

TEST(UpfMbs, OneStreamGoesToEachBaseStation) {
    upf::mbs::Sessions mbs(settings());
    const Station one(1);
    const Station two(2);
    const auto made = mbs.establish(7, establishment(control(), {{}}));
    ASSERT_TRUE(made.accepted);
    const auto tunnel = tunnel_of(made.ies);
    ASSERT_TRUE(tunnel.has_value());
    EXPECT_EQ(tunnel->address, kUpf);

    const auto data = packet(5000);
    send(tunnel->port, data);
    EXPECT_TRUE(one.silent()) << "no base station yet";
    EXPECT_EQ(mbs.counts().dropped, 1U);

    const auto added = mbs.modify(7,
                                  stations({{.id = 1, .teid = 0x11223344, .address = one.address},
                                            {.id = 2, .teid = 0x55667788, .address = two.address}},
                                           {}));
    ASSERT_TRUE(added.accepted);
    send(tunnel->port, data);
    auto expected = Octets{0x34, 0xFF, 0,    static_cast<std::uint8_t>(12 + data.size()),
                           0x11, 0x22, 0x33, 0x44,
                           0,    0,    0,    0x85,
                           2,    0x02, 0x01, 0,
                           0,    0,    0,    0};
    expected.insert(expected.end(), data.begin(), data.end());
    EXPECT_EQ(one.hear(), expected);
    const Octets other{0x55, 0x66, 0x77, 0x88};
    std::copy(other.begin(), other.end(), expected.begin() + 4);
    EXPECT_EQ(two.hear(), expected);

    // The packets of a flow are numbered, the same at each base station.
    ASSERT_TRUE(mbs.modify(7, stations({}, {1})).accepted);
    send(tunnel->port, data);
    expected[18] = 1;
    EXPECT_EQ(two.hear(), expected);
    EXPECT_TRUE(one.silent()) << "taken away";

    // What was sent counts once, however many base stations there are.
    const auto ended = mbs.remove(7);
    EXPECT_EQ(volume(ended.ies, IeType::UsageReportSessionDeletion), 2 * data.size());
    EXPECT_EQ(mbs.counts().packets_out, 3U);
    EXPECT_FALSE(mbs.owns(7));
    send(tunnel->port, data);
    EXPECT_TRUE(two.silent());
}

TEST(UpfMbs, EachFlowHasItsQualityAndItsLimit) {
    upf::mbs::Sessions mbs(settings());
    const Station station(3);
    const auto made =
        mbs.establish(1,
                      establishment(control(),
                                    {{.pdr = 1,
                                      .precedence = 10,
                                      .qfi = 5,
                                      .filter = "permit out 17 from 10.1.1.1 to 232.0.0.1 6000"},
                                     {.pdr = 2,
                                      .precedence = 20,
                                      .qfi = 6,
                                      .filter = "permit out 17 from 10.1.1.1 to 232.0.0.1 7000",
                                      .kbps = 1}}));
    ASSERT_TRUE(made.accepted);
    const auto port = tunnel_of(made.ies)->port;
    ASSERT_TRUE(
        mbs.modify(1, stations({{.id = 9, .teid = 1, .address = station.address}}, {})).accepted);

    send(port, packet(6000));
    EXPECT_EQ(station.hear().at(14), 5);
    send(port, packet(7000, 1000));
    EXPECT_EQ(station.hear().at(14), 6);
    send(port, packet(7000, 1000));
    EXPECT_TRUE(station.silent()) << "over 1 kbit/s";
    send(port, packet(8000));
    EXPECT_TRUE(station.silent()) << "nobody asked for it";

    // What was used since the last time.
    Octets query;
    Octets urr;
    put(urr, IeType::UrrId, pfcp_core::encode_urr_id(1));
    put(query, IeType::QueryUrr, urr);
    EXPECT_EQ(volume(mbs.modify(1, query).ies, IeType::UsageReportSessionModification),
              128U + 1028U);
    EXPECT_EQ(volume(mbs.modify(1, query).ies, IeType::UsageReportSessionModification), 0U);
}

TEST(UpfMbs, WhatCannotBeIsRefused) {
    upf::mbs::Sessions mbs(settings(1));
    EXPECT_FALSE(upf::mbs::is_mbs_session({}));
    EXPECT_TRUE(upf::mbs::is_mbs_session(establishment(control(), {{}})));
    EXPECT_EQ(cause(mbs.establish(1, establishment(control(), {})).ies),
              pfcp_core::Cause::MandatoryIeMissing)
        << "no flow";
    EXPECT_EQ(cause(mbs.establish(1, establishment(control(), {{.filter = "nonsense"}})).ies),
              pfcp_core::Cause::RequestRejected);

    const auto made = mbs.establish(1, establishment(control(), {{}}));
    ASSERT_TRUE(made.accepted);
    const auto tunnel = tunnel_of(made.ies).value();
    EXPECT_EQ(cause(mbs.establish(2, establishment(control(), {{}})).ies),
              pfcp_core::Cause::NoResourcesAvailable)
        << "only one at a time";
    EXPECT_EQ(cause(mbs.modify(2, {}).ies), pfcp_core::Cause::SessionContextNotFound);
    EXPECT_EQ(cause(mbs.remove(2).ies), pfcp_core::Cause::SessionContextNotFound);
    const auto three = stations({{.id = 1, .teid = 1, .address = {127, 0, 9, 1}},
                                 {.id = 2, .teid = 2, .address = {127, 0, 9, 2}},
                                 {.id = 3, .teid = 3, .address = {127, 0, 9, 3}}},
                                {});
    EXPECT_EQ(cause(mbs.modify(1, three).ies), pfcp_core::Cause::RequestRejected)
        << "over max_base_stations";

    // After a restart of the UPF the MB-SMF asks for the same tunnel (TS 23.527 8.2.2).
    ASSERT_TRUE(mbs.remove(1).accepted);
    auto again = control();
    again.restore = true;
    const auto restored = mbs.establish(3, establishment(again, {{}}, tunnel));
    ASSERT_TRUE(restored.accepted);
    EXPECT_EQ(tunnel_of(restored.ies), tunnel);
    ASSERT_TRUE(mbs.remove(3).accepted);
    auto elsewhere = tunnel;
    elsewhere.address = {127, 0, 0, 77};
    EXPECT_EQ(cause(mbs.establish(4, establishment(again, {{}}, elsewhere)).ies),
              pfcp_core::Cause::RestorationFailure);
}

// The octets by hand, from the figures of TS 29.244.
TEST(UpfMbs, TheElementsAreThoseOfTheStandard) {
    auto who = control();
    EXPECT_EQ(who.session.tmgi, (std::array<std::uint8_t, 6>{0, 0, 2, 0x99, 0xF9, 0x07}));
    who.area_session = 3;
    who.restore = true;
    EXPECT_EQ(n4mb::encode(who), (Octets{0x01, 0x31, 0, 7, 0x01, 0, 0, 2, 0x99, 0xF9, 0x07, // 305
                                         0x01, 0x3A, 0, 2, 0,    3,                         // 314
                                         0x01, 0x33, 0, 1, 0x04}));                         // 307
    EXPECT_EQ(n4mb::decode_control(n4mb::encode(who)), who);

    n4mb::Control group;
    group.session.ssm = {.source = {10, 1, 1, 1}, .destination = {232, 0, 0, 1}};
    group.join = true;
    EXPECT_EQ(n4mb::encode(group), (Octets{0x01, 0x31, 0, 11, 0x02, 0x04, 232,  0, 0, 1,
                                           0x04, 10,   1, 1,  1,    0x01, 0x33, 0, 1, 0x02}));
    EXPECT_EQ(n4mb::decode_control(n4mb::encode(group)), group);
    EXPECT_EQ(n4mb::encode(*group.session.ssm),
              (Octets{0, 191, 0, 5, 0x02, 232, 0, 0, 1, 0, 192, 0, 5, 0x02, 10, 1, 1, 1}));

    EXPECT_EQ(n4mb::encode(n4mb::LocalIngressTunnel{.choose = true}), Octets{0x05});
    EXPECT_EQ(n4mb::encode(n4mb::LocalIngressTunnel{.port = 30000, .address = {10, 0, 0, 1}}),
              (Octets{0x01, 0x75, 0x30, 10, 0, 0, 1}));
    EXPECT_EQ(n4mb::encode(n4mb::Station{.id = 7, .teid = 9, .address = {10, 0, 0, 2}}),
              (Octets{0,    42,   0, 1,  0,       // Destination Interface: Access
                      0x01, 0x35, 0, 2,  0,    7, // 309
                      0,    84,   0, 10, 0x01, 0, 0, 0, 0, 9, 10, 0, 0, 2}));
    EXPECT_FALSE(n4mb::tmgi_octets("2", "999", "70").has_value());
    EXPECT_FALSE(n4mb::tmgi_octets("000002", "99", "70").has_value());
}

} // namespace
