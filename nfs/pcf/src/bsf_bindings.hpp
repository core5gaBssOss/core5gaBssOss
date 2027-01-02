#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "nf_config/kept_map.hpp"

namespace pcf {

// The session bindings of this PCF at the BSF (TS 29.521 Nbsf_Management, TS 23.503 6.1.1.2.2):
// one PcfBinding per SM policy with a UE address. An AF finds the PCF of a UE through it, so a
// binding that the BSF did not take (BSF away or starting) is sent again until it does or the SM
// policy ends (ADR-0881). Since ADR-0921 also the PCF for a UE, one PcfForUeBinding per SUPI.
class BsfBindings {
public:
    // Sends one request to the BSF; adds the token.
    using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
        sbi_core::http2::ClientRequest)>;

    BsfBindings(std::string bsf_base_url,
                std::chrono::milliseconds retry,
                Send send,
                const std::string& resource = "pcfBindings",
                nf_config::StateMap* state = nullptr);

    // Tries once before it returns: the UE may start a call at once.
    void add(const std::string& sm_policy_id, nlohmann::json binding);
    // Leaves the first try to the worker too.
    void add_later(const std::string& id, nlohmann::json binding);
    void remove(const std::string& sm_policy_id);
    // SM policies whose binding the BSF does not have yet.
    std::size_t waiting() const;

private:
    enum class Result { Done, Again };
    struct Entry {
        nlohmann::json binding;                // until the BSF has it
        std::optional<std::string> binding_id; // the BSF's, once it has it
        bool refused = false;                  // the BSF said no; asking again changes nothing

        friend void to_json(nlohmann::json& j, const Entry& e) {
            j = {{"binding", e.binding}, {"refused", e.refused}};
            if (e.binding_id.has_value()) {
                j["binding_id"] = *e.binding_id;
            }
        }
        friend void from_json(const nlohmann::json& j, Entry& e) {
            e.binding = j.at("binding");
            e.refused = j.at("refused");
            if (j.contains("binding_id")) {
                e.binding_id = j.at("binding_id").get<std::string>();
            }
        }
    };
    Result try_once(const std::string& sm_policy_id);
    void delete_at_bsf(const std::string& binding_id);
    void run(const std::stop_token& stop);

    const std::string url_;
    const std::chrono::milliseconds retry_;
    const Send send_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    nf_config::KeptMap<Entry> entries_; // by smPolicyId or SUPI
    std::deque<std::string> fresh_;     // not tried yet
    std::set<std::string> again_;       // tried, to be tried again
    std::jthread worker_;               // last: stops before the rest goes away
};

} // namespace pcf
