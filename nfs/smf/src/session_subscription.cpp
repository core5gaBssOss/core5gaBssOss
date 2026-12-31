#include "session_subscription.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/uri.hpp"

#include <boost/asio/post.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <vector>

namespace smf {

using nlohmann::json;
using std::chrono::system_clock;

namespace {

// TS 24.501 6.3.3.2 and 9.11.4.2
constexpr std::uint8_t kOperatorDeterminedBarring = 8;
constexpr std::uint8_t kRegularDeactivation = 36;
constexpr std::uint8_t kReactivationRequested = 39;

std::string sm_data_uri(const std::string& udm_base, const SubscribedSession& s) {
    const auto encode = [](const std::string& v) { return sbi_core::uri::encode_query_value(v); };
    auto uri = udm_base + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(s.supi) +
               "/sm-data?single-nssai=" + encode(s.snssai.dump()) + "&dnn=" + encode(s.dnn);
    if (s.serving_plmn.is_object()) {
        uri += "&plmn-id=" + encode(s.serving_plmn.dump());
    }
    return uri;
}

} // namespace

SessionAccess session_access(const json& sm_subs_data) {
    const auto list = sm_subs_data.is_object() && sm_subs_data.contains("individualSmSubsData")
                          ? sm_subs_data.at("individualSmSubsData")
                      : sm_subs_data.is_object() ? json::array({sm_subs_data})
                                                 : sm_subs_data;
    if (!list.is_array()) {
        return SessionAccess::Unknown;
    }
    const bool barred = std::any_of(list.begin(), list.end(), [](const json& entry) {
        const auto it = entry.is_object() ? entry.find("odbPacketServices") : entry.end();
        return entry.is_object() && it != entry.end() && *it == "ALL_PACKET_SERVICES";
    });
    return barred         ? SessionAccess::Barred
           : list.empty() ? SessionAccess::NotSubscribed
                          : SessionAccess::Allowed;
}

json up_security_of(const json& sm_subs_data, const std::string& dnn, const json& local) {
    const auto known = [](const json& need) {
        return need == "REQUIRED" || need == "PREFERRED" || need == "NOT_NEEDED";
    };
    const auto lists = sm_subs_data.is_object() && sm_subs_data.contains("individualSmSubsData")
                           ? sm_subs_data.at("individualSmSubsData")
                       : sm_subs_data.is_object() ? json::array({sm_subs_data})
                                                  : sm_subs_data;
    for (const auto& entry : lists.is_array() ? lists : json::array()) {
        const auto found = entry.is_object()
                               ? entry.value(json::json_pointer("/dnnConfigurations"), json())
                               : json();
        const auto one = found.is_object() ? found.find(dnn) : found.end();
        if (found.is_object() && one != found.end() && one->is_object() &&
            one->contains("upSecurity")) {
            const auto& policy = one->at("upSecurity");
            if (policy.is_object() && known(policy.value("upIntegr", json())) &&
                known(policy.value("upConfid", json()))) {
                return {{"upIntegr", policy["upIntegr"]}, {"upConfid", policy["upConfid"]}};
            }
        }
    }
    for (const auto& one : local) {
        const auto of = one.value("dnn", std::string{"*"});
        if (of == "*" || of == dnn) {
            return {{"upIntegr", one.at("integrity")}, {"upConfid", one.at("confidentiality")}};
        }
    }
    return nullptr;
}

SessionSubscriptions::SessionSubscriptions(std::string udm_base,
                                           std::string callback_base,
                                           const std::string& nrf_base,
                                           std::string smf_instance_id,
                                           sbi_core::http2::TlsConfig tls)
    : udm_base_(std::move(udm_base)), callback_base_(std::move(callback_base)),
      smf_instance_id_(std::move(smf_instance_id)), client_(std::move(tls)),
      oauth_(client_, nrf_base + "/oauth2/token", smf_instance_id_, "nudm-sdm", "UDM") {}

SessionSubscriptions::~SessionSubscriptions() {
    stop();
}

void SessionSubscriptions::start(End end) {
    end_ = std::move(end);
    if (udm_base_.empty()) {
        return;
    }
    renewal_ = std::jthread([this](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(30))) {
            std::vector<std::string> due;
            {
                const std::lock_guard lock(mutex_);
                const auto now = system_clock::now();
                for (auto& [ref, w] : watched_) {
                    if (w.renew_at <= now) {
                        w.renew_at = now + std::chrono::minutes(5); // not queued twice
                        due.push_back(ref);
                    }
                }
            }
            for (const auto& ref : due) {
                boost::asio::post(workers_, [this, ref] { subscribe(ref); });
            }
        }
    });
}

void SessionSubscriptions::stop() {
    if (renewal_.joinable()) {
        renewal_.request_stop();
        renewal_.join();
    }
    workers_.stop();
    workers_.join();
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
SessionSubscriptions::call(const std::string& method, const std::string& url, const json& body) {
    const auto token = oauth_.get_bearer_token();
    if (!token.has_value()) {
        return tl::make_unexpected("no UDM token: " + token.error());
    }
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.headers.emplace("authorization", "Bearer " + *token);
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::make_unexpected(resp.error());
    }
    return std::move(*resp);
}

