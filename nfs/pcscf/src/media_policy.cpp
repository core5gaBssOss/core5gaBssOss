#include "media_policy.hpp"

#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "media.hpp"

namespace pcscf {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;
using namespace std::chrono_literals;

constexpr auto kApi = "/npcf-policyauthorization/v1/app-sessions";
constexpr int kDeleteAttempts = 3;

std::string cause_of(const http2::ClientResponse& response) {
    const auto problem = json::parse(response.body, nullptr, false);
    return problem.is_object() && problem.contains("cause") && problem.at("cause").is_string()
               ? problem.at("cause").get<std::string>()
               : "status " + std::to_string(response.status);
}

} // namespace

PolicyClient::PolicyClient(PolicyConfig config, http2::TlsConfig tls, Lost lost, Counted counted)
    : config_(std::move(config)), tls_(std::move(tls)), lost_(std::move(lost)),
      counted_(std::move(counted)) {
    for (std::size_t i = 0; i < config_.workers; ++i) {
        workers_.emplace_back([this](const std::stop_token& stop) { work(stop); });
    }
}

PolicyClient::~PolicyClient() {
    for (auto& worker : workers_) {
        worker.request_stop();
    }
}

void PolicyClient::queue(const std::string& call, Session& session) {
    if (!session.busy && !session.queued) {
        session.queued = true;
        queue_.push_back(call);
        ready_.notify_one();
    }
}

void PolicyClient::update(const std::string& call, Media media) {
    const std::scoped_lock lock(mutex_);
    auto found = sessions_.find(call);
    if (found == sessions_.end()) {
        if (sessions_.size() >= config_.max_sessions) {
            spdlog::error("pcscf: {} calls wait for or have a QoS flow; no more are asked for",
                          sessions_.size());
            return;
        }
        found = sessions_.emplace(call, Session{}).first;
    }
    if (!found->second.ended) {
        found->second.wanted = std::move(media);
        queue(call, found->second);
    }
}

void PolicyClient::end(const std::string& call) {
    const std::scoped_lock lock(mutex_);
    if (const auto found = sessions_.find(call); found != sessions_.end()) {
        found->second.ended = true;
        found->second.wanted.reset();
        queue(call, found->second);
    }
}

bool PolicyClient::terminated(const std::string& call, const std::string& cause) {
    {
        const std::scoped_lock lock(mutex_);
        const auto found = sessions_.find(call);
        if (found == sessions_.end() || found->second.ended) {
            return false;
        }
    }
    spdlog::info("pcscf: the PCF ends the QoS of call {}: {}", call, cause);
    lost_(call,
          {.cause = cause,
           .ue_reachable = cause != "PDU_SESSION_TERMINATION" && cause != "UE_ADDR_RELEASE"});
    end(call); // 4.2.5.3: the AF then deletes the application session
    return true;
}

std::size_t PolicyClient::sessions() const {
    const std::scoped_lock lock(mutex_);
    std::size_t count = 0;
    for (const auto& [call, session] : sessions_) {
        count += session.url.empty() ? 0 : 1;
    }
    return count;
}

void PolicyClient::work(const std::stop_token& stop) {
    http2::Client client(tls_);
    client.set_timeouts(2s, 5s);
    std::unique_lock lock(mutex_);
    while (ready_.wait(lock, stop, [this] { return !queue_.empty(); })) {
        const auto call = std::move(queue_.front());
        queue_.pop_front();
        const auto found = sessions_.find(call);
        if (found == sessions_.end()) {
            continue;
        }
        auto& session = found->second; // stays where it is: only a worker that has it erases it
        session.queued = false;
        session.busy = true;
        const bool ended = session.ended;
        const auto wanted = std::exchange(session.wanted, std::nullopt);
        const auto url = session.url;
        lock.unlock();
        const auto result = carry_out(client, call, url, ended, wanted);
        if (result.loss) {
            lost_(call, *result.loss);
        }
        lock.lock();
        session.url = result.url;
        if (result.repeat && ++session.failed_deletes < kDeleteAttempts) {
            // Holds this worker, so a PCF that is down slows the deletions, not the calls.
            ready_.wait_for(lock, stop, config_.retry_after, [] { return false; });
        }
        session.busy = false;
        if (ended && (!result.repeat || session.failed_deletes >= kDeleteAttempts)) {
            if (result.repeat) {
                spdlog::error("pcscf: application session {} stays at the PCF", session.url);
            }
            sessions_.erase(found);
        } else if (session.ended || session.wanted) {
            queue(call, session);
        }
    }
}

PolicyClient::Result PolicyClient::without_qos(const std::string& cause) const {
    Result out;
    if (!config_.call_without_qos) {
        out.loss = Loss{.cause = cause};
    }
    return out;
}

