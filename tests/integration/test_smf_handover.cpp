// ADR-0882: the SMF's handover module on its own: its settings, the N2 transfers it reads and
// writes (TS 38.413 9.3.4) and its delayed work.
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "handover.hpp"
#include "ngap_core/ngap_codec.hpp"

#include <gtest/gtest.h>

extern "C" {
#include <HandoverCommandTransfer.h>
#include <HandoverRequiredTransfer.h>
#include <QosFlowToBeForwardedItem.h>
#include <QosFlowToBeForwardedList.h>
}

namespace {

using namespace std::chrono_literals;
namespace ho = smf::handover;

TEST(SmfHandover, Settings) {
    const auto usual = ho::parse_settings(nlohmann::json::object());
    ASSERT_TRUE(usual.has_value());
    EXPECT_TRUE(usual->indirect_forwarding);
    EXPECT_EQ(usual->forwarding_release_milliseconds, 2000u);
    const auto own = ho::parse_settings(
        {{"handover", {{"indirect_forwarding", false}, {"forwarding_release_milliseconds", 500}}}});
    ASSERT_TRUE(own.has_value());
    EXPECT_FALSE(own->indirect_forwarding);
    EXPECT_EQ(own->forwarding_release_milliseconds, 500u);
    for (const auto& bad : {nlohmann::json{{"forwarding_release_milliseconds", 50}},
                            nlohmann::json{{"forwarding_release_milliseconds", "soon"}},
                            nlohmann::json{{"indirect_forwarding", 1}},
                            nlohmann::json(7)}) {
        EXPECT_FALSE(ho::parse_settings({{"handover", bad}}).has_value()) << bad;
    }
}

TEST(SmfHandover, DirectPath) {
    HandoverRequiredTransfer_t transfer{};
    const auto without = ngap::encode_value(&asn_DEF_HandoverRequiredTransfer, &transfer);
    EXPECT_EQ(ho::direct_path_available(without), false);
    DirectForwardingPathAvailability_t direct =
        DirectForwardingPathAvailability_direct_path_available;
    transfer.directForwardingPathAvailability = &direct;
    const auto with = ngap::encode_value(&asn_DEF_HandoverRequiredTransfer, &transfer);
    EXPECT_EQ(ho::direct_path_available(with), true);
    EXPECT_EQ(ho::direct_path_available({0xDE, 0xAD, 0xBE, 0xEF}), std::nullopt);
}

TEST(SmfHandover, CommandNamesTheTunnelAndTheFlows) {
    const auto bytes = ho::encode_command(ho::Tunnel{0x01020304, {10, 0, 0, 7}}, {1, 5});
    auto* command = static_cast<HandoverCommandTransfer_t*>(
        ngap::decode_value(&asn_DEF_HandoverCommandTransfer, bytes));
    ASSERT_NE(command, nullptr);
    ASSERT_NE(command->dLForwardingUP_TNLInformation, nullptr);
    ASSERT_NE(command->qosFlowToBeForwardedList, nullptr);
    ASSERT_EQ(command->qosFlowToBeForwardedList->list.count, 2);
    EXPECT_EQ(command->qosFlowToBeForwardedList->list.array[1]->qosFlowIdentifier, 5);
    ASN_STRUCT_FREE(asn_DEF_HandoverCommandTransfer, command);

    // Nothing to forward: neither of the two.
    const auto empty = ho::encode_command(std::nullopt, {1});
    ASSERT_FALSE(empty.empty());
    EXPECT_EQ(empty, ho::encode_command(ho::Tunnel{1, {10, 0, 0, 7}}, {}));
}

TEST(SmfHandover, LaterRunsInOrderAndDropsTheRest) {
    std::atomic<int> order = 0;
    std::atomic<int> first = 0;
    std::atomic<int> second = 0;
    std::atomic<bool> never = false;
    {
        ho::Later later;
        later.run_after(10s, [&] { never = true; });
        later.run_after(150ms, [&] { second = ++order; });
        later.run_after(50ms, [&] {
            first = ++order;
            throw std::runtime_error("a failure ends only this work");
        });
        std::this_thread::sleep_for(500ms);
    }
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 2);
    EXPECT_FALSE(never);
}

} // namespace
