#include "mtlf.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/sbi_headers.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "TS26510_CommonData_grp.hpp"
#include "TS29520_Nnwdaf_MLModelTraining.hpp"

namespace nwdaf {

using json = nlohmann::json;

namespace {

// servers[0].url of TS29520_Nnwdaf_MLModelProvision.yaml (ADR-0325).
constexpr const char* kProvisionRoot = "/nnwdaf-mlmodelprovision/v1";
constexpr const char* kTrainingRoot = "/nnwdaf-mlmodeltraining/v1";
// TS 29.500 Annex B: <API>_<callback key>; the YAML keys its callback "myNotification".
constexpr const char* kProvisionCallback = "Nnwdaf_MLModelProvision_myNotification";
constexpr const char* kTrainingCallback = "Nnwdaf_MLModelTraining_myNotification";
// The ADRF's roots -- servers[0].url of TS29575_Nadrf_DataManagement.yaml and
// TS29575_Nadrf_MLModelManagement.yaml -- used as a client.
constexpr const char* kAdrfDataManagementRoot = "/nadrf-datamanagement/v1";
constexpr const char* kAdrfMlModelManagementRoot = "/nadrf-mlmodelmanagement/v1";
constexpr const char* kNrfDiscRoot = "/nnrf-disc/v1";
// servers[0].url of TS29520_Nnwdaf_MLModelMonitor.yaml; both roles serve parts of it.
constexpr const char* kMonitorRoot = "/nnwdaf-mlmodelmonitor/v1";
constexpr const char* kInboundPrefix = "/nwdaf-inbound/v1";

std::string base64_encode(std::string_view in) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 2 < in.size()) {
        const auto a = static_cast<unsigned char>(in[i]);
        const auto b = static_cast<unsigned char>(in[i + 1]);
        const auto c = static_cast<unsigned char>(in[i + 2]);
        out.push_back(kTable[a >> 2]);
        out.push_back(kTable[((a & 0x03) << 4) | (b >> 4)]);
        out.push_back(kTable[((b & 0x0f) << 2) | (c >> 6)]);
        out.push_back(kTable[c & 0x3f]);
        i += 3;
    }
    if (i < in.size()) {
        const auto a = static_cast<unsigned char>(in[i]);
        const auto b = i + 1 < in.size() ? static_cast<unsigned char>(in[i + 1]) : 0;
        out.push_back(kTable[a >> 2]);
        out.push_back(kTable[((a & 0x03) << 4) | (b >> 4)]);
        out.push_back(i + 1 < in.size() ? kTable[(b & 0x0f) << 2] : '=');
        out.push_back('=');
    }
    return out;
}

// Reads the token's subject for the records below; the Authorizer has already verified the
// token (ADR-0499).
std::optional<sbi_core::jwt::VerifyResult> check_bearer(const sbi_core::http2::Request& req,
                                                        sbi_core::jwt::Verifier& verifier) {
    auto it = req.headers.find("authorization");
    if (it == req.headers.end()) {
        return std::nullopt;
    }
    const std::string& value = it->second;
    constexpr std::string_view kPrefix = "Bearer ";
    if (value.size() <= kPrefix.size() || value.compare(0, kPrefix.size(), kPrefix) != 0) {
        sbi_core::jwt::VerifyResult r;
        r.valid = false;
        r.error = "Authorization header present but not a Bearer token";
        return r;
    }
    return verifier.verify(value.substr(kPrefix.size()));
}

// `invalid_params`: TS 29.500 Table 5.2.7.2-1 NOTE 1 (ADR-0607, ADR-0625); empty leaves the
// attribute out.
sbi_core::http2::Response problem(int status,
                                  const std::string& title,
                                  const std::string& detail,
                                  const char* cause,
                                  std::vector<sbi_core::InvalidParam> invalid_params = {}) {
    auto pd =
        sbi_core::make_problem_details(status, title, detail, cause, std::move(invalid_params));
    sbi_core::http2::Response r;
    r.status = status;
    r.headers.emplace("content-type", "application/problem+json");
    r.body = json(pd).dump();
    return r;
}

sbi_core::http2::Response json_response(int status, const json& body) {
    sbi_core::http2::Response r;
    r.status = status;
    r.headers.emplace("content-type", "application/json");
    r.body = body.dump();
    return r;
}

// The nfInstanceId an NRF NotificationData is about: nfProfile.nfInstanceId, else the tail of
// nfInstanceUri.
std::string instance_of(const json& n) {
    if (n.contains("nfProfile") && n.at("nfProfile").contains("nfInstanceId")) {
        return n.at("nfProfile").at("nfInstanceId").get<std::string>();
    }
    const auto uri = n.value("nfInstanceUri", "");
    const auto slash = uri.rfind('/');
    return slash == std::string::npos ? uri : uri.substr(slash + 1);
}

} // namespace

Mtlf::Mtlf(MtlfOptions options,
           sbi_core::http2::Client& client,
           std::mutex& client_mutex,
           sbi_core::OAuth2Client& oauth_disc,
           sbi_core::OAuth2Client& oauth_adrf_dm,
           sbi_core::OAuth2Client& oauth_adrf_ml,
           sbi_core::jwt::Verifier& verifier,
           MlStore& store,
           TrainingExecutor& executor)
    : options_(std::move(options)), client_(client), client_mutex_(client_mutex),
      oauth_disc_(oauth_disc), oauth_adrf_dm_(oauth_adrf_dm), oauth_adrf_ml_(oauth_adrf_ml),
      verifier_(verifier), store_(store), executor_(executor),
      oauth_anlf_monitor_(client,
                          options_.nrf_base + "/oauth2/token",
                          options_.instance_id,
                          "nnwdaf-mlmodelmonitor",
                          "NWDAF"),
      oauth_fl_client_(client,
                       options_.nrf_base + "/oauth2/token",
                       options_.instance_id,
                       "nnwdaf-mlmodeltraining",
                       "NWDAF") {}

bool Mtlf::trains(const std::string& event) const {
    return std::find(options_.events.begin(), options_.events.end(), event) !=
           options_.events.end();
}

json Mtlf::nrf_profile_info() const {
    // TS 29.510 MlAnalyticsInfo: "ML Analytics Filter information supported by the
    // Nnwdaf_MLModelProvision service".
    json info{{"mlAnalyticsIds", options_.events}};
    // TS 29.510 MlAnalyticsInfo.flCapabilityType: this NWDAF can act as a federated-learning client
    // (ADR-0471 increment 5). FL_SERVER is not advertised -- there is no FL server yet.
    // flTimeInterval (when the capability is available) is optional and not set.
    if (fl_executor_ != nullptr) {
        info["flCapabilityType"] = "FL_CLIENT";
    }
    return json{{"mlAnalyticsList", json::array({info})}};
}

Mtlf::Call Mtlf::call(sbi_core::OAuth2Client& oauth,
                      const std::string& method,
                      const std::string& url,
                      const json* body,
                      const std::optional<std::string>& callback) {
    Call out;
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (body != nullptr) {
        req.headers.emplace("content-type", "application/json");
        req.body = body->dump();
    }
    if (callback) {
        req.headers.emplace(sbi_core::headers::kCallback, *callback);
    }
    const std::lock_guard<std::mutex> lock(client_mutex_);
    auto token = oauth.get_bearer_token();
    if (!token) {
        out.error = token.error();
        return out;
    }
    req.headers.emplace("authorization", "Bearer " + *token);
    if (auto resp = client_.send(req); resp) {
        out.status = resp->status;
        out.body = resp->body;
        if (const auto it = resp->headers.find("location"); it != resp->headers.end()) {
            out.location = it->second;
        }
    } else {
        out.error = resp.error();
    }
    return out;
}

std::optional<std::string> Mtlf::adrf_base() {
    if (options_.adrf_base_url.empty()) {
        return std::nullopt;
    }
    return options_.adrf_base_url;
}

