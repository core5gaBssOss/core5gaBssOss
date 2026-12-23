#pragma once

#include <string>
#include <utility>
#include <vector>

namespace nf_config {

// Where a store keeps a copy of its entries, so that the NF has them after a restart (ADR-0873).
// The callers hold their own lock, so the writes of one key are in order.
class StateMap {
public:
    virtual ~StateMap() = default;
    virtual void put(const std::string& key, const std::string& value) = 0;
    virtual void remove(const std::string& key) = 0;
    virtual std::vector<std::pair<std::string, std::string>> load() = 0;
};

} // namespace nf_config
