// ADR-0907: the NSSAAF towards the AAA server of a slice (TS 29.561 clause 16), without its SBI.

#include <arpa/inet.h>
#include <chrono>
#include <functional>
#include <mutex>
#include <netinet/in.h>
#include <optional>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "ike_core/crypto.hpp"
#include "slice_logins.hpp"
#include "withdrawals.hpp"

#include <gtest/gtest.h>

namespace {

using nssaaf::SliceLogins;
namespace radius = non3gpp::radius;
using radius::Bytes;

const Bytes kSecret{'s', 'e', 'c', 'r', 'e', 't'};
const radius::SliceId kSlice{.sst = 1, .sd = std::array<std::uint8_t, 3>{0, 0, 2}};

Bytes eap(std::uint8_t code, std::uint8_t id, const Bytes& rest = {}) {
    Bytes out{code, id, 0, static_cast<std::uint8_t>(4 + rest.size())};
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}
const Bytes kIdentity = eap(2, 1, {1, 'b', 'o', 'b'});

// A UDP socket on a port of 127.0.0.1.
class Udp {
public:
    Udp() : fd_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(fd_, reinterpret_cast<sockaddr*>(&at), sizeof(at));
        socklen_t size = sizeof(at);
        ::getsockname(fd_, reinterpret_cast<sockaddr*>(&at), &size);
        port = ntohs(at.sin_port);
        const timeval wait{.tv_sec = 2, .tv_usec = 0};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    }
    ~Udp() { ::close(fd_); }
    Udp(const Udp&) = delete;
    Udp& operator=(const Udp&) = delete;
    Bytes receive() {
        Bytes out(4096);
        socklen_t size = sizeof(peer_);
        const auto got =
            ::recvfrom(fd_, out.data(), out.size(), 0, reinterpret_cast<sockaddr*>(&peer_), &size);
        out.resize(got > 0 ? static_cast<std::size_t>(got) : 0);
        return out;
    }
    void answer(const Bytes& bytes) {
        ::sendto(
            fd_, bytes.data(), bytes.size(), 0, reinterpret_cast<sockaddr*>(&peer_), sizeof(peer_));
    }
    void send_to(std::uint16_t to, const Bytes& bytes) {
        peer_ = {};
        peer_.sin_family = AF_INET;
        peer_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        peer_.sin_port = htons(to);
        answer(bytes);
    }
    std::uint16_t port = 0;

private:
    int fd_;
    sockaddr_in peer_{};
};

// `answer`: how long a server may take. Short only where none answers.
SliceLogins::Settings settings(const std::vector<std::uint16_t>& ports,
                               std::chrono::milliseconds answer = std::chrono::seconds(3)) {
    SliceLogins::Settings out;
    nssaaf::SliceAaa slice{.slice = kSlice, .servers = {}};
    for (const auto port : ports) {
        slice.servers.push_back({.host = "127.0.0.1", .port = port, .secret = kSecret});
    }
    out.slices = {slice};
    out.times = {.answer = answer, .attempts = 2};
    out.nas_identifier = "nssaaf.test";
    return out;
}

// One RADIUS message of the client and the server's answer to it.
struct Exchange {
    Udp server;
    std::optional<radius::Request> request;
    Bytes datagram;

    std::thread serve(std::uint8_t code, const Bytes& message, const Bytes& state = {}) {
        return std::thread([this, code, message, state] {
            // A client that waited too long sends the last request again: that is not the next one.
            const auto last = datagram;
            do {
                datagram = server.receive();
            } while (!datagram.empty() && datagram == last);
            request = radius::parse_request(datagram, kSecret);
            if (request.has_value()) {
                server.answer(radius::answer(
                    *request,
                    {.code = code, .eap = message, .state = state, .recv_key = {}, .send_key = {}},
                    kSecret));
            }
        });
    }
};

