#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <unordered_map>
#include <vector>

#include "aaa_client.hpp"

namespace nssaaf {

struct SliceAaa {
    radius::SliceId slice;
    std::vector<AaaServer> servers; // the next one when one does not answer the first request
};

// TS 29.571 Snssai.
std::optional<radius::SliceId> slice_from_json(const nlohmann::json& snssai);
nlohmann::json to_json(const radius::SliceId& slice);

// Slice-specific authentication (TS 33.501 16.3, TS 29.526 5.2.2.2, TS 29.561 16.2.1): what the
// AMF brings from the UE goes to the AAA server of the slice, and back.
class SliceLogins {
public:
    struct Settings {
        std::vector<SliceAaa> slices;
        AaaTimes times;
        std::string nas_identifier; // of this NSSAAF towards the AAA servers (RFC 2865 5.32)
        std::chrono::seconds keep{60};
        std::size_t most = 10000; // logins at the same time
    };
    enum class Result { Goes_On, Success, Failure };
    struct Step {
        std::string id;
        radius::Bytes eap;
        Result result = Result::Goes_On;
    };
    enum class Refusal { NoSuchLogin, SliceNotServed, Unreachable, NoAnswer, TooMany, NotEap };

    explicit SliceLogins(Settings settings) : settings_(std::move(settings)) {}

    // `eap`: the EAP identity response; empty, the UE is asked for its identity first.
    tl::expected<Step, Refusal>
    begin(const std::string& gpsi, const radius::SliceId& slice, const radius::Bytes& eap);
    // The next EAP response. `gpsi` and `slice` must be those the login began with.
    tl::expected<Step, Refusal> go_on(const std::string& id,
                                      const std::string& gpsi,
                                      const radius::SliceId& slice,
                                      const radius::Bytes& eap);

private:
    struct Login {
        std::string gpsi, user_name;
        radius::SliceId slice;
        std::optional<AaaServer> server; // the one that has answered
        radius::Bytes state;
        std::chrono::steady_clock::time_point until;
    };
    tl::expected<Step, Refusal> ask(const std::string& id, Login login, const radius::Bytes& eap);
    bool keep(const std::string& id, Login login);

    const Settings settings_;
    std::mutex mutex_;
    std::unordered_map<std::string, Login> logins_;
};

} // namespace nssaaf