// The ADRF's nfInstanceId, from NRF discovery (TS 29.510) -- what mLModelAdrf.adrfId carries.
std::optional<std::string> Mtlf::adrf_instance_id() {
    if (!adrf_id_cached_.empty()) {
        return adrf_id_cached_;
    }
    const auto r = call(oauth_disc_,
                        "GET",
                        options_.nrf_base + kNrfDiscRoot +
                            "/nf-instances?target-nf-type=ADRF&requester-nf-type=NWDAF",
                        nullptr);
    if (r.status != 200) {
        return std::nullopt;
    }
    try {
        const auto found = json::parse(r.body).value("nfInstances", json::array());
        if (found.empty()) {
            return std::nullopt;
        }
        adrf_id_cached_ = found.front().at("nfInstanceId").get<std::string>();
        return adrf_id_cached_;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// An NWDAF containing AnLF that computes `event` (nwdafInfo.eventIds), other than this instance:
// the target of the ADRF's storage subscription.
std::optional<std::string> Mtlf::anlf_instance_id(const std::string& event) {
    const auto r = call(oauth_disc_,
                        "GET",
                        options_.nrf_base + kNrfDiscRoot +
                            "/nf-instances?target-nf-type=NWDAF&requester-nf-type=NWDAF",
                        nullptr);
    if (r.status != 200) {
        return std::nullopt;
    }
    try {
        for (const auto& p : json::parse(r.body).value("nfInstances", json::array())) {
            const auto id = p.value("nfInstanceId", "");
            if (id == options_.instance_id) {
                continue;
            }
            const auto ids = p.value("nwdafInfo", json::object()).value("eventIds", json::array());
            if (std::find(ids.begin(), ids.end(), json(event)) != ids.end()) {
                return id;
            }
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

// TS 23.288 6.2E.2 step 8 / 6.2B.3: the MTLF asks the ADRF to collect and store the data the
// model is trained on -- here the AnLF's collected NRF NF-status data, through an
// Nnwdaf_DataManagement subscription the ADRF opens at the AnLF -- under this MTLF's data set.
bool Mtlf::ensure_storage_subscription(const std::string& event) {
    if (store_.get_storage_subscription(event)) {
        return true;
    }
    const auto base = adrf_base();
    if (!base) {
        return false;
    }
    const auto anlf = anlf_instance_id(event);
    if (!anlf) {
        spdlog::info("nwdaf-mtlf: no NWDAF containing AnLF for {} at the NRF yet; the ADRF "
                     "storage subscription waits",
                     event);
        return false;
    }
    const json request{
        {"dataSub",
         json{{"nrfDataSub", json{{"nfStatusNotificationUri", "https://placeholder.invalid/"}}}}},
        {"targetNfId", *anlf},
        {"dataSetTag", json{{"dataSetId", options_.data_set_id}}}};
    const auto r = call(
        oauth_adrf_dm_, "POST", *base + kAdrfDataManagementRoot + "/request-storage-sub", &request);
    if (r.status != 200) {
        spdlog::warn("nwdaf-mtlf: Nadrf_DataManagement_StorageSubscriptionRequest for {} failed "
                     "({} {})",
                     event,
                     r.status,
                     r.error.empty() ? r.body : r.error);
        return false;
    }
    try {
        const auto trans_ref = json::parse(r.body).at("transRefId").get<std::string>();
        store_.put_storage_subscription(event, trans_ref);
        spdlog::info("nwdaf-mtlf: the ADRF stores the AnLF's NRF data for {} under data set {} "
                     "(transRefId {})",
                     event,
                     options_.data_set_id,
                     trans_ref);
        return true;
    } catch (const std::exception& e) {
        spdlog::warn("nwdaf-mtlf: storage subscription response unreadable: {}", e.what());
        return false;
    }
}

// Nadrf_DataManagement_RetrievalRequest by data set (TS 29.575 4.2.2.5.2), turned into the
// sidecar's dataset document: per NF instance, its observations in stored order. `windows` is
// the number of usable training windows that data yields (the sidecar's rule, counted here so
// the retrain decision needs no Python).
json Mtlf::training_dataset(const std::string& event, std::int64_t& windows) {
    windows = 0;
    json series = json::object();
    std::int64_t records = 0;
    const auto base = adrf_base();
    if (base) {
        const auto r = call(oauth_adrf_dm_,
                            "GET",
                            *base + kAdrfDataManagementRoot +
                                "/data-store-records?data-set-id=" + options_.data_set_id,
                            nullptr);
        if (r.status == 200) {
            try {
                const auto body = json::parse(r.body);
                for (const auto& n : body.value("dataNotif", json::object())
                                         .value("nrfEventNotifs", json::array())) {
                    const auto id = instance_of(n);
                    if (id.empty()) {
                        continue;
                    }
                    json obs{{"status", "REGISTERED"}};
                    if (n.value("event", "") == "NF_DEREGISTERED") {
                        obs["status"] = "DEREGISTERED";
                    } else if (n.contains("nfProfile")) {
                        const auto& p = n.at("nfProfile");
                        obs["status"] = p.value("nfStatus", "REGISTERED");
                        if (p.contains("load") && p.at("load").is_number()) {
                            obs["load"] = p.at("load").get<std::int64_t>();
                        }
                    }
                    series[id].push_back(obs);
                    ++records;
                }
            } catch (const std::exception& e) {
                spdlog::warn(
                    "nwdaf-mtlf: ADRF data set {} unreadable: {}", options_.data_set_id, e.what());
            }
        } else if (r.status != 204) {
            spdlog::warn("nwdaf-mtlf: Nadrf_DataManagement_RetrievalRequest for data set {} "
                         "failed ({} {})",
                         options_.data_set_id,
                         r.status,
                         r.error.empty() ? r.body : r.error);
        }
    }
    // Usable windows: kNfLoadLags + 1 consecutive observations that all carry a load.
    constexpr std::size_t kLags = 4;
    for (const auto& [id, obs] : series.items()) {
        for (std::size_t i = kLags; i < obs.size(); ++i) {
            bool ok = true;
            for (std::size_t k = i - kLags; k <= i && ok; ++k) {
                ok = obs[k].contains("load");
            }
            windows += ok ? 1 : 0;
        }
    }
    return json{{"event", event},
                {"series", series},
                {"source",
                 json{{"kind", "adrf"},
                      {"adrf_id", adrf_instance_id().value_or("")},
                      {"data_set_id", options_.data_set_id},
                      {"records", records}}}};
}

bool Mtlf::trains_on_usage(const std::string& event) const {
    return usage_ != nullptr && event == sbi_gen::NwdafEvent::ABNORMAL_BEHAVIOUR;
}

std::int64_t Mtlf::training_size(const std::string& event) {
    if (trains_on_usage(event)) {
        return usage_->training_size();
    }
    std::int64_t windows = 0;
    training_dataset(event, windows);
    return windows;
}

std::string Mtlf::model_bytes(const json& model) {
    const auto r = call(oauth_adrf_ml_, "GET", model.value("fileUrl", ""), nullptr);
    if (r.status != 200) {
        spdlog::warn("nwdaf-mtlf: cannot read model {} from the ADRF ({})",
                     model.value("modelUniqueId", 0),
                     r.status);
        return {};
    }
    return r.body;
}

// One training run: dataset -> executor -> Nadrf_MLModelManagement -> the shared model record.
bool Mtlf::train(const std::string& event, const char* why) {
    if (!store_.acquire_training_lease(event,
                                       std::chrono::seconds(options_.training_lease_seconds))) {
        return false; // another replica is training this event
    }
    struct Release {
        MlStore& s;
        const std::string& e;
        ~Release() { s.release_training_lease(e); }
    } release{store_, event};

    std::int64_t windows = 0;
    TrainingJob job;
    job.event = event;
    const bool on_usage = trains_on_usage(event);
    const auto current = store_.get_model(event);
    if (on_usage) {
        // Never on made-up data: a policy may follow from this model.
        windows = usage_->training_size();
        job.dataset = json{{"event", event},
                           {"series", usage_->training_data()},
                           {"source", json{{"kind", "charging_records"}, {"records", windows}}}};
        job.min_samples = usage_->options().min_samples;
        job.accuracy_tolerance = usage_->options().accuracy_tolerance;
        job.synthetic_bootstrap = false;
        if (current) {
            job.previous_onnx = model_bytes(*current);
        }
    } else {
        job.dataset = training_dataset(event, windows);
        job.min_samples = options_.min_samples;
        job.accuracy_tolerance = options_.accuracy_tolerance;
    }
    spdlog::info("nwdaf-mtlf: training {} ({}; {} usable windows in the {})",
                 event,
                 why,
                 windows,
                 on_usage ? "charging records" : "ADRF data set");
    auto result = executor_.train(job);
    if (!result) {
        spdlog::error("nwdaf-mtlf: training {} failed: {}", event, result.error());
        if (on_usage) {
            too_little_usage_ = windows;
        }
        return false;
    }
    // ADR-0885: both were judged on the newest data, which neither was trained on. The one in use
    // stays unless the new one is at least as good.
    if (const auto before = result->report.find("previous_accuracy_pct");
        current && before != result->report.end()) {
        const auto old_pct = before->get<std::int64_t>();
        const auto new_pct = result->report.value("accuracy_pct", std::int64_t(0));
        if (new_pct < old_pct) {
            spdlog::warn("nwdaf-mtlf: the new model for {} is right in {}% of the newest cases, "
                         "model {} in {}% -- that one stays in use",
                         event,
                         new_pct,
                         current->value("modelUniqueId", 0),
                         old_pct);
            auto kept = *current;
            kept["trainedAt"] = result->report.value("trained_at", "");
            store_.put_model(event, kept);
            return true;
        }
    }

    // Consumers allowed to retrieve the model: every current subscriber to this event.
    json allow = json::array();
    std::vector<std::string> consumers;
    for (const auto& [id, sub] : store_.all_provision_subscriptions()) {
        const auto c = sub.value("consumer", "");
        if (!c.empty() && std::find(consumers.begin(), consumers.end(), c) == consumers.end()) {
            consumers.push_back(c);
            allow.push_back(json{{"nfInstanceId", c}});
        }
    }
    const auto model_unique_id = store_.next_number();
    json model_entry{{"modelUniqueId", model_unique_id},
                     {"mlModel", base64_encode(result->onnx_bytes)}};
    if (!allow.empty()) {
        model_entry["allowConsumerList"] = allow;
    }
    const auto base = adrf_base();
    if (!base) {
        spdlog::error("nwdaf-mtlf: no ADRF configured to store the trained model (adrf_base_url)");
        return false;
    }
    const json store_request{{"nfInstanceId", options_.instance_id},
                             {"mlModels", json::array({model_entry})}};
    const auto stored = call(oauth_adrf_ml_,
                             "POST",
                             *base + kAdrfMlModelManagementRoot + "/mlmodel-store-records",
                             &store_request);
    if (stored.status != 201) {
        spdlog::error("nwdaf-mtlf: Nadrf_MLModelManagement storage of model {} failed ({} {})",
                      model_unique_id,
                      stored.status,
                      stored.error.empty() ? stored.body : stored.error);
        return false;
    }
    std::string file_url;
    std::string store_trans_id;
    try {
        const auto body = json::parse(stored.body);
        file_url = body.at("mlModelInfo").front().at("mlFileAddr").at("mLModelUrl");
        const auto slash = stored.location.rfind('/');
        store_trans_id =
            slash == std::string::npos ? stored.location : stored.location.substr(slash + 1);
    } catch (const std::exception& e) {
        spdlog::error("nwdaf-mtlf: ADRF storage response unreadable: {}", e.what());
        return false;
    }
    const auto& rep = result->report;
    json record{{"event", event},
                {"modelUniqueId", model_unique_id},
                {"version", store_.next_number()},
                {"storeTransId", store_trans_id},
                {"adrfId", adrf_instance_id().value_or("")},
                {"fileUrl", file_url},
                {"ownerInstanceId", options_.instance_id},
                {"allowedConsumers", consumers},
                {"accuracyPct", rep.value("accuracy_pct", 0)},
                {"accuracyTolerance", rep.value("accuracy_tolerance", 0.0)},
                {"nExamples", rep.value("n_examples", 0)},
                {"nRealWindows", rep.value("n_real_windows", 0)},
                {"nInstances", rep.value("n_instances", 0)},
                {"dataSource", rep.value("data_source", "")},
                {"dataSetId", on_usage ? "chf_features.subscriber_usage" : options_.data_set_id},
                {"mlflowRunId", rep.value("mlflow_run_id", "")},
                {"modelType", rep.value("model_type", "")},
                {"testMaeLoad", rep.value("test_mae_load", 0.0)},
                {"trainedAt", rep.value("trained_at", "")},
                {"retrained", store_.get_model(event).has_value()}};
    store_.put_model(event, record);
    spdlog::info("nwdaf-mtlf: model {} for {} stored at the ADRF ({}; accuracy {}%, {} examples, "
                 "data_source={}, MLflow run {})",
                 model_unique_id,
                 event,
                 store_trans_id,
                 rep.value("accuracy_pct", 0),
                 rep.value("n_examples", 0),
                 rep.value("data_source", ""),
                 rep.value("mlflow_run_id", ""));
    return true;
}

// A consumer that subscribed after the model was stored must be allowed to retrieve it: the
// owning replica re-stores the record with the wider allowConsumerList (Nadrf_MLModelManagement
// update, TS 29.575 4.3.2.2); a non-owning replica (a restarted MTLF has a new nfInstanceId)
// re-trains instead, which yields a record it owns.
bool Mtlf::reconcile_consumers(const std::string& event, const json& model) {
    std::vector<std::string> allowed = model.value("allowedConsumers", std::vector<std::string>());
    std::vector<std::string> missing;
    for (const auto& [id, sub] : store_.all_provision_subscriptions()) {
        const auto c = sub.value("consumer", "");
        if (c.empty()) {
            continue;
        }
        bool wants = false;
        for (const auto& es : sub.at("request").value("mLEventSubscs", json::array())) {
            wants |= es.value("mLEvent", "") == event;
        }
        if (wants && std::find(allowed.begin(), allowed.end(), c) == allowed.end() &&
            std::find(missing.begin(), missing.end(), c) == missing.end()) {
            missing.push_back(c);
        }
    }
    if (missing.empty()) {
        return true;
    }
    if (model.value("ownerInstanceId", "") != options_.instance_id) {
        return train(event, "a new consumer subscribed and this replica does not own the record");
    }
    const auto base = adrf_base();
    if (!base) {
        return false;
    }
    const auto bytes = model_bytes(model);
    if (bytes.empty()) {
        return false;
    }
    for (const auto& c : missing) {
        allowed.push_back(c);
    }
    json allow = json::array();
    for (const auto& c : allowed) {
        allow.push_back(json{{"nfInstanceId", c}});
    }
    const json update{{"nfInstanceId", options_.instance_id},
                      {"mlModels",
                       json::array({json{{"modelUniqueId", model.value("modelUniqueId", 0)},
                                         {"mlModel", base64_encode(bytes)},
                                         {"allowConsumerList", allow}}})}};
    const auto r = call(oauth_adrf_ml_,
                        "PUT",
                        *base + kAdrfMlModelManagementRoot + "/mlmodel-store-records/" +
                            model.value("storeTransId", ""),
                        &update);
    if (r.status != 200 && r.status != 204) {
        spdlog::warn("nwdaf-mtlf: widening the allow list of model {} failed ({})",
                     model.value("modelUniqueId", 0),
                     r.status);
        return false;
    }
    json updated = model;
    updated["allowedConsumers"] = allowed;
    store_.put_model(event, updated);
    return true;
}

// MLEventNotif (TS 29.520 4.5.2.4.2): the ADRF (Set) information and the file address, the
// unique id, the provider, and the lineage as AdditionalMLModelInformation.
json Mtlf::event_notif(const std::string& event,
                       const json& model,
                       const json& sub,
                       bool update) const {
    // Charging records have no event in InputDataInfo (TS 29.520): the statistics name them.
    const bool from_usage = trains_on_usage(event);
    json addr{{"mLModelUrl", model.value("fileUrl", "")}};
    json adrf{{"adrfId", model.value("adrfId", "")},
              {"storTransId", model.value("storeTransId", "")}};
    json stats{{"data_source", model.value("dataSource", "")},
               {"n_examples", model.value("nExamples", 0)},
               {"n_real_windows", model.value("nRealWindows", 0)},
               {"n_instances", model.value("nInstances", 0)},
               {"data_set_id", model.value("dataSetId", "")},
               {"mlflow_run_id", model.value("mlflowRunId", "")},
               {"model_type", model.value("modelType", "")},
               {"accuracy_tolerance", model.value("accuracyTolerance", 0.0)},
               {"test_mae_load", model.value("testMaeLoad", 0.0)},
               {"trained_at", model.value("trainedAt", "")}};
    json add{
        {"modelUniqueId", model.value("modelUniqueId", 0)},
        {"mLFileAddr", addr},
        {"mLModelAdrf", adrf},
        {"modelMetric", sbi_gen::MLModelMetric::ACCURACY},
        {"accMLModel", model.value("accuracyPct", 0)},
        {"modelProviderId", options_.instance_id},
        {"modelUpdateInd", update},
        // TrainInputDataInfo: the input this model was trained on -- the NRF's
        // NotificationEventType stream (DccfEvent.nrfEvent, TS 29.574) -- one entry per
        // NRF event kind the data set carries, and the sidecar's statistics as the
        // free-form dataStatisticsInfos string.
        {"trainInpInfos",
         from_usage
             ? json::array({json{{"dataStatisticsInfos", stats.dump()}}})
             : json::array(
                   {json{{"dataInfo", json{{"inpEvent", json{{"nrfEvent", "NF_REGISTERED"}}}}}},
                    json{
                        {"dataInfo", json{{"inpEvent", json{{"nrfEvent", "NF_PROFILE_CHANGED"}}}}}},
                    json{{"dataInfo", json{{"inpEvent", json{{"nrfEvent", "NF_DEREGISTERED"}}}}},
                         {"dataStatisticsInfos", stats.dump()}}})}};
    json n{{"event", event},
           {"mLFileAddr", addr},
           {"mLModelAdrf", adrf},
           {"modelUniqueId", model.value("modelUniqueId", 0)},
           {"modelProviderId", options_.instance_id},
           {"modelUpdateInd", update},
           {"addModelInfo", json::array({add})}};
    if (sub.at("request").contains("notifCorreId")) {
        n["notifCorreId"] = sub.at("request").at("notifCorreId");
    }
    return n;
}

// Nnwdaf_MLModelProvision_Notify: everything this subscription has not yet been told.
// A model notification for a training subscription: NwdafMLModelTrainNotif with mLModelInfos
// (MLEventNotif, the same shape the provision service sends) and the mandatory notifCorreId.
// Sent once per model version per event, and again when the model is re-trained
// (modelUpdateInd). Delay, status-report and termination notifications belong to the
// federated-learning increments and are not sent (ADR-0471).
void Mtlf::deliver_training(const std::string& sub_id, json sub) {
    if (fl_executor_ != nullptr && sub.at("request").contains("mlCorreId")) {
        deliver_fl_round(sub_id, std::move(sub));
        return;
    }
    json infos = json::array();
    json delivered = sub.value("delivered", json::object());
    for (const auto& es : sub.at("request").value("mLEventSubscs", json::array())) {
        const auto event = es.value("mLEvent", "");
        const auto model = store_.get_model(event);
        if (!model) {
            continue;
        }
        const auto version = model->value("version", std::int64_t(0));
        const auto seen = delivered.value(event, std::int64_t(0));
        if (seen >= version) {
            continue;
        }
        infos.push_back(event_notif(event, *model, sub, seen != 0));
        delivered[event] = version;
    }
    if (infos.empty()) {
        return;
    }
    const json body{{"notifCorreId", sub.at("request").at("notifCorreId")},
                    {"mLModelInfos", infos}};
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = sub.at("request").at("notifUri").get<std::string>();
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace(sbi_core::headers::kCallback, kTrainingCallback);
    req.body = body.dump();
    long status = -1;
    {
        const std::lock_guard<std::mutex> lock(client_mutex_);
        if (auto resp = client_.send(req); resp) {
            status = resp->status;
        }
    }
    if (status >= 200 && status < 300) {
        sub["delivered"] = delivered;
        store_.replace_training_subscription(sub_id, sub); // gone means unsubscribed meanwhile
    } else {
        spdlog::warn("nwdaf-mtlf: Nnwdaf_MLModelTraining_Notify for {} to {} failed ({})",
                     sub_id,
                     req.url,
                     status);
    }
}

// One federated-learning round (TS 23.288 6.2C.2.2 steps 3-4, TS 29.520): run once per roundInd,
// then notify the FL Server with the interim model or a DelayEventNotif. The round is bookkept
// in the subscription ("flRoundDone"), so a re-delivery tick does not train the same round twice.
// Simplification: the round runs on the delivery loop's thread, so a long round delays the other
// deliveries of that tick (bounded by training.timeout_seconds).
void Mtlf::deliver_fl_round(const std::string& sub_id, json sub) {
    const auto& request = sub.at("request");
    const auto round = request.value("roundInd", std::int64_t(0));
    if (sub.value("flRoundDone", std::int64_t(-1)) == round) {
        return;
    }
    std::string event;
    for (const auto& es : request.value("mLEventSubscs", json::array())) {
        event = es.value("mLEvent", "");
        break;
    }
    std::int64_t windows = 0;
    const auto dataset = training_dataset(event, windows);
    const auto outcome = run_fl_round(request, dataset, *fl_executor_, fl_options_);
    spdlog::info("nwdaf-mtlf: FL round {} of {} for {}: {} ({})",
                 round,
                 request.value("mlCorreId", ""),
                 event,
                 static_cast<int>(outcome.kind),
                 outcome.detail);
    if (!outcome.notification.is_null()) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = request.at("notifUri").get<std::string>();
        req.headers.emplace("content-type", "application/json");
        req.headers.emplace(sbi_core::headers::kCallback, kTrainingCallback);
        req.body = outcome.notification.dump();
        long status = -1;
        {
            const std::lock_guard<std::mutex> lock(client_mutex_);
            if (auto resp = client_.send(req); resp) {
                status = resp->status;
            }
        }
        if (status < 200 || status >= 300) {
            spdlog::warn("nwdaf-mtlf: FL notification for {} to {} failed ({}); round {} retried",
                         sub_id,
                         req.url,
                         status,
                         round);
            return; // the round is retried on the next tick
        }
    }
    sub["flRoundDone"] = round;
    store_.replace_training_subscription(sub_id, sub);
}

// ---- Federated-learning SERVER (ADR-0471 increment 4) -----------------------------------------
// TS 23.288 6.2C.2.2: discover FL clients, subscribe each (round 1) / merge-patch it (later rounds)
// with the global model, collect the interim models from the notification callback, aggregate
// (FedAvg, the sidecar), repeat, then end every client's subscription with FL_FINISHED and the
// final model. Project simplifications are listed in ADR-0471; the main ones: the callback route
// is unauthenticated (like every other callback in this NF), a client that misses a round is
// dropped from that round only, and the final model is not used by the AnLF's inference.
std::string Mtlf::run_federation(const FlFederation& fed, std::atomic<bool>& running) {
    const auto disc = call(oauth_disc_,
                           "GET",
                           options_.nrf_base + kNrfDiscRoot +
                               "/nf-instances?target-nf-type=NWDAF&requester-nf-type=NWDAF",
                           nullptr);
    if (disc.status != 200) {
        return "NRF discovery of FL clients failed (" + std::to_string(disc.status) + ")";
    }
    std::vector<FlClientRef> clients;
    try {
        clients = select_fl_clients(json::parse(disc.body).value("nfInstances", json::array()),
                                    fed.event,
                                    options_.instance_id);
    } catch (const std::exception& e) {
        return std::string("NRF discovery response unreadable: ") + e.what();
    }
    if (static_cast<int>(clients.size()) < fed.min_clients) {
        return "only " + std::to_string(clients.size()) + " FL client(s) at the NRF, " +
               std::to_string(fed.min_clients) + " needed";
    }
    const auto stamp = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
    struct Member {
        FlClientRef ref;
        std::string notif_corre_id;
        std::string subscription_url; // empty until the round-1 subscription exists
        bool active = true;
    };
    std::vector<Member> members;
    for (std::size_t i = 0; i < clients.size(); ++i) {
        members.push_back(
            Member{clients[i], fed.ml_corre_id + "-" + stamp + "-" + std::to_string(i), "", true});
    }
    const std::string root = "/nnwdaf-mlmodeltraining/v1";
    json global = nullptr;
    std::string outcome;

    for (int round = 1; round <= fed.rounds && running; ++round) {
        {
            const std::lock_guard<std::mutex> lock(fl_mutex_);
            for (auto& m : members) {
                if (m.active) {
                    fl_slots_[m.notif_corre_id] =
                        FlSlot{round, m.notif_corre_id, fed, std::nullopt};
                }
            }
        }
        for (auto& m : members) {
            if (!m.active) {
                continue;
            }
            Call r;
            if (round == 1) {
                const auto sub = build_round_subscription(fed,
                                                          round,
                                                          global,
                                                          options_.self_base + root +
                                                              "/fl-callbacks/" + m.notif_corre_id,
                                                          m.notif_corre_id);
                r = call(oauth_fl_client_, "POST", m.ref.base_url + root + "/subscriptions", &sub);
                if (r.status == 201 && !r.location.empty()) {
                    // The NWDAF's Location is a path; make it absolute at the client that sent it.
                    m.subscription_url =
                        r.location.rfind("http", 0) == 0 ? r.location : m.ref.base_url + r.location;
                }
            } else {
                const auto patch = build_round_patch(fed, round, global);
                r = call(oauth_fl_client_, "PATCH", m.subscription_url, &patch);
            }
            if (r.status != 200 && r.status != 201) {
                spdlog::warn("nwdaf-mtlf: FL {} round {}: client {} refused ({} {})",
                             fed.ml_corre_id,
                             round,
                             m.ref.nf_instance_id,
                             r.status,
                             r.error.empty() ? r.body : r.error);
                m.active = false;
            }
        }
        // Collect until every active client answered or maxResTime + grace passed.
        const auto deadline =
            std::chrono::steady_clock::now() +
            std::chrono::seconds(fed.max_res_time_s + fl_server_options_.round_grace_seconds);
        std::vector<json> updates;
        {
            std::unique_lock<std::mutex> lock(fl_mutex_);
            const auto all_in = [&] {
                return std::all_of(members.begin(), members.end(), [&](const Member& m) {
                    return !m.active || fl_slots_.at(m.notif_corre_id).result.has_value();
                });
            };
            while (running && !all_in() && std::chrono::steady_clock::now() < deadline) {
                fl_cv_.wait_for(lock, std::chrono::seconds(1));
            }
            for (auto& m : members) {
                if (!m.active) {
                    continue;
                }
                const auto& slot = fl_slots_.at(m.notif_corre_id);
                if (slot.result && slot.result->has_value()) {
                    updates.push_back(json{{"model", (*slot.result)->model},
                                           {"n_samples", (*slot.result)->n_samples}});
                } else {
                    spdlog::warn("nwdaf-mtlf: FL {} round {}: client {} gave no usable update ({})",
                                 fed.ml_corre_id,
                                 round,
                                 m.ref.nf_instance_id,
                                 slot.result ? slot.result->error() : "no notification in time");
                }
            }
        }
        if (static_cast<int>(updates.size()) < fed.min_clients) {
            outcome = "round " + std::to_string(round) + ": " + std::to_string(updates.size()) +
                      " usable update(s), " + std::to_string(fed.min_clients) + " needed";
            break;
        }
        auto aggregated = fl_aggregator_->aggregate(updates);
        if (!aggregated) {
            outcome =
                "round " + std::to_string(round) + " aggregation failed: " + aggregated.error();
            break;
        }
        global = *aggregated;
        spdlog::info("nwdaf-mtlf: FL {} round {}/{} aggregated {} client update(s)",
                     fed.ml_corre_id,
                     round,
                     fed.rounds,
                     updates.size());
        if (round == fed.rounds) {
            outcome = "completed";
        }
    }
    if (outcome.empty()) {
        outcome = "stopped";
    }

    // End every client's subscription (6.2C.2.2 step 9): FL_FINISHED + the final model on success,
    // OTHER otherwise.
    const bool finished = outcome == "completed";
    for (auto& m : members) {
        if (m.subscription_url.empty()) {
            continue;
        }
        json term{{"termCause", finished ? "FL_FINISHED" : "OTHER"}};
        if (finished) {
            term["mLModelInfos"] = json::array(
                {json{{"event", fed.event}, {"mlFile", fl_base64_encode(global.dump())}}});
        }
        static_cast<void>(
            call(oauth_fl_client_, "POST", m.subscription_url + "/unsubscribe-info", &term));
    }
    {
        const std::lock_guard<std::mutex> lock(fl_mutex_);
        for (const auto& m : members) {
            fl_slots_.erase(m.notif_corre_id);
        }
    }
    if (finished) {
        json record{{"event", fed.event},
                    {"mlCorreId", fed.ml_corre_id},
                    {"model", global},
                    {"rounds", fed.rounds},
                    {"clients", static_cast<int>(members.size())},
                    {"completedAt", sbi_core::format_rfc3339(std::chrono::system_clock::now())}};
        store_.put_fl_global(fed.event, record);
    }
    return outcome;
}

void Mtlf::fl_server_loop(std::atomic<bool>& running) {
    while (running) {
        for (const auto& fed : fl_server_options_.federations) {
            if (!running) {
                break;
            }
            try {
                const auto outcome = run_federation(fed, running);
                spdlog::info(
                    "nwdaf-mtlf: federation {} ({}): {}", fed.ml_corre_id, fed.event, outcome);
            } catch (const std::exception& e) {
                spdlog::warn("nwdaf-mtlf: federation {} failed: {}", fed.ml_corre_id, e.what());
            }
        }
        if (fl_server_options_.repeat_interval_seconds <= 0) {
            return;
        }
        for (long s = 0; s < fl_server_options_.repeat_interval_seconds && running; ++s) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}

json Mtlf::training_representation(const json& sub) const {
    json body = sub.at("request");
    body.erase("immReport");
    if (!body.value("eventReq", json::object()).value("immRep", false)) {
        return body;
    }
    json infos = json::array();
    for (const auto& es : body.value("mLEventSubscs", json::array())) {
        const auto event = es.value("mLEvent", "");
        if (const auto model = store_.get_model(event)) {
            infos.push_back(event_notif(event, *model, sub, false));
        }
    }
    if (!infos.empty()) {
        body["immReport"] =
            json{{"notifCorreId", body.at("notifCorreId")}, {"mLModelInfos", infos}};
    }
    return body;
}

void Mtlf::deliver(const std::string& sub_id, json sub) {
    json notifs = json::array();
    json delivered = sub.value("delivered", json::object());
    for (const auto& es : sub.at("request").value("mLEventSubscs", json::array())) {
        const auto event = es.value("mLEvent", "");
        const auto model = store_.get_model(event);
        if (!model) {
            continue;
        }
        const auto version = model->value("version", std::int64_t(0));
        const auto seen = delivered.value(event, std::int64_t(0));
        if (seen >= version) {
            continue;
        }
        notifs.push_back(event_notif(event, *model, sub, seen != 0));
        delivered[event] = version;
    }
    if (notifs.empty()) {
        return;
    }
    // The callback body is array(NwdafMLModelProvNotif) per the YAML.
    const json body = json::array({json{{"subscriptionId", sub_id}, {"eventNotifs", notifs}}});
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = sub.at("request").at("notifUri").get<std::string>();
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace(sbi_core::headers::kCallback, kProvisionCallback);
    req.body = body.dump();
    long status = -1;
    {
        const std::lock_guard<std::mutex> lock(client_mutex_);
        if (auto resp = client_.send(req); resp) {
            status = resp->status;
        }
    }
    if (status >= 200 && status < 300) {
        sub["delivered"] = delivered;
        store_.replace_provision_subscription(sub_id, sub); // XX: gone means unsubscribed meanwhile
    } else {
        spdlog::warn("nwdaf-mtlf: Nnwdaf_MLModelProvision_Notify for {} to {} failed ({})",
                     sub_id,
                     req.url,
                     status);
    }
}

void Mtlf::run(std::atomic<bool>& running, const std::function<bool(std::int64_t)>& pause) {
    std::thread fl_thread;
    if (fl_aggregator_ != nullptr && !fl_server_options_.federations.empty()) {
        fl_thread = std::thread([this, &running] { fl_server_loop(running); });
    }
    struct Join {
        std::thread& t;
        ~Join() {
            if (t.joinable()) {
                t.join();
            }
        }
    } join_fl{fl_thread};
    while (running) {
        try {
            for (const auto& event : options_.events) {
                const bool on_usage = trains_on_usage(event);
                if (!on_usage) {
                    ensure_storage_subscription(event);
                }
                auto model = store_.get_model(event);
                bool subscribed = false;
                for (const auto& [id, sub] : store_.all_provision_subscriptions()) {
                    for (const auto& es : sub.at("request").value("mLEventSubscs", json::array())) {
                        subscribed |= es.value("mLEvent", "") == event;
                    }
                }
                if (!model) {
                    // Too little usage: tried again when there is a tenth more.
                    const auto size = subscribed && on_usage ? training_size(event) : 0;
                    if (subscribed &&
                        (!on_usage || (size >= usage_->options().min_samples &&
                                       size > too_little_usage_ + too_little_usage_ / 10))) {
                        train(event, "first subscription, no model yet");
                    }
                } else {
                    // Re-train when the data set grew enough, or on the time interval.
                    const auto now = std::chrono::system_clock::now();
                    const auto trained_at = sbi_core::parse_rfc3339(model->value("trainedAt", ""));
                    // Usage: always new records, and more data to read; only by the time.
                    const auto interval = on_usage ? usage_->options().retrain_seconds
                                                   : options_.retrain_interval_seconds;
                    const bool due_by_time = interval > 0 && trained_at &&
                                             now - *trained_at > std::chrono::seconds(interval);
                    bool due_by_data = false;
                    if (!on_usage && options_.retrain_min_new_windows > 0) {
                        // counts, no Python
                        due_by_data =
                            training_size(event) - model->value("nRealWindows", std::int64_t(0)) >=
                            options_.retrain_min_new_windows;
                    }
                    // ADR-0370: an AnLF reported the model degraded (6.2E.3.3 step 8) -> step 9.
                    bool due_by_accuracy = false;
                    if (const auto degraded = store_.get_degraded(event)) {
                        const bool cooled =
                            !trained_at ||
                            now - *trained_at >
                                std::chrono::seconds(on_usage ? interval
                                                              : options_.retrain_cooldown_seconds);
                        due_by_accuracy = degraded->value("modelUniqueId", std::int64_t(0)) ==
                                              model->value("modelUniqueId", std::int64_t(0)) &&
                                          cooled;
                        if (degraded->value("modelUniqueId", std::int64_t(0)) !=
                            model->value("modelUniqueId", std::int64_t(0))) {
                            store_.clear_degraded(event); // about a model already replaced
                        }
                    }
                    if (due_by_accuracy) {
                        if (train(event, "accuracy below threshold reported by an AnLF")) {
                            store_.clear_degraded(event);
                        }
                    } else if (due_by_data) {
                        train(event, "there is more data");
                    } else if (due_by_time) {
                        train(event, "retrain interval elapsed");
                    }
                }
                // Before anyone is told about a model, every current subscriber must be able
                // to retrieve it.
                if (const auto current = store_.get_model(event)) {
                    reconcile_consumers(event, *current);
                }
            }
            // Lease slightly shorter than the tick so the next tick can claim afresh; the
            // `delivered` version keeps a re-delivery idempotent, the lease keeps N replicas
            // from all POSTing the same model in the same tick.
            const auto lease =
                std::chrono::milliseconds(options_.check_interval_seconds * 1000 * 9 / 10);
            for (auto& [id, sub] : store_.all_provision_subscriptions()) {
                if (store_.claim_delivery(id, lease)) {
                    deliver(id, sub);
                }
            }
            for (auto& [id, sub] : store_.all_training_subscriptions()) {
                if (store_.claim_delivery(id, lease)) {
                    deliver_training(id, sub);
                }
            }
            reconcile_registrations();
        } catch (const std::exception& e) {
            spdlog::warn("nwdaf-mtlf: loop iteration failed: {}", e.what());
        }
        if (!pause(options_.check_interval_seconds)) {
            break;
        }
    }
}

// The AnLF's Nnwdaf_MLModelMonitor endpoint, from its NRF profile: nfServices[] named
// nnwdaf-mlmodelmonitor, its scheme and first ipEndPoint (TS 29.510 NFService) -- the "service
// discovery procedure at the NRF" 6.2E.3.3 allows for finding the subscription endpoint. It is an
// NFDiscovery (SearchResult.nfInstances, picked by nfInstanceId), not an NFManagement profile
// read: the token this MTLF holds is for nnrf-disc, and the NRF enforces scope (ADR-0499).
std::optional<std::string> Mtlf::anlf_monitor_base(const std::string& nf_instance_id) {
    const auto r = call(oauth_disc_,
                        "GET",
                        options_.nrf_base + kNrfDiscRoot +
                            "/nf-instances?target-nf-type=NWDAF&requester-nf-type=NWDAF",
                        nullptr);
    if (r.status != 200) {
        return std::nullopt;
    }
    try {
        json profile = json::object();
        for (const auto& p : json::parse(r.body).value("nfInstances", json::array())) {
            if (p.value("nfInstanceId", "") == nf_instance_id) {
                profile = p;
            }
        }
        for (const auto& svc : profile.value("nfServices", json::array())) {
            if (svc.value("serviceName", "") != "nnwdaf-mlmodelmonitor") {
                continue;
            }
            for (const auto& ep : svc.value("ipEndPoints", json::array())) {
                if (ep.contains("ipv4Address") && ep.contains("port")) {
                    return svc.value("scheme", "https") + "://" +
                           ep.at("ipv4Address").get<std::string>() + ":" +
                           std::to_string(ep.at("port").get<int>());
                }
            }
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

// 6.2E.3.3 steps 0-2: for every registration this MTLF has not subscribed for yet, subscribe at
// the registering AnLF for the accuracy of that model (Nnwdaf_MLModelMonitor_Subscribe).
void Mtlf::reconcile_registrations() {
    for (auto& [id, reg] : store_.all_registrations()) {
        if (!reg.value("subscriptionUri", "").empty()) {
            continue;
        }
        const auto& request = reg.at("request");
        const auto consumer = request.value("consumerId", "");
        if (consumer.empty()) {
            continue; // consumerSetId-only registrations: no single endpoint to subscribe at
        }
        const auto base = anlf_monitor_base(consumer);
        if (!base) {
            if (reg.value("resolveFailures", 0) % 12 == 0) {
                spdlog::info("nwdaf-mtlf: registration {} -- no nnwdaf-mlmodelmonitor endpoint "
                             "for AnLF {} in its NRF profile yet",
                             id,
                             consumer);
            }
            reg["resolveFailures"] = reg.value("resolveFailures", 0) + 1;
            store_.put_registration(id, reg);
            continue;
        }
        json sub{{"modelIds", json::array({request.at("modelId")})},
                 {"notificationUri", options_.self_base + kInboundPrefix + "/ml-monitor"},
                 {"notifCorrId", id},
                 {"modelMetric", sbi_gen::MLModelMetric::ACCURACY},
                 {"accuThreshold", options_.accuracy_threshold},
                 {"eventReportReq", json{{"immRep", true}}}};
        if (request.contains("mLEvent")) {
            sub["mLEvent"] = request.at("mLEvent");
        }
        const auto r =
            call(oauth_anlf_monitor_, "POST", *base + kMonitorRoot + "/subscriptions", &sub);
        if (r.status != 201) {
            spdlog::warn("nwdaf-mtlf: Nnwdaf_MLModelMonitor_Subscribe at {} for registration {} "
                         "failed ({} {})",
                         *base,
                         id,
                         r.status,
                         r.error.empty() ? r.body : r.error);
            continue;
        }
        std::string uri = r.location;
        if (!uri.empty() && uri.front() == '/') {
            uri = *base + uri;
        }
        reg["subscriptionUri"] = uri;
        store_.put_registration(id, reg);
        spdlog::info("nwdaf-mtlf: monitoring the accuracy of model {} at AnLF {} ({})",
                     request.at("modelId").dump(),
                     consumer,
                     uri);
        try {
            const auto body = json::parse(r.body);
            if (body.contains("immReport")) {
                on_monitor_notification(body.at("immReport"));
            }
        } catch (const std::exception&) {
        }
    }
}

void Mtlf::unsubscribe_monitor(const json& registration) {
    const auto uri = registration.value("subscriptionUri", "");
    if (uri.empty()) {
        return;
    }
    static_cast<void>(call(oauth_anlf_monitor_, "DELETE", uri, nullptr));
}

// Nnwdaf_MLModelMonitor_Notify received (4.7.2.6.2): accuracy below the threshold, or the
// AnLF's own accuMeetInd=false, declares the current model of that event degraded; the training
// loop re-trains it (6.2E.3.3 steps 8-9). anaFeedbacks are stored with the notification and
// not acted on (disclosed, ADR-0370).
void Mtlf::on_monitor_notification(const json& body) {
    for (const auto& info : body.value("modelAccuInfos", json::array())) {
        const auto model_id = info.value("modelId", std::int64_t(0));
        for (const auto& event : options_.events) {
            const auto model = store_.get_model(event);
            if (!model || model->value("modelUniqueId", std::int64_t(0)) != model_id) {
                continue;
            }
            const auto acc = info.value("mlModelAcc", std::int64_t(-1));
            const bool meets =
                body.value("accuMeetInd", acc < 0 || acc >= options_.accuracy_threshold);
            spdlog::info("nwdaf-mtlf: accuracy of model {} ({}) reported: {}% over {} inferences, "
                         "deviation {:.1f}, {}",
                         model_id,
                         event,
                         acc,
                         info.value("inferenceNum", std::int64_t(0)),
                         info.value("deviation", 0.0),
                         meets ? "meets the threshold" : "DEGRADED");
            if (!meets) {
                json marker = info;
                marker["modelUniqueId"] = model_id;
                marker["notifCorrId"] = body.value("notifCorrId", "");
                marker["accuMeetInd"] = body.value("accuMeetInd", false);
                if (body.contains("anaFeedbacks")) {
                    marker["anaFeedbacks"] = body.at("anaFeedbacks");
                }
                store_.put_degraded(event, marker);
            }
        }
    }
}

void Mtlf::install_routes(sbi_core::http2::Server& server) {
    // Validation shared by create and update: the YAML's shape, then the events this MTLF can
    // provide models for. Events it cannot go to failEventReports (4.5.2.2.2); none accepted is
    // the spec's 500 UNAVAILABLE_ML_MODEL_FOR_ALLEVENTS.
    const auto validate = [this](const sbi_core::http2::Request& req,
                                 json& record,
                                 std::optional<sbi_core::http2::Response>& err) {
        sbi_core::http2::Response bad;
        auto dto = sbi_core::http2::parse_json_body<sbi_gen::NwdafMLModelProvSubsc>(req, bad);
        if (!dto) {
            err = bad;
            return;
        }
        json request = json::parse(req.body);
        json failures = json::array();
        int accepted = 0;
        for (std::size_t i = 0; i < dto->mLEventSubscs.size(); ++i) {
            const auto& es = dto->mLEventSubscs[i];
            if (es.posModelReqInd.value_or(false)) {
                failures.push_back(
                    json{{"event", es.mLEvent ? json(es.mLEvent->value) : json()},
                         {"failureCode",
                          sbi_gen::FailureCode_Nnwdaf_MLModelProvision::UNAVAILABLE_ML_MODEL}});
                continue; // Ue_Positioning models: not trained here
            }
            if (!es.mLEvent) {
                err =
                    problem(400,
                            "Bad Request",
                            "MLEventSubscription requires mLEvent and mLEventFilter, or "
                            "posModelReqInd",
                            "MANDATORY_IE_MISSING",
                            {sbi_core::invalid_body_ie(
                                json::json_pointer("/mLEventSubscs") / i / "mLEvent", "missing")});
                return;
            }
            if (trains(es.mLEvent->value)) {
                ++accepted;
            } else {
                failures.push_back(
                    json{{"event", es.mLEvent->value},
                         {"failureCode",
                          sbi_gen::FailureCode_Nnwdaf_MLModelProvision::UNAVAILABLE_ML_MODEL}});
            }
        }
        if (accepted == 0) {
            err = problem(500,
                          "Internal Server Error",
                          "no ML model is available for any of the requested events; this MTLF "
                          "trains " +
                              json(options_.events).dump(),
                          "UNAVAILABLE_ML_MODEL_FOR_ALLEVENTS");
            return;
        }
        request.erase("failEventReports");
        request.erase("mLEventNotifs");
        if (!failures.empty()) {
            request["failEventReports"] = failures;
        }
        const auto auth = check_bearer(req, verifier_);
        record = json{{"request", request},
                      {"consumer", (auth && auth->valid) ? auth->subject : std::string()},
                      {"delivered", json::object()}};
    };

    // The representation returned: the request, with immediate reports when asked and
    // available (immRep, 4.5.2.2.2).
    const auto representation = [this](const std::string& id, json& record) {
        json body = record.at("request");
        const bool imm = body.value("eventReq", json::object()).value("immRep", false);
        if (imm) {
            json notifs = json::array();
            json delivered = record.value("delivered", json::object());
            for (const auto& es : body.value("mLEventSubscs", json::array())) {
                const auto event = es.value("mLEvent", "");
                if (const auto model = store_.get_model(event)) {
                    notifs.push_back(event_notif(event, *model, record, false));
                    delivered[event] = model->value("version", std::int64_t(0));
                }
            }
            if (!notifs.empty()) {
                body["mLEventNotifs"] = notifs;
                record["delivered"] = delivered;
                store_.replace_provision_subscription(id, record);
            }
        }
        return body;
    };

    server.add_route("POST",
                     std::string(kProvisionRoot) + "/subscriptions",
                     [=, this](const sbi_core::http2::Request& req) {
                         json record;
                         std::optional<sbi_core::http2::Response> err;
                         validate(req, record, err);
                         if (err) {
                             return *err;
                         }
                         const auto id = store_.create_provision_subscription(record);
                         auto resp = json_response(201, representation(id, record));
                         resp.headers.emplace("location",
                                              std::string(kProvisionRoot) + "/subscriptions/" + id);
                         return resp;
                     });

    server.add_route(
        "PUT",
        std::string(kProvisionRoot) + "/subscriptions/{subscriptionId}",
        [=, this](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            auto existing = store_.get_provision_subscription(id);
            if (!existing) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model provision subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            json record;
            std::optional<sbi_core::http2::Response> err;
            validate(req, record, err);
            if (err) {
                return *err;
            }
            // A modification keeps what was already delivered: a re-trained model is
            // notified as an update, not as a first provision.
            record["delivered"] = existing->value("delivered", json::object());
            if (!store_.replace_provision_subscription(id, record)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model provision subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return json_response(200, representation(id, record));
        });

    server.add_route("DELETE",
                     std::string(kProvisionRoot) + "/subscriptions/{subscriptionId}",
                     [this](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!store_.remove_provision_subscription(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "no ML model provision subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // ---- Nnwdaf_MLModelMonitor_Register / _Deregister (ADR-0370; 4.7.2.2-4.7.2.3) -------------
    server.add_route(
        "POST",
        std::string(kMonitorRoot) + "/registrations",
        [this](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response bad;
            auto dto = sbi_core::http2::parse_json_body<sbi_gen::MLModelMonitorReg>(req, bad);
            if (!dto) {
                return bad;
            }
            if (!dto->modelId) {
                return problem(400,
                               "Bad Request",
                               "modelId is required",
                               "MANDATORY_IE_MISSING",
                               {sbi_core::invalid_body_ie(json::json_pointer("/modelId"))});
            }
            if (dto->consumerId.has_value() == dto->consumerSetId.has_value()) {
                // Both absent is MANDATORY_IE_MISSING (NOTE 1: name both); both present is
                // INVALID_MSG_FORMAT, which NOTE 1 does not cover.
                std::vector<sbi_core::InvalidParam> missing;
                if (!dto->consumerId) {
                    const std::string reason = "missing; one of consumerId, consumerSetId is "
                                               "required";
                    missing = {
                        sbi_core::invalid_body_ie(json::json_pointer("/consumerId"), reason),
                        sbi_core::invalid_body_ie(json::json_pointer("/consumerSetId"), reason)};
                }
                return problem(400,
                               "Bad Request",
                               "exactly one of consumerId, consumerSetId (MLModelMonitorReg oneOf)",
                               dto->consumerId ? "INVALID_MSG_FORMAT" : "MANDATORY_IE_MISSING",
                               std::move(missing));
            }
            const json request = json::parse(req.body);
            const auto auth = check_bearer(req, verifier_);
            const auto id = store_.create_registration(
                json{{"request", request},
                     {"registrant", (auth && auth->valid) ? auth->subject : std::string()}});
            spdlog::info("nwdaf-mtlf: AnLF {} registered its use of model {} ({})",
                         request.value("consumerId", request.value("consumerSetId", "?")),
                         request.at("modelId").dump(),
                         id);
            auto resp = json_response(201, request);
            resp.headers.emplace("location", std::string(kMonitorRoot) + "/registrations/" + id);
            return resp;
        });

    server.add_route(
        "DELETE",
        std::string(kMonitorRoot) + "/registrations/{registrationId}",
        [this](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("registrationId");
            const auto reg = store_.get_registration(id);
            if (!reg || !store_.remove_registration(id)) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "no ML model monitoring registration " + id, std::nullopt);
            }
            unsubscribe_monitor(*reg);
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    // ---- inbound: Nnwdaf_MLModelMonitor_Notify from an AnLF ----------------------------------
    server.add_route(
        "POST",
        std::string(kInboundPrefix) + "/ml-monitor",
        [this](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response bad;
            auto dto = sbi_core::http2::parse_json_body<sbi_gen::MLModelMonitorNotify>(req, bad);
            if (!dto) {
                return bad;
            }
            if (!dto->modelAccuInfos && !dto->anaFeedbacks) {
                const std::string reason =
                    "missing; at least one of modelAccuInfos, anaFeedbacks is required";
                return problem(
                    400,
                    "Bad Request",
                    "modelAccuInfos or anaFeedbacks is required (MLModelMonitorNotify "
                    "anyOf)",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/modelAccuInfos"), reason),
                     sbi_core::invalid_body_ie(json::json_pointer("/anaFeedbacks"), reason)});
            }
            try {
                on_monitor_notification(json::parse(req.body));
            } catch (const std::exception& e) {
                return sbi_core::http2::problem_response(
                    500, "Internal Server Error", e.what(), "SYSTEM_FAILURE");
            }
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        },
        // ADR-0499: TS 33.501 13.4.1.0: OAuth 2.0 does not apply to the notification operation.
        sbi_core::http2::RouteAuth::None);

    install_training_routes(server);
}

// ---- Nnwdaf_MLModelTraining subscription CRUD (ADR-0471) --------------------------------------
// TS 29.520 YAML TS29520_Nnwdaf_MLModelTraining.yaml (v1.1.0), TS 23.288 7.10.2 / 7.10.3.
// STUB / NOT YET DONE, disclosed: this stores and serves the subscription resource only.
//   * Only the model notification (mLModelInfos + notifCorreId) and immReport are produced; no
//     delayEventNotif, statusReport or termTrainReq is ever sent.
//   * The federated-learning fields (mlCorreId, roundInd, skipFlInd, mLAccChkFlg, mLPreFlag,
//     mLTrainRepInfo, tgtRepUe, mLModelTrainInfos) are accepted and stored but not acted on.
//   * UnsubscribeInfo (termCause) removes the subscription; it does not terminate any FL round.
void Mtlf::install_training_routes(sbi_core::http2::Server& server) {
    const std::string root = kTrainingRoot;

    // Shared by POST and PUT: the YAML's shape (required mLEventSubscs, notifUri, notifCorreId),
    // then the events this MTLF trains models for. Events it does not go to failEventReports
    // (FailureEventInfoForMLModelTrain); none accepted is a 500.
    const auto validate = [this](const sbi_core::http2::Request& req,
                                 json& record,
                                 std::optional<sbi_core::http2::Response>& err) {
        sbi_core::http2::Response bad;
        auto dto = sbi_core::http2::parse_json_body<sbi_gen::NwdafMLModelTrainSubsc>(req, bad);
        if (!dto) {
            err = bad;
            return;
        }
        json request = json::parse(req.body);
        for (const char* required : {"mLEventSubscs", "notifUri", "notifCorreId"}) {
            if (!request.contains(required)) {
                err = problem(
                    400,
                    "Bad Request",
                    std::string(required) + " is required (NwdafMLModelTrainSubsc)",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer() / required, "missing")});
                return;
            }
        }
        json failures = json::array();
        int accepted = 0;
        const json& subscs = request.at("mLEventSubscs");
        for (std::size_t i = 0; i < subscs.size(); ++i) {
            const json& es = subscs[i];
            const auto event = es.value("mLEvent", "");
            if (!event.empty() && trains(event)) {
                ++accepted;
            } else {
                // FailureEventInfoForMLModelTrain: mLTrainEvent and failureCodeTrain are both
                // required by the YAML. mLTrainEvent is a NwdafEvent, so an absent mLEvent has
                // nothing to put there and is a 400 instead.
                if (event.empty()) {
                    err = problem(
                        400,
                        "Bad Request",
                        "MLEventSubscription requires mLEvent (NwdafMLModelTrainSubsc)",
                        "MANDATORY_IE_MISSING",
                        {sbi_core::invalid_body_ie(
                            json::json_pointer("/mLEventSubscs") / i / "mLEvent", "missing")});
                    return;
                }
                failures.push_back(json{
                    {"mLTrainEvent", event},
                    {"failureCodeTrain", sbi_gen::FailureCodeTrain::UNAVAILABLE_ML_MODEL_TRAIN}});
            }
        }
        if (accepted == 0) {
            // TS 29.520 table 5.5.7.3-1 (Nnwdaf_MLModelTraining): not the Provision service's
            // UNAVAILABLE_ML_MODEL_FOR_ALLEVENTS.
            err = problem(500,
                          "Internal Server Error",
                          "this MTLF trains no model for any requested event; it trains " +
                              json(options_.events).dump(),
                          "UNAVAILABLE_ML_MODEL_TRAINING_FOR_ALLEVENTS");
            return;
        }
        request.erase("failEventReports");
        if (!failures.empty()) {
            request["failEventReports"] = failures;
        }
        const auto auth = check_bearer(req, verifier_);
        record = json{{"request", request},
                      {"consumer", (auth && auth->valid) ? auth->subject : std::string()}};
    };

    server.add_route(
        "POST", root + "/subscriptions", [=, this](const sbi_core::http2::Request& req) {
            json record;
            std::optional<sbi_core::http2::Response> err;
            validate(req, record, err);
            if (err) {
                return *err;
            }
            const auto id = store_.create_training_subscription(record);
            auto resp = json_response(201, training_representation(record));
            resp.headers.emplace("location", root + "/subscriptions/" + id);
            return resp;
        });

    server.add_route(
        "PUT",
        root + "/subscriptions/{subscriptionId}",
        [=, this](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            const auto existing = store_.get_training_subscription(id);
            if (!existing) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            json record;
            std::optional<sbi_core::http2::Response> err;
            validate(req, record, err);
            if (err) {
                return *err;
            }
            // A replacement keeps what was already delivered.
            record["delivered"] = existing->value("delivered", json::object());
            if (!store_.replace_training_subscription(id, record)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return json_response(200, training_representation(record));
        });

    // RFC 7396 merge patch of NwdafMLModelTrainSubscPatch. Members outside that schema are
    // rejected, so a patch cannot rewrite mLEventSubscs or notifCorreId (not in the YAML patch).
    server.add_route(
        "PATCH",
        root + "/subscriptions/{subscriptionId}",
        [=, this](const sbi_core::http2::Request& req) {
            const auto id = req.path_params.at("subscriptionId");
            auto existing = store_.get_training_subscription(id);
            if (!existing) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            json patch;
            try {
                patch = json::parse(req.body);
            } catch (const std::exception& e) {
                return problem(400, "Bad Request", e.what(), "INVALID_MSG_FORMAT");
            }
            if (!patch.is_object()) {
                return problem(400,
                               "Bad Request",
                               "a merge patch must be a JSON object",
                               "INVALID_MSG_FORMAT");
            }
            static const std::vector<std::string> kPatchable = {"notifUri",
                                                                "eventReq",
                                                                "mLModelInfos",
                                                                "mLModelTrainInfos",
                                                                "mLPreFlag",
                                                                "mLAccChkFlg",
                                                                "mLTrainRepInfo",
                                                                "roundInd",
                                                                "tgtRepUe",
                                                                "skipFlInd"};
            for (const auto& [key, value] : patch.items()) {
                if (std::find(kPatchable.begin(), kPatchable.end(), key) == kPatchable.end()) {
                    return problem(400,
                                   "Bad Request",
                                   key + " is not a member of NwdafMLModelTrainSubscPatch",
                                   "INVALID_MSG_FORMAT");
                }
                if (key == "notifUri" && value.is_null()) {
                    return problem(400,
                                   "Bad Request",
                                   "notifUri is mandatory and cannot be removed",
                                   "INVALID_MSG_FORMAT");
                }
            }
            existing->at("request").merge_patch(patch);
            if (!store_.replace_training_subscription(id, *existing)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            return json_response(200, training_representation(*existing));
        });

    server.add_route("DELETE",
                     root + "/subscriptions/{subscriptionId}",
                     [this](const sbi_core::http2::Request& req) {
                         const auto id = req.path_params.at("subscriptionId");
                         if (!store_.remove_training_subscription(id)) {
                             return sbi_core::http2::problem_response(
                                 404,
                                 "Not Found",
                                 "no ML model training subscription " + id,
                                 "SUBSCRIPTION_NOT_FOUND");
                         }
                         sbi_core::http2::Response resp;
                         resp.status = 204;
                         return resp;
                     });

    // UnsubscribeInfo: termCause is required (TrainingUnsubscribeInfo). FL termination itself
    // is deferred, see the header of this section.
    // FL server callback (ADR-0471 increment 4): where the FL clients' NwdafMLModelTrainNotif for a
    // round arrive. The path segment is the per-client notifCorreId. Like every callback in this NF
    // it is not authenticated -- a recorded gap, not a design.
    server.add_route(
        "POST", root + "/fl-callbacks/{notifCorreId}", [this](const sbi_core::http2::Request& req) {
            const auto corre = req.path_params.at("notifCorreId");
            const json body = json::parse(req.body, nullptr, false);
            const std::lock_guard<std::mutex> lock(fl_mutex_);
            const auto it = fl_slots_.find(corre);
            if (it == fl_slots_.end() || body.is_discarded()) {
                return sbi_core::http2::problem_response(
                    404, "Not Found", "no federation round awaits " + corre, std::nullopt);
            }
            it->second.result =
                parse_fl_notification(body, it->second.fed, it->second.round, corre);
            fl_cv_.notify_all();
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });

    server.add_route(
        "POST",
        root + "/subscriptions/{subscriptionId}/unsubscribe-info",
        [this](const sbi_core::http2::Request& req) {
            sbi_core::http2::Response bad;
            auto dto = sbi_core::http2::parse_json_body<sbi_gen::TrainingUnsubscribeInfo>(req, bad);
            if (!dto) {
                return bad;
            }
            const json body = json::parse(req.body);
            if (!body.contains("termCause")) {
                return problem(
                    400,
                    "Bad Request",
                    "termCause is required (TrainingUnsubscribeInfo)",
                    "MANDATORY_IE_MISSING",
                    {sbi_core::invalid_body_ie(json::json_pointer("/termCause"), "missing")});
            }
            const auto id = req.path_params.at("subscriptionId");
            if (!store_.remove_training_subscription(id)) {
                return sbi_core::http2::problem_response(404,
                                                         "Not Found",
                                                         "no ML model training subscription " + id,
                                                         "SUBSCRIPTION_NOT_FOUND");
            }
            spdlog::info("nwdaf-mtlf: ML model training subscription {} ended by consumer: {}",
                         id,
                         body.at("termCause").dump());
            sbi_core::http2::Response resp;
            resp.status = 204;
            return resp;
        });
}

} // namespace nwdaf