bool holds(const Bytes& datagram, const Bytes& part) {
    return !std::ranges::search(datagram, part).empty();
}

} // namespace

TEST(Nssaaf, ALoginGoesThroughAndTheSliceIsNamedOnce) {
    Exchange aaa;
    SliceLogins logins(settings({aaa.server.port}));
    // The UE was not asked for its identity: the NSSAAF does that.
    const auto asked = logins.begin("msisdn-9997000001", kSlice, {});
    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->eap, (Bytes{1, 0, 0, 5, 1}));

    const Bytes challenge = eap(1, 9, {4, 1});
    auto serving = aaa.serve(radius::kAccessChallenge, challenge, {7, 7});
    const auto step = logins.go_on(asked->id, "msisdn-9997000001", kSlice, kIdentity);
    serving.join();
    ASSERT_TRUE(step.has_value());
    EXPECT_EQ(step->result, SliceLogins::Result::Goes_On);
    EXPECT_EQ(step->eap, challenge);
    ASSERT_TRUE(aaa.request.has_value()) << "not an Access-Request, or not made with the secret";
    EXPECT_EQ(aaa.request->eap, kIdentity);
    const Bytes user_name{1, 5, 'b', 'o', 'b'};
    // 3GPP-S-NSSAI, TS 29.561 16.3.1: vendor 10415, type 200, SST and SD.
    const Bytes slice{26, 12, 0, 0, 0x28, 0xAF, 200, 6, 1, 0, 0, 2};
    EXPECT_TRUE(holds(aaa.datagram, user_name));
    EXPECT_TRUE(holds(aaa.datagram, slice));
    EXPECT_TRUE(holds(aaa.datagram, {31, 12, '9', '9', '9', '7', '0', '0', '0', '0', '0', '1'}));

    serving = aaa.serve(radius::kAccessAccept, eap(3, 9));
    const auto end = logins.go_on(asked->id, "msisdn-9997000001", kSlice, eap(2, 9, {4, 2}));
    serving.join();
    ASSERT_TRUE(end.has_value());
    EXPECT_EQ(end->result, SliceLogins::Result::Success);
    EXPECT_EQ(end->eap, eap(3, 9));
    EXPECT_TRUE(holds(aaa.datagram, {24, 4, 7, 7})) << "the State does not come back";
    EXPECT_TRUE(holds(aaa.datagram, user_name));
    EXPECT_FALSE(holds(aaa.datagram, slice));

    // It is over: the same step again finds nothing.
    EXPECT_EQ(logins.go_on(asked->id, "msisdn-9997000001", kSlice, eap(2, 9, {4, 2})).error(),
              SliceLogins::Refusal::NoSuchLogin);
}

TEST(Nssaaf, NothingButAFinishedCheckIsASuccess) {
    Exchange aaa;
    SliceLogins logins(settings({aaa.server.port}));
    for (const auto code : {radius::kAccessAccept, radius::kAccessReject}) {
        auto serving = aaa.serve(code, eap(code == radius::kAccessAccept ? 3 : 4, 1));
        const auto step = logins.begin("msisdn-1", kSlice, kIdentity);
        serving.join();
        ASSERT_TRUE(step.has_value());
        EXPECT_EQ(step->result, SliceLogins::Result::Failure);
        EXPECT_EQ(step->eap, eap(4, 1));
    }
    const radius::SliceId other{.sst = 2, .sd = std::nullopt};
    EXPECT_EQ(logins.begin("msisdn-1", other, kIdentity).error(),
              SliceLogins::Refusal::SliceNotServed);
    EXPECT_EQ(logins.begin("msisdn-1", kSlice, {1, 2, 3}).error(), SliceLogins::Refusal::NotEap);

    // Another UE or slice does not go on with a login.
    const auto asked = logins.begin("msisdn-1", kSlice, {});
    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(logins.go_on(asked->id, "msisdn-2", kSlice, kIdentity).error(),
              SliceLogins::Refusal::NoSuchLogin);
    EXPECT_EQ(logins.go_on(asked->id, "msisdn-1", other, kIdentity).error(),
              SliceLogins::Refusal::NoSuchLogin);
}