PolicyClient::Result PolicyClient::carry_out(http2::Client& client,
                                             const std::string& call,
                                             std::string url,
                                             bool ended,
                                             const std::optional<Media>& wanted) {
    if (ended) {
        if (url.empty()) {
            return {};
        }
        const auto response = send(client, "delete", "POST", url + "/delete");
        const bool gone = response && (response->status == 200 || response->status == 204 ||
                                       response->status == 404);
        return {.url = gone ? "" : url, .repeat = !gone, .loss = std::nullopt};
    }
    if (!wanted) {
        return {.url = std::move(url)};
    }
    if (url.empty()) {
        return create(client, call, *wanted);
    }
    // AppSessionContextUpdateDataPatch
    const json patch{{"ascReqData", {{"medComponents", wanted->components}}}};
    const auto response =
        send(client, "update", "PATCH", url, &patch, "application/merge-patch+json");
    if (response && response->status == 404) {
        return create(client, call, *wanted); // the PCF lost it
    }
    if (response && (response->status == 200 || response->status == 204)) {
        return {.url = std::move(url)};
    }
    auto out = without_qos(response ? cause_of(*response) : "no answer from the PCF");
    if (response && response->status == 403) {
        out.loss = Loss{.cause = cause_of(*response)};
    }
    spdlog::warn("pcscf: the QoS of call {} was not changed: {}",
                 call,
                 response ? cause_of(*response) : "no answer");
    out.url = std::move(url);
    return out;
}

PolicyClient::Result
PolicyClient::create(http2::Client& client, const std::string& call, const Media& media) {
    const auto components = only_active(media.components);
    if (components.empty()) {
        return {}; // nothing to ask for: a call with media this P-CSCF cannot describe
    }
    const auto pcf = find_pcf(client, media.ue_ipv4);
    if (!pcf) {
        spdlog::warn(
            "pcscf: call {} has no QoS flow: the BSF knows no PCF for {}", call, media.ue_ipv4);
        return without_qos("no PCF for this UE");
    }
    json request{{"notifUri", config_.callback_base + "/" + call},
                 {"suppFeat", "0"},
                 {"ueIpv4", media.ue_ipv4},
                 {"dnn", config_.dnn},
                 {"medComponents", components}};
    if (!media.charging_id.empty()) {
        request["afChargId"] = media.charging_id;
    }
    const json body{{"ascReqData", std::move(request)}};
    const auto response = send(client, "create", "POST", *pcf + kApi, &body);
    if (response && response->status == 201) {
        const auto location = response->headers.find("location");
        if (location != response->headers.end() && !location->second.empty()) {
            return {.url = location->second.front() == '/' ? *pcf + location->second
                                                           : location->second};
        }
        spdlog::error("pcscf: the PCF made an application session without saying where");
        return without_qos("no Location");
    }
    const auto cause = response ? cause_of(*response) : std::string("no answer from the PCF");
    spdlog::warn("pcscf: call {} has no QoS flow: {}", call, cause);
    if (response && response->status == 403) {
        return {.url = "", .repeat = false, .loss = Loss{.cause = cause}};
    }
    return without_qos(cause);
}

std::optional<std::string> PolicyClient::find_pcf(http2::Client& client, const std::string& ue) {
    const auto response = send(client,
                               "discover",
                               "GET",
                               config_.bsf_base + "/nbsf-management/v1/pcfBindings?ipv4Addr=" + ue +
                                   "&dnn=" + sbi_core::uri::encode_query_value(config_.dnn));
    if (!response || response->status != 200) {
        return std::nullopt;
    }
    const auto binding = json::parse(response->body, nullptr, false);
    if (!binding.is_object()) {
        return std::nullopt;
    }
    try {
        for (const auto& point : binding.value("pcfIpEndPoints", json::array())) {
            if (point.contains("ipv4Address")) {
                return "https://" + point.at("ipv4Address").get<std::string>() + ":" +
                       std::to_string(point.value("port", 443));
            }
        }
        if (binding.contains("pcfFqdn")) {
            return "https://" + binding.at("pcfFqdn").get<std::string>();
        }
    } catch (const json::exception& error) {
        spdlog::warn("pcscf: PcfBinding not understood: {}", error.what());
    }
    return std::nullopt;
}

std::optional<http2::ClientResponse> PolicyClient::send(http2::Client& client,
                                                        const char* operation,
                                                        const char* method,
                                                        const std::string& url,
                                                        const json* body,
                                                        const char* type) {
    http2::ClientRequest request;
    request.method = method;
    request.url = url;
    if (body != nullptr) {
        request.headers.emplace("content-type", type);
        request.body = body->dump(-1, ' ', false, json::error_handler_t::replace);
    }
    auto response = client.send(request);
    if (counted_) {
        counted_(operation, response ? response->status : 0);
    }
    if (!response) {
        spdlog::warn("pcscf: {} {}: {}", method, url, response.error());
        return std::nullopt;
    }
    return *std::move(response);
}

} // namespace pcscf
