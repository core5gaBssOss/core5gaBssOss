#pragma once

// For the tests of nfs/seal: its services and users, a memory in the place of Valkey, a subscriber,
// and an application server that asks the real program.

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <sw/redis++/redis++.h>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"
#include "spawn_guard.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace seal_testing {

using nlohmann::json;
namespace http2 = sbi_core::http2;

struct Memory : nf_config::StateMap {
    void put(const std::string& key, const std::string& value) override { kept[key] = value; }
    void remove(const std::string& key) override { kept.erase(key); }
    std::vector<std::pair<std::string, std::string>> load() override {
        return {kept.begin(), kept.end()};
    }
    std::map<std::string, std::string> kept;
};

inline json user(const std::string& id) {
    return {{"valUserId", id}};
}
// The bus company has the service buses, the city has buses and trams.
inline json services_setting(const std::string& company, const std::string& city) {
    return {
        {{"id", "buses"},
         {"servers", {company, city}},
         {"users",
          {{{"val_user_id", "ann"}, {"val_ue_id", "bus-1"}, {"profile", "driver"}},
           {{"val_ue_id", "bus-2"}, {"service_information", "line 8"}}}}},
        {{"id", "trams"},
         {"servers", {city}},
         {"users", {{{"val_user_id", "ann"}, {"profile", "inspector"}}, {{"val_user_id", "bo"}}}}}};
}

// The same with the phones of two users: ann (the bus 1) and the bus 2.
inline const std::string kAnn = "msisdn-9997000001";
inline const std::string kBus = "msisdn-9997000002";
inline json services_with_phones(const std::string& company, const std::string& city) {
    auto out = services_setting(company, city);
    out[0]["users"][0]["gpsi"] = kAnn;
    out[0]["users"][1]["gpsi"] = kBus;
    return out;
}

inline json group(const std::string& id, json more = json::object()) {
    json out{{"valGroupId", id}, {"valGrpConf", "channel 4"}};
    out.update(more);
    return out;
}

// A subscriber that can be away.
struct Subscriber {
    bool take(const std::string& uri, const json& notification) {
        const std::lock_guard lock(mutex);
        if (away) {
            return false;
        }
        EXPECT_EQ(uri, "https://company/news");
        for (const auto& event : notification.at("eventDetails")) {
            heard.push_back(event);
        }
        ++notifications;
        return true;
    }
    bool has(std::size_t count) {
        return nf_test::wait_until_ready(
            [&] {
                const std::lock_guard lock(mutex);
                return heard.size() >= count;
            },
            std::chrono::seconds(5));
    }
    std::mutex mutex;
    bool away = false;
    int notifications = 0;
    std::vector<json> heard;
};

// A Valkey without groups of an earlier run; empty: there is none.
inline std::string clean_valkey() {
    const char* env = std::getenv("SEAL_REDIS_URL");
    const std::string url = env != nullptr ? env : "tcp://127.0.0.1:6379";
    try {
        sw::redis::Redis redis(url);
        std::vector<std::string> keys;
        redis.keys("seal-test*", std::back_inserter(keys));
        for (const auto& key : keys) {
            redis.del(key);
        }
    } catch (const std::exception&) {
        return "";
    }
    return url;
}

// A token of an application server, which is registered for it.
inline std::string token_of(const std::string& instance_id) {
    nf_test::register_test_nf(instance_id, "AF");
    http2::ClientRequest req;
    req.method = "POST";
    req.url = std::string(nf_test::kTestNrfBase) + "/oauth2/token";
    req.headers.emplace("content-type", "application/x-www-form-urlencoded");
    req.body = "grant_type=client_credentials&nfInstanceId=" + instance_id +
               "&scope=ss-gm%20ss-upr%20ss-vsd%20ss-events%20ss-vsac%20ss-lr%20ss-lair%20ss-lhie%"
               "20ss-nra%20ss-nrm%20ss-ipp%20ss-kpp%20ss-kir&targetNfType=AF";
    const auto resp = nf_test::test_af_client().send(req);
    return resp.has_value() && resp->status == 200
               ? json::parse(resp->body).at("access_token").get<std::string>()
               : "";
}

// Makes the seal programs started after this use these settings.
inline void settings_of_seal(const std::string& valkey,
                             const json& services,
                             const json& servers,
                             const json& more = json::object()) {
    std::ifstream in(std::string(CONFIG_TEMPLATES) + "/seal.json");
    auto config = json::parse(in);
    config["state_name"] = "seal-test";
    config["redis_url"] = valkey;
    config["val_services"] = services;
    config["seal_servers"] = servers;
    config.merge_patch(more);
    const auto file = std::string(::testing::TempDir()) + "seal-test.json";
    std::ofstream(file) << config.dump();
    ::setenv("SEAL_CONFIG_FILE", file.c_str(), 1);
}

// Requests as an application server.
class Asker {
public:
    http2::ClientResponse operator()(const std::string& token,
                                     const std::string& method,
                                     const std::string& target,
                                     const json& body = json(),
                                     const char* type = "application/json") {
        http2::ClientRequest req;
        req.method = method;
        req.url = target.starts_with("https:") ? target : "https://127.0.0.1:7861" + target;
        if (!token.empty()) {
            req.headers.emplace("authorization", "Bearer " + token);
        }
        if (!body.is_null()) {
            req.headers.emplace("content-type", type);
            req.body = body.dump();
        }
        const auto resp = client_.send(req);
        return resp ? *resp : http2::ClientResponse{};
    }

private:
    http2::Client client_{http2::TlsConfig{.cert_path = CERTS_DIR "/af/cert.pem",
                                           .key_path = CERTS_DIR "/af/key.pem",
                                           .ca_path = CERTS_DIR "/ca/ca.crt",
                                           .verify = {}}};
};

} // namespace seal_testing
