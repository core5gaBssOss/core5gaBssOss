// ADR-0881: the PCF's session bindings at the BSF, and UE addresses compared by value.
#include "sbi_core/ip_address.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bsf_bindings.hpp"
#include "media_policy.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using sbi_core::http2::ClientRequest;
using sbi_core::http2::ClientResponse;

// A BSF that can be away.
struct FakeBsf {
    std::atomic<int> status{0}; // 0: no connection
    std::mutex mutex;
    std::vector<std::string> log;

    pcf::BsfBindings::Send send() {
        return [this](ClientRequest req) -> tl::expected<ClientResponse, std::string> {
            const std::lock_guard lock(mutex);
            log.push_back(req.method + " " + req.url.substr(req.url.rfind('/') + 1));
            if (status == 0) {
                return tl::unexpected(std::string("connection refused"));
            }
            ClientResponse r;
            r.status = status;
            if (status == 201) {
                r.headers.emplace("location", "https://bsf/nbsf-management/v1/pcfBindings/b7");
            }
            return r;
        };
    }
    std::size_t requests() {
        const std::lock_guard lock(mutex);
        return log.size();
    }
};

bool soon(const std::function<bool()>& done) {
    for (int i = 0; i < 500 && !done(); ++i) {
        std::this_thread::sleep_for(10ms);
    }
    return done();
}

} // namespace

TEST(PcfBsfBindings, ABindingIsSentAgainUntilTheBsfHasIt) {
    FakeBsf bsf;
    pcf::BsfBindings bindings("https://bsf", 20ms, bsf.send());
    bindings.add("1", {{"supi", "imsi-1"}});
    EXPECT_EQ(bindings.waiting(), 1u);
    bsf.status = 503;
    const auto before = bsf.requests();
    ASSERT_TRUE(soon([&] { return bsf.requests() > before + 1; }));
    bsf.status = 201;
    ASSERT_TRUE(soon([&] { return bindings.waiting() == 0; }));
    const auto sent = bsf.requests();
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(bsf.requests(), sent) << "once is enough";
    bindings.remove("1");
    EXPECT_EQ(bsf.log.back(), "DELETE b7");
}

TEST(PcfBsfBindings, ARefusedBindingAndOneOfAnEndedSessionAreNotSentAgain) {
    FakeBsf bsf;
    pcf::BsfBindings bindings("https://bsf", 20ms, bsf.send());
    bsf.status = 403;
    bindings.add("1", {{"supi", "imsi-1"}});
    EXPECT_EQ(bindings.waiting(), 0u);
    bsf.status = 0;
    bindings.add("2", {{"supi", "imsi-2"}});
    bindings.remove("2");
    EXPECT_EQ(bindings.waiting(), 0u);
    std::this_thread::sleep_for(100ms);
    EXPECT_LE(bsf.requests(), 3u) << "at most the one that was already on its way";
}

TEST(SbiIpAddress, AddressesAreComparedByValue) {
    using sbi_core::ipv6_prefix_contains;
    using sbi_core::same_ip;
    EXPECT_TRUE(same_ip("2001:db8::7", "2001:0DB8:0:0::0007"));
    EXPECT_TRUE(same_ip("10.45.0.7", "10.45.0.7"));
    EXPECT_FALSE(same_ip("10.45.0.7", "10.45.0.8"));
    EXPECT_FALSE(same_ip("", ""));
    EXPECT_TRUE(ipv6_prefix_contains("2001:db8:45:1::/64", "2001:db8:45:1:a:b:c:d/128"));
    EXPECT_TRUE(ipv6_prefix_contains("2001:db8:44::/47", "2001:db8:45:1::1"));
    EXPECT_FALSE(ipv6_prefix_contains("2001:db8:45:1::/64", "2001:db8:45:2::1"));
    EXPECT_FALSE(ipv6_prefix_contains("2001:db8:45:1::/64", "2001:db8:45::/48")) << "wider";
    for (const char* bad : {"", "10.45.0.7", "2001:db8::1/129", "2001:db8::1/", "2001:db8::1/6x"}) {
        EXPECT_FALSE(ipv6_prefix_contains("::/0", bad)) << bad;
        EXPECT_FALSE(ipv6_prefix_contains(bad, "2001:db8::1")) << bad;
    }
}

TEST(PcfMediaPolicyIpv6, AFlowOfTheUesIpv6AddressIsWrittenForN4) {
    using pcf::media_policy::normalize_flow_description;
    const std::string down = "permit out 17 from 2001:db8:5::1 5004 to assigned 50000";
    EXPECT_EQ(normalize_flow_description(
                  "permit out 17 from 2001:db8:5::1 5004 to 2001:db8:45:1::7 50000",
                  "2001:db8:45:1:0:0:0:7"),
              down);
    EXPECT_EQ(
        normalize_flow_description("permit in 17 from 2001:db8:45:1::7 50000 to 2001:db8:5::1 5004",
                                   "2001:db8:45:1::7"),
        down);
}
