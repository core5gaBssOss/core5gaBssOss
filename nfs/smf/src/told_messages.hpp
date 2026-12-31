#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "pfcp_core/header.hpp"

namespace sbi_core {
class ToldParameters;
}

namespace smf {

// ADR-1048: what the setting `told_parameters` wants of the PFCP messages between the SMF and its
// UPFs is told to the CHF. A session is known by the SMF's own SEID, which its answers and reports
// carry; what comes before the session has a customer waits for is(). Thread-safe; never throws.
class ToldMessages {
public:
    using Told = std::function<std::shared_ptr<const sbi_core::ToldParameters>()>;
    // The customer (SUPI) of a session, if there is one already.
    using Who = std::function<std::string(std::uint64_t cp_seid)>;

    // Until then nothing is told.
    void start(Told told, Who who);

    // `cp_seid`: of the session; nullopt: the message is about no session.
    void message(pfcp_core::MessageType type,
                 const std::vector<std::uint8_t>& ies,
                 std::optional<std::uint64_t> cp_seid);
    void is(std::uint64_t cp_seid); // it has a customer now

private:
    struct Waiting {
        std::uint64_t cp_seid;
        std::string name;
        nlohmann::json content;
    };

    std::mutex mutex_;
    Told told_;
    Who who_;
    std::deque<Waiting> waiting_; // the oldest first
};

} // namespace smf
