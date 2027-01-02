// ADR-0857: scripts/e2e-voice/seed_bundles.py against the real product-catalog, provisioning,
// subscriber-management, udr and nrf: the bundles exist, 200 customers are onboarded through the
// order API, each has the bundle meant for them, and families share one balance.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <pqxx/pqxx>
#include <sstream>
#include <string>
#include <unistd.h>

#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

std::string env_or(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return v != nullptr ? v : fallback;
}

std::string charging_url() {
    return env_or("TEST_POSTGRES_URL", "postgresql://postgres@127.0.0.1:5434/charging");
}

// Runs the script; what it printed, and its exit code in `code`.
std::string seed(const std::string& arguments, int& code) {
    const auto command =
        "cd " SOURCE_DIR " && python3 scripts/e2e-voice/seed_bundles.py " + arguments + " 2>&1";
    std::string out;
    FILE* pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) {
        code = -1;
        return out;
    }
    char chunk[4096];
    while (const auto n = std::fread(chunk, 1, sizeof chunk, pipe)) {
        out.append(chunk, n);
    }
    code = ::pclose(pipe);
    return out;
}

} // namespace

TEST(SeedBundles, EveryCustomerGetsTheirBundleThroughTheRealBss) {
    const auto dir =
        std::filesystem::path(::testing::TempDir()) / ("bundles-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const auto ids_file = (dir / "ids.json").string();
    ::setenv("CERT_DIR", CERTS_DIR, 1);
    ::setenv("SIM_K", "00112233445566778899aabbccddeeff", 1); // test values
    ::setenv("SIM_OPC", "ffeeddccbbaa99887766554433221100", 1);

    // The PostgreSQL of a test has 100 connections.
    ::setenv("PRODUCT_CATALOG_DB_POOL_SIZE", "4", 1);
    ::setenv("BALANCE_MANAGEMENT_DB_POOL_SIZE", "8", 1);
    nf_test::SpawnedProcess nrf(NRF_PATH);
    nf_test::wait_tcp_listening(7777);
    nf_test::SpawnedProcess udr(UDR_PATH);
    nf_test::wait_tcp_listening(7781);
    nf_test::SpawnedProcess catalog(PRODUCT_CATALOG_PATH);
    nf_test::wait_tcp_listening(7785);
    // The database of this test: it need not be where the settings of config/ have it.
    ::setenv("SUBSCRIBER_MANAGEMENT_DATABASE_URL", charging_url().c_str(), 1);
    ::setenv("BALANCE_MANAGEMENT_DATABASE_URL", charging_url().c_str(), 1);
    nf_test::SpawnedProcess subscribers(SUBSCRIBER_MANAGEMENT_PATH);
    nf_test::wait_tcp_listening(7787);
    nf_test::SpawnedProcess balances(BALANCE_MANAGEMENT_PATH);
    nf_test::wait_tcp_listening(7786);

    int code = 0;
    auto out = seed("catalog --out " + ids_file, code);
    ASSERT_EQ(code, 0) << out;
    // New numbers in each run: the databases may outlive a run.
    const auto first =
        999700100000000ULL + static_cast<unsigned long long>(::getpid() % 100000) * 1000;
    const auto numbers = " --first-imsi " + std::to_string(first) + " --first-msisdn " +
                         std::to_string(first - 900000000000000ULL) + " --count 200";
    out = seed("settings --ids " + ids_file + " --config-dir " + dir.string() + numbers, code);
    ASSERT_EQ(code, 0) << out;
    ::setenv("PROVISIONING_CONFIG_FILE", (dir / "provisioning.json").c_str(), 1);
    nf_test::SpawnedProcess provisioning(PROVISIONING_PATH);
    ::unsetenv("PROVISIONING_CONFIG_FILE");
    nf_test::wait_tcp_listening(7802);

    const auto range = " --first-imsi " + std::to_string(first) + " --count 200";
    const auto start = std::chrono::steady_clock::now();
    out = seed("customers --ids " + ids_file + range + " --first-msisdn " +
                   std::to_string(first - 900000000000000ULL),
               code);
    ASSERT_EQ(code, 0) << out;
    std::printf("200 customers in %.1f s\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());

    std::ifstream ids_in(ids_file);
    const auto ids = json::parse(ids_in);
    std::map<std::string, std::string> key_of;
    for (const auto& [key, id] : ids.items()) {
        key_of[id.get<std::string>()] = key;
    }
    http2::Client client{{.cert_path = CERTS_DIR "/hello-nf/cert.pem",
                          .key_path = CERTS_DIR "/hello-nf/key.pem",
                          .ca_path = CERTS_DIR "/ca/ca.crt",
                          .verify = {}}};
    nf_test::register_test_af();
    nf_test::attach_test_tokens(client);
    const auto get = [&](const std::string& url) {
        http2::ClientRequest req;
        req.method = "GET";
        req.url = url;
        const auto r = client.send(req);
        return r && r->status == 200 ? json::parse(r->body) : json(r ? r->body : r.error());
    };
    std::map<std::string, int> customers;
    for (unsigned i = 0; i < 200; ++i) {
        const auto s = get("https://127.0.0.1:7787" SUBSCRIBERS_ROOT "/subscriber/by-supi/imsi-" +
                           std::to_string(first + i));
        ASSERT_TRUE(s.is_object()) << i << " " << s.dump();
        ASSERT_EQ(s.at("productSubscriptions").size(), 1U) << s.dump();
        ++customers[key_of[s.at("productSubscriptions").at(0).at("productOfferingId")] + " " +
                    s.at("chargingMode").get<std::string>()];
    }
    EXPECT_EQ(customers,
              (std::map<std::string, int>{{"data-10gb PREPAID", 20},
                                          {"combo PREPAID", 24},
                                          {"sms-1000 PREPAID", 8},
                                          {"minutes-100 PREPAID", 12},
                                          {"family PREPAID", 16},
                                          {"speed-steps PREPAID", 20},
                                          {"business-combo POSTPAID", 32},
                                          {"business-shared PREPAID", 40},
                                          {"business-slice POSTPAID", 14},
                                          {"business-roaming POSTPAID", 14}}));

    // Only the bundle with speed steps has the spending counter.
    const auto counter_of = [&](unsigned i) {
        return get("https://127.0.0.1:7781/nudr-dr/v2/policy-data/ues/imsi-" +
                   std::to_string(first + i) + "/sm-data")
                   .dump()
                   .find("speed-limit") != std::string::npos;
    };
    EXPECT_TRUE(counter_of(45)); // 10 + 12 + 4 + 6 + 8 customers come before it
    EXPECT_FALSE(counter_of(0));

    // Families of four and departments of ten: applying it twice changes nothing.
    pqxx::connection db(charging_url());
    out = seed("shared-balances" + range, code);
    ASSERT_EQ(code, 0) << out;
    for (int i = 0; i < 2; ++i) {
        pqxx::nontransaction(db).exec(out);
    }
    pqxx::nontransaction q(db);
    const auto shared =
        q.exec("SELECT count(DISTINCT b.id), count(*) FROM balance_mgmt.bucket b JOIN "
               "balance_mgmt.bucket_related_party p ON p.bucket_id = b.id WHERE "
               "b.is_shared AND b.id LIKE $1",
               pqxx::params{"shared-imsi-" + std::to_string(first / 1000) + "%"});
    EXPECT_EQ(shared[0][0].as<int>(), 8);
    EXPECT_EQ(shared[0][1].as<int>(), 56);
    std::filesystem::remove_all(dir);
}
