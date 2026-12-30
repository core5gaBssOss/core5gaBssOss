#pragma once

// The few operations of etcd (Apache-2.0) that this service needs, over its JSON gateway
// (https://etcd.io/docs/v3.6/dev-guide/api_grpc_gateway/).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace node_config {

// No member of the cluster answered, or the cluster has lost its majority.
class StoreUnavailable : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct Entry {
    std::string value;
    std::int64_t revision = 0; // of its last change; 0: the key does not exist
};

class KeyValueStore {
public:
    virtual ~KeyValueStore() = default;
    virtual std::optional<Entry> get(const std::string& key) = 0;
    virtual std::map<std::string, Entry> list(const std::string& prefix) = 0;
    // Only when the key is still at `revision` (0: when it does not exist).
    virtual bool
    put_if(const std::string& key, const std::string& value, std::int64_t revision) = 0;
    virtual void put(const std::string& key, const std::string& value) = 0;
    virtual void remove(const std::string& key) = 0;
};

class Etcd final : public KeyValueStore {
public:
    Etcd(std::vector<std::string> endpoints, const sbi_core::http2::TlsConfig& tls);

    std::optional<Entry> get(const std::string& key) override;
    std::map<std::string, Entry> list(const std::string& prefix) override;
    bool put_if(const std::string& key, const std::string& value, std::int64_t revision) override;
    void put(const std::string& key, const std::string& value) override;
    void remove(const std::string& key) override;

private:
    // Asks the members in turn, the one that answered last first.
    nlohmann::json call(const std::string& what, const nlohmann::json& body);

    std::vector<std::string> endpoints_;
    std::atomic<std::size_t> at_{0};
    sbi_core::http2::Client client_;
};

} // namespace node_config