TEST(Nssaaf, TheNextServerIsAskedAndASilentOneIsNamed) {
    std::uint16_t nobody = 0;
    {
        const Udp closed;
        nobody = closed.port;
    }
    Exchange aaa;
    SliceLogins logins(settings({nobody, aaa.server.port}, std::chrono::milliseconds(300)));
    auto serving = aaa.serve(radius::kAccessChallenge, eap(1, 9, {4, 1}));
    const auto step = logins.begin("msisdn-1", kSlice, kIdentity);
    serving.join();
    ASSERT_TRUE(step.has_value());
    EXPECT_EQ(step->result, SliceLogins::Result::Goes_On);

    SliceLogins unreachable(settings({nobody}, std::chrono::milliseconds(150)));
    EXPECT_EQ(unreachable.begin("msisdn-1", kSlice, kIdentity).error(),
              SliceLogins::Refusal::Unreachable);
    Udp silent;
    SliceLogins unanswered(settings({silent.port}, std::chrono::milliseconds(150)));
    EXPECT_EQ(unanswered.begin("msisdn-1", kSlice, kIdentity).error(),
              SliceLogins::Refusal::NoAnswer);
    const auto first = silent.receive();
    EXPECT_FALSE(first.empty());
    EXPECT_EQ(first, silent.receive()) << "RFC 2865 2.5: sent again as it is";
}

TEST(Nssaaf, AnAnswerMadeWithAnotherSecretCountsForNothing) {
    Udp server;
    SliceLogins logins(settings({server.port}, std::chrono::milliseconds(150)));
    std::thread serving([&] {
        for (int i = 0; i < 2; ++i) {
            const auto request = radius::parse_request(server.receive(), kSecret);
            if (request.has_value()) {
                server.answer(radius::answer(*request,
                                             {.code = radius::kAccessChallenge,
                                              .eap = eap(1, 9, {4, 1}),
                                              .state = {},
                                              .recv_key = {},
                                              .send_key = {}},
                                             Bytes{'x'}));
            }
        }
    });
    EXPECT_EQ(logins.begin("msisdn-1", kSlice, kIdentity).error(), SliceLogins::Refusal::NoAnswer);
    serving.join();
}

TEST(Nssaaf, LoginsAreBoundedAndEnd) {
    auto small = settings({1});
    small.most = 1;
    small.keep = std::chrono::seconds(1);
    SliceLogins logins(small);
    const auto one = logins.begin("msisdn-1", kSlice, {});
    ASSERT_TRUE(one.has_value());
    EXPECT_EQ(logins.begin("msisdn-2", kSlice, {}).error(), SliceLogins::Refusal::TooMany);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    EXPECT_EQ(logins.go_on(one->id, "msisdn-1", kSlice, kIdentity).error(),
              SliceLogins::Refusal::NoSuchLogin);
    EXPECT_TRUE(logins.begin("msisdn-2", kSlice, {}).has_value());
}

