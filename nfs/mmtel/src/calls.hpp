#pragma once

// The calls of applications: MMTel_CallControl, MMTel_DCAppCall and MMTel_CallEvent, TS 29.392
// V19.4.0 5.3 to 5.5. Each is an IMS session that the NEF makes or changes for this server
// (3gpp-ims-sm, TS 29.522 5.42), as the application function that the server is for it.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "applications.hpp"
#include "servers.hpp"

namespace mmtel {

class Calls {
public:
    using Response = sbi_core::http2::Response;
    struct Settings {
        std::string self_base;
        std::string nef_base;
        std::string af_id; // of this server at the NEF
        std::size_t most = 0;
        std::size_t most_of_one = 0;
    };
    // A request to the NEF; nothing: no answer.
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const nlohmann::json& body)>;
    struct News {
        std::string server_id;
        std::string api;        // by which the session was last changed
        bool is_result = false; // a call, or an application in it, is there: it has its price
        std::vector<std::pair<std::string, nlohmann::json>> to; // URI and body
    };
    using Notify = std::function<void(const News&)>;

    Calls(nf_config::StateMap& state, Settings settings, Send send, Notify notify);

    // --- MMTel_CallControl: `wanted` is ImsSession, and its afId is `id` ---
    Response create(const std::string& id, const nlohmann::json& wanted);
    Response replace(const std::string& id, const std::string& session, const nlohmann::json&);
    Response patch(const std::string& id, const std::string& session, const nlohmann::json&);
    Response remove(const std::string& id, const std::string& session);

    // --- MMTel_DCAppCall: DcCallReq and DcMediaUpdateReq to DcCallResp and DcMediaUpdateResp ---
    nlohmann::json app_call(const std::string& id,
                            const Server& server,
                            const Applications& applications,
                            const nlohmann::json& wanted);
    nlohmann::json add_application(const std::string& id,
                                   const Server& server,
                                   const Applications& applications,
                                   const nlohmann::json& wanted);

    // ImsSessionEventNotification of the NEF about one record.
    Response
    notified(const Servers& servers, const std::string& key, const nlohmann::json& notification);

private:
    struct Mine {
        std::string key;
        // {"server", "session", "data": ImsSession, "tell": notificationInfo, "api", "adds"}
        nlohmann::json record;
    };
    std::optional<Mine> mine(const std::string& id, const std::string& session) const;
    nlohmann::json for_nef(const nlohmann::json& wanted, const std::string& key) const;
    std::mutex& lock_of(const std::string& key);
    // The session is made, and the record of it; or the response that says why not.
    tl::expected<nlohmann::json, Response> make(const std::string& id,
                                                const nlohmann::json& wanted,
                                                const std::string& api,
                                                const std::string& tell);
    tl::expected<nlohmann::json, Response> change(const std::string& id,
                                                  const std::string& session,
                                                  const nlohmann::json& wanted,
                                                  const std::string& api,
                                                  const std::string& tell);

    const Settings settings_;
    const Send send_;
    const Notify notify_;
    ue_tracking::Resources kept_;
    std::array<std::mutex, 64> locks_; // the news of a change come after its answer
};

} // namespace mmtel
