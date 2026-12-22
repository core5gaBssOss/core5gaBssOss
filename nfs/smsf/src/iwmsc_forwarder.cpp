#include "iwmsc_forwarder.hpp"

#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <utility>

#include "TS29579_Niwmsc_SMService.hpp" // SmsData / SmsDeliveryData (TS 29.579)
#include "sms_procedures.hpp"

namespace smsf {

using nlohmann::json;

namespace {

constexpr const char* kPayloadId = "smsPayload";
constexpr std::uint8_t kRpCauseCongestion = 42; // TS 24.011 table 8.4 part 1

sms_core::RpMessage rp_error(std::uint8_t message_reference, std::uint8_t cause) {
    sms_core::RpMessage reply;
    reply.mti = sms_core::RpMti::ErrorNetworkToMs;
    reply.message_reference = message_reference;
    reply.cause = cause;
    return reply;
}

// The niwmsc-smservice base URL of the first SMS-IWMSC in a SearchResult (TS 29.510), from its
// NFService ipEndPoints, else the NF profile's fqdn / first ipv4Address with the service scheme.
std::optional<std::string> iwmsc_base_from(const json& search_result) {
    const auto it = search_result.find("nfInstances");
    if (it == search_result.end() || !it->is_array()) {
        return std::nullopt;
    }
    for (const auto& inst : *it) {
        const auto services = inst.find("nfServices");
        if (services == inst.end() || !services->is_array()) {
            continue;
        }
        for (const auto& svc : *services) {
            if (!svc.is_object() || svc.value("serviceName", std::string{}) != "niwmsc-smservice") {
                continue;
            }
            const auto scheme = svc.value("scheme", std::string{"https"});
            if (const auto eps = svc.find("ipEndPoints");
                eps != svc.end() && eps->is_array() && !eps->empty()) {
                const auto& ep = (*eps)[0];
                if (ep.contains("ipv4Address") && ep.contains("port")) {
                    return scheme + "://" + ep.at("ipv4Address").get<std::string>() + ":" +
                           std::to_string(ep.at("port").get<int>());
                }
            }
            if (inst.contains("fqdn")) {
                return scheme + "://" + inst.at("fqdn").get<std::string>();
            }
            if (const auto addrs = inst.find("ipv4Addresses");
                addrs != inst.end() && addrs->is_array() && !addrs->empty()) {
                return scheme + "://" + (*addrs)[0].get<std::string>();
            }
        }
    }
    return std::nullopt;
}

} // namespace

IwmscForwarder::IwmscForwarder(IwmscPolicy policy,
                               std::string nrf_base_url,
                               std::string smsf_instance_id,
                               sbi_core::http2::TlsConfig tls)
    : policy_(std::move(policy)), nrf_base_url_(std::move(nrf_base_url)), client_(std::move(tls)),
      nrf_oauth_(client_, nrf_base_url_ + "/oauth2/token", smsf_instance_id, "nnrf-disc", "NRF"),
      iwmsc_oauth_(client_,
                   nrf_base_url_ + "/oauth2/token",
                   std::move(smsf_instance_id),
                   "niwmsc-smservice",
                   "SMS_IWMSC") {
    const std::size_t n = policy_.workers == 0 ? 1 : policy_.workers;
    workers_.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

IwmscForwarder::~IwmscForwarder() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& w : workers_) {
        w.join();
    }
}

void IwmscForwarder::submit(Job job) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() < policy_.max_queued) {
            queue_.push_back(std::move(job));
            cv_.notify_one();
            return;
        }
    }
    spdlog::warn("smsf: MO SMS queue for the SMS-IWMSC full ({}), RP-ERROR #42 to {}",
                 policy_.max_queued,
                 job.supi);
    job.done(rp_error(job.message_reference, kRpCauseCongestion));
}

void IwmscForwarder::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                return; // stopping
            }
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        job.done(forward(job));
    }
}

std::optional<std::string> IwmscForwarder::iwmsc_base() {
    if (policy_.base_url) {
        return policy_.base_url;
    }
    {
        const std::lock_guard<std::mutex> lock(base_mutex_);
        if (cached_base_ &&
            std::chrono::steady_clock::now() - cached_at_ < policy_.discovery_cache) {
            return cached_base_;
        }
    }
    // TS 23.540 5.2.2 step 2a: Nnrf_NFDiscovery for the SMS-IWMSC (TS 29.510 NFType SMS_IWMSC,
    // ServiceName niwmsc-smservice).
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = nrf_base_url_ +
              "/nnrf-disc/v1/nf-instances?target-nf-type=SMS_IWMSC&requester-nf-type=SMSF"
              "&service-names=niwmsc-smservice";
    if (const auto token = nrf_oauth_.get_bearer_token(); token.has_value()) {
        req.headers.emplace("authorization", "Bearer " + *token);
    }
    const auto resp = client_.send(req);
    if (!resp || resp->status != 200) {
        spdlog::warn("smsf: Nnrf_NFDiscovery for SMS_IWMSC failed ({})",
                     resp ? std::to_string(resp->status) : resp.error());
        return std::nullopt;
    }
    std::optional<std::string> base;
    try {
        base = iwmsc_base_from(json::parse(resp->body));
    } catch (const json::exception& e) {
        spdlog::warn("smsf: malformed Nnrf_NFDiscovery answer for SMS_IWMSC: {}", e.what());
        return std::nullopt;
    }
    if (base) {
        const std::lock_guard<std::mutex> lock(base_mutex_);
        cached_base_ = base;
        cached_at_ = std::chrono::steady_clock::now();
    }
    return base;
}