TEST(Nssaaf, AnAaaServerTakesASliceBack) {
    std::mutex mutex; // the callback runs in another thread
    std::vector<std::pair<std::string, radius::SliceId>> all;
    std::optional<std::uint32_t> error;
    const auto taken_so_far = [&] {
        const std::lock_guard lock(mutex);
        return all;
    };
    const auto answer_with = [&](std::optional<std::uint32_t> cause) {
        const std::lock_guard lock(mutex);
        error = cause;
    };
    std::uint16_t port = 0;
    {
        const Udp free;
        port = free.port;
    }
    const nssaaf::Withdrawals withdrawals(
        "127.0.0.1",
        port,
        settings({1812}).slices,
        [&](const std::string& gpsi, const radius::SliceId& slice) {
            const std::lock_guard lock(mutex);
            all.emplace_back(gpsi, slice);
            return error;
        });
    Udp aaa;
    const auto now =
        static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count());
    radius::DisconnectRequest request;
    request.identifier = 5;
    request.calling_station = "9997000001";
    request.slice = kSlice;
    request.event_timestamp = now;
    const auto ask = [&](const Bytes& secret) {
        aaa.send_to(port, radius::disconnect_request(request, secret));
        return aaa.receive();
    };
    const auto ack = ask(kSecret);
    ASSERT_GE(ack.size(), 20U);
    EXPECT_EQ(ack[0], radius::kDisconnectAck);
    EXPECT_EQ(ack[1], 5);
    auto taken = taken_so_far();
    ASSERT_EQ(taken.size(), 1U);
    EXPECT_EQ(taken[0].first, "msisdn-9997000001");
    EXPECT_EQ(taken[0].second, kSlice);

    // RFC 5176 2.3: the same request again gets the same answer and is not done twice.
    EXPECT_EQ(ask(kSecret), ack);
    EXPECT_EQ(taken_so_far().size(), 1U);

    // Without the slice it is the only one of that server; by its external identifier.
    request.slice.reset();
    request.calling_station.clear();
    request.external_identifier = "bob@example.com";
    EXPECT_EQ(ask(kSecret).at(0), radius::kDisconnectAck);
    taken = taken_so_far();
    ASSERT_EQ(taken.size(), 2U);
    EXPECT_EQ(taken[1].first, "extid-bob@example.com");
    EXPECT_EQ(taken[1].second, kSlice);

    // Error-Cause, RFC 5176 3.5.
    const auto refused_with = [](const Bytes& nak, std::uint8_t high, std::uint8_t low) {
        return nak.size() >= 20 && nak[0] == radius::kDisconnectNak &&
               holds(nak, {101, 6, 0, 0, high, low});
    };
    request.identifier = 6;
    answer_with(nssaaf::kResourcesUnavailable);
    EXPECT_TRUE(refused_with(ask(kSecret), 1, 250));
    answer_with(std::nullopt);
    request.external_identifier.clear();
    EXPECT_TRUE(refused_with(ask(kSecret), 1, 146)) << "names no UE";
    request.external_identifier = "bob@example.com";
    request.slice = radius::SliceId{.sst = 3, .sd = std::nullopt};
    EXPECT_TRUE(refused_with(ask(kSecret), 1, 245)) << "not a slice of that server";
    EXPECT_EQ(taken_so_far().size(), 3U);

    // Another secret, and one from long ago: no answer at all.
    request.slice = kSlice;
    EXPECT_TRUE(ask({'x'}).empty());
    request.event_timestamp = now - 1000;
    EXPECT_TRUE(ask(kSecret).empty());
    EXPECT_EQ(taken_so_far().size(), 3U);
}

// ADR-0908: the primary authentication of a phone with its credentials holder (TS 33.501
// I.2.2.2.2).
namespace {

constexpr const char* kSupi = "nai-bob@example.com";
constexpr const char* kAnonymous = "nai-anonymous@example.com";

SliceLogins::Settings realm(std::uint16_t port) {
    auto out = settings({});
    out.realms = {{.realm = "example.com",
                   .servers = {{.host = "127.0.0.1", .port = port, .secret = kSecret}}}};
    return out;
}

// The end of a login with `supi`: the Accept has these keys and this name.
SliceLogins::Step accepted(const std::string& supi,
                           const Bytes& recv_key,
                           const Bytes& send_key,
                           const std::string& user_name) {
    Exchange aaa;
    SliceLogins logins(realm(aaa.server.port));
    auto serving = aaa.serve(radius::kAccessChallenge, eap(1, 9, {25, 1}), {7});
    const auto begun = logins.begin_primary(supi, {});
    serving.join();
    if (!begun.has_value() || begun->result != SliceLogins::Result::Goes_On) {
        ADD_FAILURE() << "the login does not begin";
        return {};
    }
    serving = std::thread([&] {
        const auto request = radius::parse_request(aaa.server.receive(), kSecret);
        if (request.has_value()) {
            aaa.server.answer(radius::answer(*request,
                                             {.code = radius::kAccessAccept,
                                              .eap = eap(3, 9),
                                              .state = {},
                                              .recv_key = recv_key,
                                              .send_key = send_key,
                                              .user_name = user_name},
                                             kSecret));
        }
    });
    const auto step = logins.go_on_primary(begun->id, supi, eap(2, 9, {25, 1}));
    serving.join();
    return step.value_or(SliceLogins::Step{});
}

} // namespace

