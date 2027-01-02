// The MBSTF at work (ADR-1098): TS 26.517 V19 6 and 7, RFC 3926, RFC 3451. The receiver here reads
// the octets itself, so it does not share a fault with the sender.

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "distribution.hpp"
#include "flute.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using mbstf::Distribution;
using mbstf::Fetched;
using mbstf::flute::Octets;
using nlohmann::json;

Octets content_of(std::size_t length, std::uint8_t start) {
    Octets out(length);
    std::iota(out.begin(), out.end(), start);
    return out;
}
std::uint32_t number(const Octets& in, std::size_t at, int octets) {
    std::uint32_t out = 0;
    for (int i = 0; i < octets; ++i) {
        out = (out << 8U) | in.at(at + static_cast<std::size_t>(i));
    }
    return out;
}
// 0 when a checksum over these octets is right.
std::uint16_t check(const Octets& in, std::size_t from, std::uint32_t sum = 0) {
    for (std::size_t i = from; i < in.size(); ++i) {
        sum += static_cast<std::uint32_t>(in[i]) << ((i - from) % 2 == 0 ? 8U : 0U);
    }
    while ((sum >> 16U) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16U);
    }
    return static_cast<std::uint16_t>(~sum);
}

class Socket {
public:
    explicit Socket(const char* ip, std::uint16_t port = 0)
        : socket_(::socket(AF_INET, SOCK_DGRAM, 0)) {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(port);
        ::inet_pton(AF_INET, ip, &at.sin_addr);
        EXPECT_EQ(::bind(socket_, reinterpret_cast<sockaddr*>(&at), sizeof at), 0);
        socklen_t size = sizeof at;
        ::getsockname(socket_, reinterpret_cast<sockaddr*>(&at), &size);
        this->port = ntohs(at.sin_port);
        const int room = 4 * 1024 * 1024;
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
    }
    ~Socket() { ::close(socket_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    void send(const Octets& packet, std::uint16_t to) const {
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_port = htons(to);
        ::inet_pton(AF_INET, "127.0.0.1", &at.sin_addr);
        ::sendto(
            socket_, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&at), sizeof at);
    }
    Octets hear(std::chrono::milliseconds longest) const {
        const timeval wait{.tv_sec = longest.count() / 1000,
                           .tv_usec = (longest.count() % 1000) * 1000};
        ::setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        Octets out(65536);
        const auto size = ::recv(socket_, out.data(), out.size(), 0);
        out.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
        return out;
    }
    std::uint16_t port = 0;

private:
    int socket_;
};

// What a phone gets of a session with files.
struct Phone {
    struct One {
        std::map<std::uint32_t, Octets> parts; // by block and symbol
        int closed = 0;
    };
    std::map<std::uint32_t, One> objects;                      // by TOI
    std::vector<std::pair<std::uint32_t, std::string>> tables; // instances, as they came
    std::set<std::uint32_t> sessions;

