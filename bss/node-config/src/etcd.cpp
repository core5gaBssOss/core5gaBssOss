#include "etcd.hpp"

#include <chrono>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"

namespace node_config {

using nlohmann::json;
using namespace std::chrono_literals;

namespace {

std::string packed(const std::string& text) {
    return aka_crypto::eap::base64_encode({text.begin(), text.end()});
}

std::string unpacked(const json& in, const char* field) {
    const auto bytes = aka_crypto::eap::base64_decode(in.value(field, ""));
    if (!bytes) {
        throw StoreUnavailable("etcd: an answer that is not base64");
    }
    return {bytes->begin(), bytes->end()};
}

// A 64-bit number is a text in the JSON of etcd.
Entry entry_of(const json& kv) {
    return {unpacked(kv, "value"), std::stoll(kv.value("mod_revision", "0"))};
}

} // namespace

Etcd::Etcd(std::vector<std::string> endpoints, const sbi_core::http2::TlsConfig& tls)
    : endpoints_(std::move(endpoints)), client_(tls) {
    if (endpoints_.empty()) {
        throw std::invalid_argument("etcd_endpoints is empty");
    }
    client_.set_timeouts(1s, 2s);
}

json Etcd::call(const std::string& what, const json& body) {
    std::string why;
    const auto first = at_.load();
    for (std::size_t i = 0; i < endpoints_.size(); ++i) {
        const auto here = (first + i) % endpoints_.size();
        const auto answer = client_.send({.method = "POST",
                                          .url = endpoints_[here] + "/v3/kv/" + what,
                                          .headers = {{"content-type", "application/json"}},
                                          .body = body.dump()});
        if (answer && answer->status == 200) {
            auto out = json::parse(answer->body, nullptr, false);
            if (out.is_object()) {
                at_ = here;
                return out;
            }
        }
        why = answer ? "HTTP " + std::to_string(answer->status) : answer.error();
    }
    throw StoreUnavailable("etcd: " + why);
}

std::optional<Entry> Etcd::get(const std::string& key) {
    const auto kvs = call("range", {{"key", packed(key)}}).value("kvs", json::array());
    return kvs.empty() ? std::nullopt : std::optional{entry_of(kvs.at(0))};
}

std::map<std::string, Entry> Etcd::list(const std::string& prefix) {
    auto end = prefix;
    ++end.back(); // the first key after all that begin with `prefix`
    std::map<std::string, Entry> out;
    const auto answer = call("range", {{"key", packed(prefix)}, {"range_end", packed(end)}});
    for (const auto& kv : answer.value("kvs", json::array())) {
        out.emplace(unpacked(kv, "key"), entry_of(kv));
    }
    return out;
}

bool Etcd::put_if(const std::string& key, const std::string& value, std::int64_t revision) {
    const auto k = packed(key);
    const json body{{"compare",
                     {{{"key", k},
                       {"target", "MOD"},
                       {"result", "EQUAL"},
                       {"mod_revision", std::to_string(revision)}}}},
                    {"success", {{{"request_put", {{"key", k}, {"value", packed(value)}}}}}}};
    if (call("txn", body).value("succeeded", false)) {
        return true;
    }
    // A member can have done it without its answer reaching us; then the next one says no.
    const auto now = get(key);
    return now && now->value == value;
}

void Etcd::put(const std::string& key, const std::string& value) {
    call("put", {{"key", packed(key)}, {"value", packed(value)}});
}

void Etcd::remove(const std::string& key) {
    call("deleterange", {{"key", packed(key)}});
}

} // namespace node_config
