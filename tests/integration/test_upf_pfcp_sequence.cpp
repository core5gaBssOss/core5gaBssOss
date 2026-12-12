// ADR-0759: the UPF's PFCP Sequence Number wraps within its 3 octets (TS 29.244 7.2.2.2,
// 7.2.2.3), as the SMF's does since ADR-0758.
#include <atomic>
#include <cstdint>
#include <set>
#include <thread>
#include <vector>

#include "pfcp_core/header.hpp"
#include "pfcp_sequence.hpp"

#include <gtest/gtest.h>

TEST(UpfPfcpSequence, CountsUpFromOne) {
    std::atomic<std::uint32_t> counter{1};
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 1U);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 2U);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 3U);
}

TEST(UpfPfcpSequence, WrapsFromTheLargestThreeOctetValueToOne) {
    std::atomic<std::uint32_t> counter{0xFFFFFE};
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 0xFFFFFEU);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 0xFFFFFFU);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 1U);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(counter), 2U);
}

TEST(UpfPfcpSequence, AnOutOfRangeCounterRestartsAtOne) {
    std::atomic<std::uint32_t> zero{0};
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(zero), 1U);
    std::atomic<std::uint32_t> too_big{0x1000000};
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(too_big), 1U);
    EXPECT_EQ(upf::allocate_pfcp_sequence_number(too_big), 2U);
}

TEST(UpfPfcpSequence, TheEncodedHeaderCarriesTheAllocatedValue) {
    std::atomic<std::uint32_t> counter{0xFFFFFF};
    for (const std::uint32_t expected : {0xFFFFFFU, 1U}) {
        pfcp_core::Header header;
        header.message_type = pfcp_core::MessageType::SessionReportRequest;
        header.has_seid = true;
        header.seid = 0x1122334455667788ULL;
        header.sequence_number = upf::allocate_pfcp_sequence_number(counter);
        const auto bytes = pfcp_core::encode_header(header, 0);
        std::size_t offset = 0;
        std::uint16_t ies_length = 0;
        const auto decoded = pfcp_core::decode_header(bytes, offset, ies_length);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded->sequence_number, expected);
    }
}

TEST(UpfPfcpSequence, ConcurrentCallersGetDistinctValuesAcrossTheWrap) {
    std::atomic<std::uint32_t> counter{0xFFFFFF - 999};
    constexpr int kThreads = 4;
    constexpr int kPerThread = 500;
    std::vector<std::vector<std::uint32_t>> got(kThreads);
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&counter, &got, t] {
                for (int i = 0; i < kPerThread; ++i) {
                    got[t].push_back(upf::allocate_pfcp_sequence_number(counter));
                }
            });
        }
    }
    std::set<std::uint32_t> all;
    for (const auto& v : got) {
        for (const auto s : v) {
            EXPECT_GE(s, 1U);
            EXPECT_LE(s, 0xFFFFFFU);
            all.insert(s);
        }
    }
    EXPECT_EQ(all.size(), static_cast<std::size_t>(kThreads * kPerThread));
}