    void take(const Octets& ip) {
        ASSERT_GE(ip.size(), 48U);
        EXPECT_EQ(ip[0], 0x45);
        EXPECT_EQ(number(ip, 2, 2), ip.size());
        EXPECT_EQ(check(Octets(ip.begin(), ip.begin() + 20), 0), 0);
        EXPECT_EQ(number(ip, 12, 4), 0x0A000001U); // 10.0.0.1
        EXPECT_EQ(number(ip, 16, 4), 0xE8000001U); // 232.0.0.1
        EXPECT_EQ(number(ip, 22, 2), 5005U);
        EXPECT_EQ(number(ip, 24, 2), ip.size() - 20);
        EXPECT_EQ(check(ip, 12, 17U + number(ip, 24, 2)), 0) << "UDP with its pseudo header";
        const Octets lct(ip.begin() + 28, ip.end());
        EXPECT_EQ(lct[0], 0x10);
        EXPECT_EQ(lct[1] & 0xFEU, 0xA0U) << "TSI and TOI of 32 bits each";
        EXPECT_EQ(lct[3], 0) << "FEC Encoding ID 0";
        sessions.insert(number(lct, 8, 4));
        const auto toi = number(lct, 12, 4);
        const std::size_t header = lct[2] * 4U;
        if (toi == 0) {
            ASSERT_EQ(header, 36U);
            EXPECT_EQ(lct[16], 192);
            EXPECT_EQ(lct[17] >> 4U, 1) << "FLUTE version 1";
            EXPECT_EQ(lct[20], 64);
            EXPECT_EQ(lct[21], 4);
            const auto instance = number(lct, 16, 4) & 0xFFFFFU;
            if (tables.empty() || tables.back().first != instance) {
                tables.emplace_back(instance, "");
            }
            // In order here; a symbol again is the same table again.
            auto& table = tables.back().second;
            if (number(lct, header, 4) * 400U == table.size()) {
                table.append(lct.begin() + static_cast<long>(header) + 4, lct.end());
            }
            return;
        }
        EXPECT_EQ(header, 16U);
        auto& one = objects[toi];
        one.parts[number(lct, header, 4)] =
            Octets(lct.begin() + static_cast<long>(header) + 4, lct.end());
        one.closed += lct[1] & 1;
    }
    Octets whole(std::uint32_t toi) const {
        Octets out;
        for (const auto& [at, part] : objects.at(toi).parts) {
            out.insert(out.end(), part.begin(), part.end());
        }
        return out;
    }
    // The TOI that the last table gives to a URL.
    std::uint32_t toi_of(const std::string& url) const {
        for (auto it = tables.rbegin(); it != tables.rend(); ++it) {
            const auto at = it->second.find("Content-Location=\"" + url + "\"");
            if (at != std::string::npos) {
                const auto toi = it->second.rfind("TOI=\"", at);
                return static_cast<std::uint32_t>(std::stoul(it->second.substr(toi + 5)));
            }
        }
        return 0;
    }
    void listen(const Socket& upf, std::chrono::milliseconds longest) {
        for (const auto until = std::chrono::steady_clock::now() + longest;
             std::chrono::steady_clock::now() < until;) {
            if (const auto packet = upf.hear(100ms); !packet.empty()) {
                take(packet);
            }
        }
    }
};

Distribution::Settings settings() {
    return {.own = {127, 0, 0, 1},
            .symbol_length = 400,
            .carousel = 300ms,
            .silent = 1s,
            .fetch_again = 1s};
}
json session(std::uint16_t upf, const json& more, const std::string& state = "ACTIVE") {
    json out{{"distSessionId", "one"},
             {"distSessionState", state},
             {"mbUpfTunAddr", {{"ipv4Addr", "127.0.0.1"}, {"portNumber", upf}}},
             {"mbr", "100 Mbps"},
             {"upTrafficFlowInfo",
              {{"destIpAddr", {{"ipv4Addr", "232.0.0.1"}}},
               {"srcIpAddr", {{"ipv4Addr", "10.0.0.1"}}},
               {"portNumber", 5005},
               {"transportSessionId", 77}}}};
    out.update(more);
    return out;
}
json files(const std::string& mode, const std::string& method, const json& urls = json()) {
    json data{{"objDistributionOperatingMode", mode},
              {"objAcquisitionMethod", method},
              {"objIngestBaseUrl", "https://studio/in/"},
              {"objDistributionBaseUrl", "http://phone/"}};
    if (!urls.is_null()) {
        data["objAcquisitionIdsPull"] = urls;
    }
    return {{"objDistributionData", data}};
}
json packets(const std::string& mode, std::uint16_t from) {
    json data{{"pktDistributionOperatingMode", mode},
              {"mbStfIngestAddr",
               {{"afEgressTunAddr", {{"ipv4Addr", "127.0.0.1"}, {"portNumber", from}}}}}};
    if (mode == "PACKET_PROXY") {
        data["pktIngestMethod"] = "UNICAST";
    }
    return {{"pktDistributionData", data}};
}

struct Studio {
    std::mutex mutex;
    std::map<std::string, Fetched> has;
    std::vector<std::string> events;
    Distribution::Fetch fetch() {
        return [this](const std::string& url) -> std::optional<Fetched> {
            const std::lock_guard lock(mutex);
            const auto it = has.find(url);
            return it != has.end() ? std::optional(it->second) : std::nullopt;
        };
    }
    Distribution::Tell tell() {
        return [this](const std::string& event) {
            const std::lock_guard lock(mutex);
            events.push_back(event);
        };
    }
    void put(const std::string& url, Octets content, const std::string& type = "") {
        const std::lock_guard lock(mutex);
        has[url] = {.content = std::move(content), .type = type, .etag = ""};
    }
    std::vector<std::string> heard() {
        const std::lock_guard lock(mutex);
        return events;
    }
};
Octets octets_of(const json& in) {
    const auto text = in.dump();
    return {text.begin(), text.end()};
}

// RFC 3926 5.1.2.3.
TEST(MbstfFlute, CutsAnObjectIntoEqualBlocks) {
    using mbstf::flute::blocks_of;
    const auto ten = blocks_of(10 * 100 - 1, 100, 4);
    EXPECT_EQ(ten.symbols, 10U);
    EXPECT_EQ(ten.count, 3U);
    EXPECT_EQ(ten.large_count, 1U);
    EXPECT_EQ(ten.large, 4U);
    EXPECT_EQ(ten.small, 3U);
    const auto even = blocks_of(800, 100, 4);
    EXPECT_EQ(even.count, 2U);
    EXPECT_EQ(even.large_count, 0U);
    EXPECT_EQ(even.small, 4U);

    // 1,500 symbols are two blocks of 750.
    const auto content = content_of(1500, 0);
    mbstf::flute::Packets packets(7, 9, content, 1);
    std::vector<std::uint32_t> at;
    while (!packets.done()) {
        at.push_back(number(packets.next(), 16, 4));
    }
    ASSERT_EQ(at.size(), 1500U);
    EXPECT_EQ(at[749], 749U);
    EXPECT_EQ(at[750], 1U << 16U);
    EXPECT_EQ(at[1499], (1U << 16U) | 749U);
}

TEST(MbstfFlute, TheTableIsWholeXml) {
    const auto text = mbstf::flute::file_table({{.toi = 3,
                                                 .location = "http://a/?b=1&c=\"2\"",
                                                 .type = "text/html",
                                                 .etag = "\"v1\"",
                                                 .length = 5}},
                                               0,
                                               1300,
                                               false);
    EXPECT_NE(text.find("Expires=\"2208988800\""), std::string::npos) << "seconds since 1900";
    EXPECT_NE(text.find("Content-Location=\"http://a/?b=1&amp;c=&quot;2&quot;\""),
              std::string::npos);
    EXPECT_NE(text.find("<schemaVersion>3</schemaVersion>"), std::string::npos);
}

TEST(MbstfDistribution, EachFileIsSentOnce) {
    const Socket upf("127.0.0.1");
    Studio studio;
    studio.put("https://studio/in/news.html", content_of(5000, 1), "text/html");
    studio.put("https://studio/in/empty", {});
    Distribution one(
        session(upf.port, files("SINGLE", "PULL", {"news.html", "empty"}), "ESTABLISHED"),
        settings(),
        0,
        studio.fetch(),
        studio.tell());
    Phone phone;
    phone.listen(upf, 500ms);
    EXPECT_TRUE(phone.objects.empty()) << "nothing before it is active";
    EXPECT_EQ(studio.heard(), std::vector<std::string>{"DATA_INGEST_SESSION_ESTABLISHED"});

    one.change(session(upf.port, files("SINGLE", "PULL", {"news.html", "empty"})));
    phone.listen(upf, 1500ms);
    EXPECT_EQ(phone.sessions, std::set<std::uint32_t>{77});
    EXPECT_EQ(phone.objects.size(), 2U);
    const auto news = phone.toi_of("http://phone/news.html");
    ASSERT_TRUE(phone.objects.contains(news));
    EXPECT_EQ(phone.whole(news), content_of(5000, 1));
    EXPECT_EQ(phone.objects.at(news).closed, 1) << "once";
    EXPECT_TRUE(phone.whole(phone.toi_of("http://phone/empty")).empty());
}

TEST(MbstfDistribution, ACarouselTurnsAndTakesANewVersion) {
    const Socket upf("127.0.0.1");
    Studio studio;
    studio.put("https://studio/in/list",
               octets_of({{"objects",
                           json::array({{{"locator", "https://studio/in/a"},
                                         {"repetitionInterval", 200},
                                         {"keepUpdatedInterval", 1}}})}}));
    Distribution one(session(upf.port, files("CAROUSEL", "PULL", json::array({"list"}))),
                     settings(),
                     0,
                     studio.fetch(),
                     studio.tell());
    Phone phone;
    phone.listen(upf, 300ms);
    EXPECT_EQ(studio.heard(), std::vector<std::string>{"DATA_INGEST_FAILURE"}) << "a is not there";
    studio.put("https://studio/in/a", content_of(1000, 1));
    phone.listen(upf, 2500ms);
    const auto old = phone.toi_of("http://phone/a");
    ASSERT_TRUE(phone.objects.contains(old));
    EXPECT_GE(phone.objects.at(old).closed, 4);
    EXPECT_EQ(phone.whole(old), content_of(1000, 1));
    studio.put("https://studio/in/a", content_of(900, 9));
    phone.listen(upf, 2000ms);
    EXPECT_EQ(phone.objects.size(), 2U) << "a new content is a new object";
    EXPECT_EQ(studio.heard().back(), "DATA_INGEST_SESSION_ESTABLISHED");
}

TEST(MbstfDistribution, AProviderPushes) {
    const Socket upf("127.0.0.1");
    Studio studio;
    Distribution one(
        session(upf.port, files("SINGLE", "PUSH")), settings(), 0, studio.fetch(), studio.tell());
    EXPECT_TRUE(
        one.push("alarm.txt", {.content = content_of(700, 3), .type = "text/plain", .etag = ""}));
    Phone phone;
    phone.listen(upf, 800ms);
    const auto toi = phone.toi_of("http://phone/alarm.txt");
    ASSERT_TRUE(phone.objects.contains(toi));
    EXPECT_EQ(phone.whole(toi), content_of(700, 3));
}

// TS 26.517 7.2.1.
TEST(MbstfDistribution, PacketsGoThroughOnlyFromTheirProvider) {
    const Socket upf("127.0.0.1");
    const Socket provider("127.0.0.1");
    const Socket stranger("127.0.0.1");
    Studio studio;
    Distribution one(session(upf.port, packets("PACKET_PROXY", provider.port)),
                     settings(),
                     0,
                     studio.fetch(),
                     studio.tell());
    ASSERT_GE(one.port(), 31000);
    stranger.send(content_of(100, 1), one.port());
    EXPECT_TRUE(upf.hear(300ms).empty());
    EXPECT_EQ(one.packets_dropped(), 1U);
    provider.send(content_of(101, 2), one.port());
    const auto got = upf.hear(1000ms);
    ASSERT_EQ(got.size(), 129U);
    EXPECT_EQ(number(got, 16, 4), 0xE8000001U);
    EXPECT_EQ(check(got, 12, 17U + number(got, 24, 2)), 0);
    EXPECT_EQ(Octets(got.begin() + 28, got.end()), content_of(101, 2));
    std::this_thread::sleep_for(1500ms);
    EXPECT_EQ(studio.heard(),
              (std::vector<std::string>{"DATA_INGEST_SESSION_ESTABLISHED", "DATA_INGEST_FAILURE"}))
        << "the provider is silent";

    one.change(session(upf.port, packets("PACKET_PROXY", provider.port), "DEACTIVATING"));
    provider.send(content_of(101, 2), one.port());
    EXPECT_TRUE(upf.hear(300ms).empty());

    // Whole IP packets stay as they are.
    Distribution other(session(upf.port, packets("PACKET_FORWARD_ONLY", provider.port)),
                       settings(),
                       one.port() + 1,
                       studio.fetch(),
                       studio.tell());
    EXPECT_EQ(other.port(), one.port() + 1);
    provider.send(got, other.port());
    EXPECT_EQ(upf.hear(1000ms), got);
    provider.send(content_of(30, 1), other.port());
    EXPECT_TRUE(upf.hear(300ms).empty()) << "that is no IP packet";
}

TEST(MbstfDistribution, KeepsToItsRate) {
    const Socket upf("127.0.0.1");
    Studio studio;
    studio.put("https://studio/in/film", content_of(100'000, 0));
    auto slow = session(upf.port, files("SINGLE", "PULL", {"film"}));
    slow["mbr"] = "1 Mbps"; // 100,000 octets and their headers need more than 0.8 s
    Distribution one(slow, settings(), 0, studio.fetch(), studio.tell());
    Phone phone;
    phone.listen(upf, 500ms);
    EXPECT_GT(one.octets_sent(), 40'000U);
    EXPECT_LT(one.octets_sent(), 75'000U);
    phone.listen(upf, 1000ms);
    EXPECT_EQ(phone.whole(phone.toi_of("http://phone/film")), content_of(100'000, 0));
}

TEST(MbstfDistribution, SaysWhatItCannotDo) {
    EXPECT_FALSE(Distribution::check(session(1, files("SINGLE", "PULL", {"a"}))).has_value());
    EXPECT_FALSE(Distribution::check(session(1, packets("PACKET_PROXY", 9))).has_value());
    EXPECT_TRUE(Distribution::check(session(1, files("STREAMING", "PULL", {"a"}))).has_value());
    EXPECT_TRUE(Distribution::check(session(1, files("CAROUSEL", "PULL", {"a", "b"}))).has_value());
    auto rate = session(1, files("SINGLE", "PULL", {"a"}));
    rate["mbr"] = "fast";
    EXPECT_TRUE(Distribution::check(rate).has_value());
    EXPECT_EQ(mbstf::bits_per_second("1.5 Mbps"), 1.5e6);
}

} // namespace