SessionAccess SessionSubscriptions::check(const SubscribedSession& session, json* sm_data) {
    if (udm_base_.empty()) {
        return SessionAccess::Allowed;
    }
    const auto resp = call("GET", sm_data_uri(udm_base_, session));
    if (resp.has_value() && resp->status == 404) {
        return SessionAccess::NotSubscribed;
    }
    const auto answer = resp.has_value() && resp->status == 200
                            ? json::parse(resp->body, nullptr, /*allow_exceptions=*/false)
                            : json();
    const auto access = answer.is_null() ? SessionAccess::Unknown : session_access(answer);
    if (sm_data != nullptr) {
        *sm_data = answer;
    }
    if (access == SessionAccess::Unknown) {
        spdlog::warn("smf: the UDM gave no session subscription for {}: {}",
                     session.supi,
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
    }
    return access;
}

void SessionSubscriptions::watch(const std::string& ref, SubscribedSession session) {
    if (udm_base_.empty()) {
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        watched_[ref] =
            Watched{std::move(session), {}, system_clock::now() + std::chrono::minutes(5)};
    }
    boost::asio::post(workers_, [this, ref] { subscribe(ref); });
}

tl::expected<std::pair<std::string, system_clock::time_point>, std::string>
SessionSubscriptions::request_subscription(const std::string& ref, const SubscribedSession& s) {
    const auto resource = udm_base_ + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(s.supi);
    // SdmSubscription (TS29503_Nudm_SDM.yaml)
    json body{{"nfInstanceId", smf_instance_id_},
              {"callbackReference", callback_base_ + "/" + ref},
              {"monitoredResourceUris", json::array({resource + "/sm-data"})},
              {"singleNssai", s.snssai},
              {"dnn", s.dnn}};
    const auto resp = call("POST", resource + "/sdm-subscriptions", body);
    if (!resp.has_value()) {
        return tl::make_unexpected(resp.error());
    }
    const auto answer = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    if (resp->status != 201 || !answer.is_object() || !answer.contains("subscriptionId")) {
        return tl::make_unexpected("HTTP " + std::to_string(resp->status));
    }
    const auto now = system_clock::now();
    auto renew_at = now + std::chrono::hours(6);
    if (const auto expires = sbi_core::parse_rfc3339_to_time_t(answer.value("expires", ""));
        expires.has_value()) {
        renew_at = now + (system_clock::from_time_t(*expires) - now) / 2;
    }
    return std::pair{answer.at("subscriptionId").get<std::string>(), renew_at};
}

void SessionSubscriptions::subscribe(const std::string& ref) {
    SubscribedSession session;
    {
        const std::lock_guard lock(mutex_);
        const auto it = watched_.find(ref);
        if (it == watched_.end()) {
            return;
        }
        session = it->second.session;
    }
    const auto confirmed = request_subscription(ref, session);
    if (!confirmed.has_value()) {
        spdlog::warn("smf: not told about changes for {} yet ({}), tried again",
                     session.supi,
                     confirmed.error());
        const std::lock_guard lock(mutex_);
        if (const auto it = watched_.find(ref); it != watched_.end()) {
            it->second.renew_at = system_clock::now() + std::chrono::seconds(30);
        }
        return;
    }
    std::string superseded = confirmed->first;
    {
        const std::lock_guard lock(mutex_);
        if (const auto it = watched_.find(ref); it != watched_.end()) {
            superseded = std::exchange(it->second.subscription_id, confirmed->first);
            it->second.renew_at = confirmed->second;
        }
    }
    unsubscribe(session.supi, superseded); // the earlier one, or this one if the session is gone
    act_on(ref, /*replaced=*/false);
}

void SessionSubscriptions::changed(const std::string& ref) {
    boost::asio::post(workers_, [this, ref] { act_on(ref, /*replaced=*/true); });
}

void SessionSubscriptions::act_on(const std::string& ref, bool replaced) {
    SubscribedSession session;
    {
        const std::lock_guard lock(mutex_);
        const auto it = watched_.find(ref);
        if (it == watched_.end()) {
            return;
        }
        session = it->second.session;
    }
    auto access = check(session);
    for (int again = 0; replaced && access == SessionAccess::Unknown && again < 5; ++again) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        access = check(session);
    }
    std::uint8_t cause = kReactivationRequested;
    if (access == SessionAccess::Barred) {
        cause = kOperatorDeterminedBarring;
    } else if (access == SessionAccess::NotSubscribed) {
        cause = kRegularDeactivation;
    } else if (!replaced || access == SessionAccess::Unknown) {
        return;
    }
    spdlog::info("smf: the subscription of {} changed, smContextRef {} ends (5GSM cause #{})",
                 session.supi,
                 ref,
                 static_cast<int>(cause));
    end_(ref, cause);
}

void SessionSubscriptions::unsubscribe(const std::string& supi, const std::string& id) {
    if (!id.empty()) {
        // Best-effort: it also ends by itself, at its expiry.
        (void)call("DELETE",
                   udm_base_ + "/nudm-sdm/v2/" + sbi_core::uri::encode_path_segment(supi) +
                       "/sdm-subscriptions/" + id);
    }
}

void SessionSubscriptions::forget(const std::string& ref) {
    const std::lock_guard lock(mutex_);
    const auto it = watched_.find(ref);
    if (it == watched_.end()) {
        return;
    }
    boost::asio::post(workers_,
                      [this, supi = it->second.session.supi, id = it->second.subscription_id] {
                          unsubscribe(supi, id);
                      });
    watched_.erase(it);
}

} // namespace smf