TEST(NssaafPrimary, TheServerOfTheRealmIsAskedWithTheIdentityOfTheSupi) {
    Exchange aaa;
    SliceLogins logins(realm(aaa.server.port));
    auto serving = aaa.serve(radius::kAccessChallenge, eap(1, 9, {13, 0x20}), {7});
    const auto step = logins.begin_primary(kSupi, {});
    serving.join();
    ASSERT_TRUE(step.has_value());
    EXPECT_EQ(step->eap, eap(1, 9, {13, 0x20}));
    ASSERT_TRUE(aaa.request.has_value());
    EXPECT_EQ(aaa.request->user_name, "bob@example.com");
    const std::string nai = "bob@example.com";
    Bytes identity{1};
    identity.insert(identity.end(), nai.begin(), nai.end());
    EXPECT_EQ(aaa.request->eap, eap(2, 0, identity));
    EXPECT_FALSE(holds(aaa.datagram, {0, 0, 0x28, 0xAF})) << "nothing of a slice";
}

TEST(NssaafPrimary, AnotherRealmHasNoServer) {
    SliceLogins logins(realm(1));
    for (const char* supi : {"nai-bob@example.org", "nai-bob", "imsi-999700000000001"}) {
        const auto step = logins.begin_primary(supi, {});
        ASSERT_FALSE(step.has_value()) << supi;
        EXPECT_EQ(step.error(), SliceLogins::Refusal::RealmNotServed);
    }
}

TEST(NssaafPrimary, ASuccessBringsTheWholeMskAndTheName) {
    const Bytes first(32, 0xA1), second(32, 0xB2);
    auto msk = first;
    msk.insert(msk.end(), second.begin(), second.end());
    const auto known = accepted(kSupi, first, second, "");
    EXPECT_EQ(known.result, SliceLogins::Result::Success);
    EXPECT_EQ(known.msk, msk);
    EXPECT_EQ(known.supi, kSupi);
    const auto anonymous = accepted(kAnonymous, first, second, "alice@example.com");
    EXPECT_EQ(anonymous.result, SliceLogins::Result::Success);
    EXPECT_EQ(anonymous.supi, "nai-alice@example.com");
}

TEST(NssaafPrimary, AnAcceptThatProvesNothingIsAFailure) {
    const Bytes key(32, 0xA1);
    struct Case {
        const char* what;
        const char* supi;
        Bytes second;
        const char* name;
    };
    for (const auto& c : {Case{"half an MSK", kSupi, Bytes(16, 1), ""},
                          Case{"somebody else", kSupi, key, "eve@example.com"},
                          Case{"still nobody", kAnonymous, key, ""},
                          Case{"still anonymous", kAnonymous, key, "anonymous@example.com"},
                          Case{"another realm", kAnonymous, key, "alice@example.org"}}) {
        const auto step = accepted(c.supi, key, c.second, c.name);
        EXPECT_EQ(step.result, SliceLogins::Result::Failure) << c.what;
        EXPECT_EQ(step.eap, eap(4, 9)) << c.what;
        EXPECT_TRUE(step.msk.empty()) << c.what;
    }
}
