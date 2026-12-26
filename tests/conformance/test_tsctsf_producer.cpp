// ADR-0902: which producer of an NRF answer (TS 29.510 SearchResult) the TSCTSF uses.

#include "../../nfs/tsctsf/src/producer.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

json profile(const char* ip, int priority, const char* status, const char* service) {
    return {{"nfStatus", status},
            {"priority", priority},
            {"ipv4Addresses", json::array({ip})},
            {"nfServiceList",
             {{"1",
               {{"serviceName", service},
                {"scheme", "https"},
                {"nfServiceStatus", "REGISTERED"},
                {"ipEndPoints", json::array({{{"port", 7789}}})}}}}}};
}

TEST(TsctsfProducer, TheOneWithTheLowestPriorityComesFirst) {
    const json answer{{"validityPeriod", 60},
                      {"nfInstances",
                       json::array({profile("10.0.0.1", 5, "REGISTERED", "nbsf-management"),
                                    profile("10.0.0.2", 1, "REGISTERED", "nbsf-management"),
                                    profile("10.0.0.3", 0, "SUSPENDED", "nbsf-management"),
                                    profile("10.0.0.4", 0, "REGISTERED", "another-service")})}};
    EXPECT_EQ(tsctsf::api_roots(answer, "nbsf-management"),
              (std::vector<std::string>{"https://10.0.0.2:7789", "https://10.0.0.1:7789"}));
    EXPECT_TRUE(tsctsf::api_roots(json::object(), "nbsf-management").empty());
}

} // namespace