sms_core::RpMessage IwmscForwarder::forward(const Job& job) {
    const auto base = iwmsc_base();
    if (!base) {
        spdlog::info("smsf: no SMS-IWMSC for the MO SMS of {}, fallback RP-ERROR", job.supi);
        return job.fallback;
    }
    // TS 29.579 6.1.3.2.4.2: multipart/related, SmsData (jsonData) referencing the
    // application/vnd.3gpp.sms part by Content-ID.
    sbi_gen::SmsData_Niwmsc_SMService data;
    data.smsPayload.contentId = kPayloadId;
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(data).dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.sms";
    bin_part.content_id = kPayloadId;
    bin_part.body.assign(job.payload.begin(), job.payload.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});

    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = *base + "/niwmsc-smservice/v1/mo-sm-infos/" + job.supi + "/sendsms";
    req.headers.emplace("content-type", encoded.content_type_header);
    if (const auto token = iwmsc_oauth_.get_bearer_token(); token.has_value()) {
        req.headers.emplace("authorization", "Bearer " + *token);
    }
    req.body = encoded.body;
    const auto resp = client_.send(req);
    if (!resp) {
        // Table 5.3.2-2 "The Response from SMS-IWMSC is timeout": #38.
        spdlog::warn("smsf: MoForwardSm for {} got no answer: {}", job.supi, resp.error());
        return rp_error(job.message_reference, rp_cause_for_iwmsc_error(0, {}));
    }
    if (resp->status != 200) {
        std::string cause;
        try {
            cause = json::parse(resp->body).value("cause", std::string{});
        } catch (const json::exception&) {
            // no ProblemDetails: the unspecified 4xx/5xx row
        }
        const auto rp_cause = rp_cause_for_iwmsc_error(resp->status, cause);
        spdlog::info("smsf: MoForwardSm for {} answered {} {}, RP-ERROR #{}",
                     job.supi,
                     resp->status,
                     cause,
                     static_cast<int>(rp_cause));
        return rp_error(job.message_reference, rp_cause);
    }
    // 200: SmsDeliveryData with the MO SMS Delivery Report (TS 29.579 5.2.2.2.2 step 2a).
    const auto ct = resp->headers.find("content-type");
    if (ct == resp->headers.end()) {
        spdlog::warn("smsf: MoForwardSm 200 for {} without a content-type", job.supi);
        return rp_error(job.message_reference, rp_cause_for_iwmsc_error(500, {}));
    }
    auto parts = sbi_core::multipart::parse(ct->second, resp->body);
    if (!parts || parts->empty()) {
        spdlog::warn("smsf: MoForwardSm 200 for {} is not multipart/related", job.supi);
        return rp_error(job.message_reference, rp_cause_for_iwmsc_error(500, {}));
    }
    std::string content_id;
    try {
        content_id = json::parse((*parts)[0].body)
                         .get<sbi_gen::SmsDeliveryData_Niwmsc_SMService>()
                         .smsPayload.contentId;
    } catch (const json::exception& e) {
        spdlog::warn("smsf: MoForwardSm 200 for {}: bad SmsDeliveryData: {}", job.supi, e.what());
        return rp_error(job.message_reference, rp_cause_for_iwmsc_error(500, {}));
    }
    for (const auto& part : *parts) {
        if (part.content_id && *part.content_id == content_id) {
            const std::vector<std::uint8_t> report(part.body.begin(), part.body.end());
            auto reply = rp_reply_from_iwmsc(report, job.message_reference);
            if (reply) {
                return *reply;
            }
            spdlog::warn("smsf: MoForwardSm 200 for {}: {}", job.supi, reply.error());
            return rp_error(job.message_reference, rp_cause_for_iwmsc_error(500, {}));
        }
    }
    spdlog::warn("smsf: MoForwardSm 200 for {}: no binary part {}", job.supi, content_id);
    return rp_error(job.message_reference, rp_cause_for_iwmsc_error(500, {}));
}

} // namespace smsf
