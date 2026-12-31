// UCMF, the function that knows which radio capabilities a UE Radio Capability ID stands for: TS
// 23.501 V19.8.0 5.4.4.1a and 6.2.21 (ADR-0909). Generated from
// specs/5G_APIs-REL-19/TS29673_Nucmf_UERCM.yaml (TS 29.673 V19.2.0, for the AMF: N55) and
// TS29675_Nucmf_Provisioning.yaml (TS 29.675 V19.2.0, for the NEF: N56, and an AF: N57), commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/authorizer.hpp"
#include "sbi_core/common_settings.hpp"
#include "sbi_core/datetime.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/io_context_pool.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/jwt.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_profile.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/rate_limit.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/store_quota.hpp"
#include "sbi_core/uuid.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <charconv>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>

#include "TS29673_Nucmf_UERCM.hpp"
#include "TS29675_Nucmf_Provisioning.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "dictionary.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "provisionings.hpp"
#include "subscribers.hpp"
#include "tbcd_core/radio_capability_id.hpp"

namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;
namespace radio_id = tbcd_core::radio_capability_id;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake"
#endif

// The issuer of every access token: nfs/nrf/src/main.cpp has the same (ADR-0018).
constexpr const char* kNrfInstanceId = "5ba9a927-1d31-4c8e-8a10-000000000001";
constexpr const char* kEntries = "/nucmf-uecm/v1/dic-entries";
constexpr const char* kSubscriptions = "/nucmf-uecm/v1/subscriptions";
constexpr const char* kProvisionings = "/nucmf-provisioning/v1/provisionings";

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const std::string& profile_ipv4,
                       std::uint16_t port) {
    sbi_core::http2::Client http_client({.cert_path = CERTS_DIR "/ucmf/cert.pem",
                                         .key_path = CERTS_DIR "/ucmf/key.pem",
                                         .ca_path = CERTS_DIR "/ca/ca.crt",
                                         .verify = {}});
    for (int attempt = 0; attempt < 300; ++attempt) {
        sbi_core::http2::ClientRequest probe;
        probe.method = "GET";
        probe.url = nrf_base + "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-000000000000";
        if (http_client.send(probe).has_value()) {
            break;
        }
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::milliseconds(100))) {
            return;
        }
    }
    // ADR-0499 phase 3.
    sbi_core::install_default_token_source(
        http_client.tls(), nrf_base + "/oauth2/token", instance_id);

    constexpr int kHeartbeatSeconds = 30;
    const json profile{
        {"nfInstanceId", instance_id},
        {"nfType", "UCMF"},
        {"nfStatus", "REGISTERED"},
        {"ipv4Addresses", json::array({profile_ipv4})},
        {"heartBeatTimer", kHeartbeatSeconds},
        {"nfServices",
         json::array({sbi_core::nrf::service_entry("nucmf-uecm", "v1", "1.3.0", profile_ipv4, port),
                      sbi_core::nrf::service_entry(
                          "nucmf-provisioning", "v1", "1.3.0", profile_ipv4, port)})},
    };
    while (!stop.stop_requested()) {
        sbi_core::http2::ClientRequest put_req;
        put_req.method = "PUT";
        put_req.url = nrf_base + "/nnrf-nfm/v1/nf-instances/" + instance_id;
        put_req.headers.emplace("content-type", "application/json");
        put_req.headers.emplace(
            sbi_core::headers::kSenderTimestamp,
            sbi_core::headers::format_sender_timestamp(std::chrono::system_clock::now()));
        put_req.body = sbi_core::nrf::registered_profile(profile).dump();
        const auto put_resp = http_client.send(put_req);
        if (put_resp.has_value() && (put_resp->status == 200 || put_resp->status == 201)) {
            spdlog::info("ucmf: registered with NRF (HTTP {})", put_resp->status);
            sbi_core::clear_default_token_backoff();
            break;
        }
        spdlog::warn("ucmf: NRF registration attempt failed, retrying in 5s");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(5))) {
            return;
        }
    }
    sbi_core::nrf::run_heartbeats(http_client,
                                  {.nrf_base = nrf_base,
                                   .nf_instance_id = instance_id,
                                   .profile = profile,
                                   .log_name = "ucmf",
                                   .on_registered = sbi_core::clear_default_token_backoff},
                                  std::chrono::seconds(kHeartbeatSeconds / 2),
                                  stop);
}

// Where a part of the capabilities is: in the JSON and in the multipart body (TS29673 YAML).
struct Part {
    std::string ucmf::Capability::*octets;
    const char* attribute;
    const char* content_type;
};
constexpr Part kParts[] = {
    {&ucmf::Capability::nr, "ueRadioCapability5GS", "application/vnd.3gpp.ngap"},
    {&ucmf::Capability::eutra, "ueRadioCapabilityEPS", "application/vnd.3gpp.s1ap"},
    {&ucmf::Capability::nr_paging, "ueRadioCap5GSForPaging", "application/vnd.3gpp.ngap"},
    {&ucmf::Capability::eutra_paging, "ueRadioCapEPSForPaging", "application/vnd.3gpp.s1ap"},
};

std::string on_sbi(const std::string& radio_capability_id) {
    return aka_crypto::eap::base64_encode(radio_id::element(radio_capability_id));
}
std::optional<std::string> from_sbi(const std::string& text) {
    const auto ie = aka_crypto::eap::base64_decode(text);
    return ie.has_value() ? radio_id::from_element(*ie) : std::nullopt;
}

// A DicEntryData with its parts. `format`: only what is of this RacFormat.
Response entry_response(const ucmf::Entry& entry, const std::string& format) {
    json data{{"dicEntryId", entry.id}, {"typeAllocationCode", *entry.tacs.begin()}};
    data[radio_id::by_network(entry.radio_capability_id) ? "plmnAssiUeRadioCapId"
                                                         : "manAssiUeRadioCapId"] =
        on_sbi(entry.radio_capability_id);
    std::vector<sbi_core::multipart::Part> parts(1);
    for (const auto& part : kParts) {
        const auto& octets = entry.capability.*part.octets;
        const bool eps = std::string(part.attribute).find("EPS") != std::string::npos;
        if (octets.empty() || (format == "5GS" && eps) || (format == "EPS" && !eps)) {
            continue;
        }
        data[part.attribute] = {{"contentId", part.attribute}};
        parts.push_back({part.content_type, part.attribute, octets});
    }
    parts.front() = {"application/json", std::nullopt, data.dump()};
    const auto body = sbi_core::multipart::encode(parts);
    Response resp;
    resp.status = 200;
    resp.headers.emplace("content-type", body.content_type_header);
    resp.body = body.body;
    return resp;
}

Response not_found(const std::string& detail, const char* cause) {
    return problem_response(404, "Not Found", detail, cause);
}
Response wrong_query(const char* name) {
    return problem_response(400,
                            "Bad Request",
                            std::string(name) + " cannot be read",
                            "MANDATORY_QUERY_PARAM_INCORRECT",
                            {sbi_core::invalid_query_param(name, "malformed")});
}

std::optional<std::string> query(const Request& req, const char* name) {
    const auto it = req.query_params.find(name);
    return it == req.query_params.end() ? std::nullopt : std::optional(it->second);
}

// False: `rac-format` has a value that is not of this release.
bool usable_format(const std::string& format) {
    return format.empty() || format == "5GS" || format == "EPS";
}
bool has_format(const ucmf::Entry& entry, const std::string& format) {
    return format == "5GS"   ? !entry.capability.nr.empty()
           : format == "EPS" ? !entry.capability.eutra.empty()
                             : true;
}

Response outcome_response(const ucmf::Provisionings::Outcome& outcome, int status) {
    if (const auto* none = std::get_if<ucmf::Provisionings::NothingDone>(&outcome)) {
        return Response::json(500, none->reports.dump()); // the YAML's array of RacsFailureReport
    }
    return Response::json(status, std::get<ucmf::Provisionings::Done>(outcome).racs_data.dump());
}

} // namespace

int main() {
    sbi_core::init_logging("ucmf");
    sbi_core::init_tracing("ucmf");
    const auto config = nf_config::load("ucmf", CONFIG_DIR);
    const auto port = nf_config::require<unsigned short>(config, "port", "UCMF_PORT");
    const auto bind_address = nf_config::require<std::string>(config, "sbi_bind_address");
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "UCMF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "UCMF_NRF_BASE_URL");
    const auto self_base =
        nf_config::require<std::string>(config, "self_base_url", "UCMF_SELF_BASE_URL");
    const auto longest =
        std::chrono::seconds(nf_config::require<int>(config, "subscription_max_lifetime_seconds"));
    const auto version = nf_config::require<int>(config, "version_id");

    ucmf::Dictionary::Settings settings;
    settings.both_formats = nf_config::require<bool>(config, "both_formats_required");
    settings.most = nf_config::require<std::size_t>(config, "max_entries");
    for (const auto& tac : nf_config::require<json>(config, "manufacturer_operation_tacs")) {
        settings.manufacturer_tacs.insert(tac.get<std::string>());
    }
    if (version < 0 || version > 255 || settings.most < 1 || longest.count() < 1) {
        spdlog::critical("ucmf: version_id, max_entries or subscription_max_lifetime_seconds "
                         "cannot be used");
        return 1;
    }
    settings.version = static_cast<std::uint8_t>(version);
    const auto models = settings.manufacturer_tacs;
    const auto most = settings.most;
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ucmf",
        nf_config::require<std::string>(config, "advertised_ipv4", "UCMF_ADVERTISED_IPV4"),
        nrf_base);

    // Phones keep their ID when they are off, so the dictionary has to last.
    auto valkey = nf_config::state_valkey(config, "UCMF", "ucmf");
    if (!valkey.has_value()) {
        spdlog::critical("ucmf: redis_url is needed, the dictionary is kept there");
        return 1;
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "UCMF_STATE_NAME").value_or("ucmf"));

    sbi_core::init_metrics(metrics_bind_address);
    auto requests_total = sbi_core::get_meter("ucmf")->CreateUInt64Counter(
        "ucmf_requests_total", "Requests for the dictionary, by operation and result");
    const auto count = [&](const char* operation, const char* result) {
        requests_total->Add(1, {{"operation", operation}, {"result", result}});
    };

    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    const sbi_core::http2::TlsConfig tls{
        .cert_path = CERTS_DIR "/ucmf/cert.pem",
        .key_path = CERTS_DIR "/ucmf/key.pem",
        .ca_path = CERTS_DIR "/ca/ca.crt",
    };
    sbi_core::http2::Client client(tls);
    std::unique_ptr<ucmf::Dictionary> dictionary;
    std::unique_ptr<ucmf::Provisionings> provisionings;
    std::unique_ptr<ucmf::Subscribers> subscribers;
    try {
        dictionary = std::make_unique<ucmf::Dictionary>(settings, *state.map("dictionary"));
        provisionings =
            std::make_unique<ucmf::Provisionings>(*dictionary, *state.map("provisionings"), most);
        subscribers = std::make_unique<ucmf::Subscribers>(
            client,
            *state.map("subscriptions"),
            nf_config::require<std::size_t>(config, "max_subscriptions"));
    } catch (const std::exception& e) {
        spdlog::critical("ucmf: the dictionary cannot be read: {}", e.what());
        return 1;
    }

    const auto highest = [&] { return std::max(dictionary->highest(), 1U); };
    // "The UCMF shall always provide a complete list", Table 6.1.6.2.9-1.
    const auto models_notification = [&] {
        return json{{"dicEntryId", highest()},
                    {"eventType", sbi_gen::EventType_Nucmf_UERCM::DELETION_OF_PLMN_ASSIGNED_IDS},
                    {"manAssOpRequestlist", {{"typeAllocationCode", models}}}};
    };
    const auto created = [&] {
        subscribers->notify(
            {{"dicEntryId", highest()},
             {"eventType", sbi_gen::EventType_Nucmf_UERCM::CREATION_OF_DICTIONARY_ENTRY}});
    };

    boost::asio::io_context ioc;
    sbi_core::http2::Server server(ioc, bind_address, port, tls);
    server.set_authorizer(std::make_shared<const sbi_core::http2::Authorizer>(
        sbi_core::http2::AuthorizerConfig{
            .required = nf_config::require<bool>(config, "oauth2_required"),
            .nf_type = "UCMF",
            .nf_instance_id = instance_id,
        },
        std::make_shared<sbi_core::jwt::Verifier>(CERTS_DIR "/nrf-jwt/public.pem",
                                                  kNrfInstanceId)));
    if (const auto tps_limit = sbi_core::read_tps_limit(config); tps_limit.enabled()) {
        server.set_tps_limit(tps_limit.sustained_tps, tps_limit.burst);
    }

    // Nucmf_UECapabilityManagement, TS 29.673 5.2.2.2: Resolve.
    server.add_route("GET", kEntries, [&](const Request& req) {
        // UeRadioCapaId is an object in a query: its attributes are the parameters (OpenAPI 3.0.0,
        // style "form", explode true).
        const auto by_network = query(req, "plmnAssiUeRadioCapId");
        const auto by_manufacturer = query(req, "manAssiUeRadioCapId");
        if (by_network.has_value() == by_manufacturer.has_value()) {
            return problem_response(
                400,
                "Bad Request",
                "one UE Radio Capability ID is needed",
                "MANDATORY_QUERY_PARAM_MISSING",
                {sbi_core::invalid_query_param("ue-radio-capa-id", "missing or two")});
        }
        const auto wanted = from_sbi(by_network.has_value() ? *by_network : *by_manufacturer);
        const auto format = query(req, "rac-format").value_or("");
        if (!wanted.has_value() || radio_id::by_network(*wanted) != by_network.has_value()) {
            return wrong_query("ue-radio-capa-id");
        }
        if (!usable_format(format)) {
            return wrong_query("rac-format");
        }
        const auto entry = dictionary->resolve(*wanted);
        if (!entry.has_value() && entry.error() == ucmf::Refusal::OldVersion) {
            count("resolve", "old_version");
            return not_found("the Version ID of " + *wanted + " is not used any more",
                             "OUT_DATED_VERSION_ID_IN_RAC_ID");
        }
        if (!entry.has_value() || !has_format(*entry, format)) {
            count("resolve", "unknown");
            return not_found("no dictionary entry for " + *wanted, "NO_DICTIONARY_ENTRY_FOUND");
        }
        count("resolve", "found");
        return entry_response(*entry, format);
    });
    server.add_route("GET", std::string(kEntries) + "/{dicEntryId}", [&](const Request& req) {
        const auto& text = req.path_params.at("dicEntryId");
        const auto format = query(req, "rac-format").value_or("");
        std::uint32_t id = 0;
        const auto end = std::from_chars(text.data(), text.data() + text.size(), id);
        if (!usable_format(format)) {
            return wrong_query("rac-format");
        }
        const auto entry = end.ec == std::errc{} && end.ptr == text.data() + text.size()
                               ? dictionary->get(id)
                               : std::nullopt;
        if (!entry.has_value() || !has_format(*entry, format)) {
            return not_found("no such dictionary entry", "NO_DICTIONARY_ENTRY_FOUND");
        }
        return entry_response(*entry, format);
    });

    // TS 29.673 5.2.2.3: Assign.
    server.add_route("POST", kEntries, [&](const Request& req) {
        Response err;
        const auto body =
            sbi_core::http2::parse_multipart_json_body<sbi_gen::DicEntryCreateData>(req, err);
        if (!body.has_value()) {
            return err;
        }
        const auto parts =
            sbi_core::multipart::parse(req.headers.find("content-type")->second, req.body);
        const json data = *body;
        ucmf::Capability capability;
        for (const auto& part : kParts) {
            const auto ref = data.find(part.attribute);
            if (ref == data.end()) {
                continue;
            }
            const auto found =
                std::find_if(parts->begin() + 1, parts->end(), [&](const auto& candidate) {
                    return candidate.content_id == ref->at("contentId").get<std::string>();
                });
            if (found == parts->end() || found->body.empty()) {
                return problem_response(
                    400,
                    "Bad Request",
                    std::string(part.attribute) + " has no binary part",
                    "OPTIONAL_IE_INCORRECT",
                    {sbi_core::invalid_body_ie(
                        json::json_pointer(std::string("/") + part.attribute), "no part")});
            }
            capability.*part.octets = found->body;
        }
        const auto needs = [](const char* attribute) {
            return problem_response(
                400,
                "Bad Request",
                std::string(attribute) + " is needed",
                "MANDATORY_IE_MISSING",
                {sbi_core::invalid_body_ie(json::json_pointer(std::string("/") + attribute),
                                           "missing")});
        };
        if (capability.nr.empty() && capability.eutra.empty()) {
            return needs("ueRadioCapability5GS");
        }
        const bool no_nr = capability.nr.empty();
        const auto assigned = dictionary->assign(body->typeAllocationCode, std::move(capability));
        if (!assigned.has_value()) {
            count("assign", "refused");
            switch (assigned.error()) {
                case ucmf::Refusal::NeedsBothFormats:
                    return needs(no_nr ? "ueRadioCapability5GS" : "ueRadioCapabilityEPS");
                case ucmf::Refusal::ManufacturersOnly:
                    return problem_response(403,
                                            "Forbidden",
                                            "this model uses the ID of its manufacturer",
                                            std::nullopt);
                default:
                    return problem_response(500,
                                            "Internal Server Error",
                                            "the dictionary is full",
                                            "INSUFFICIENT_RESOURCES");
            }
        }
        count("assign", assigned->created ? "created" : "known");
        if (assigned->created) {
            created();
        }
        auto resp = Response::json(
            201,
            json{{"plmnAssiUeRadioCapId", on_sbi(assigned->entry.radio_capability_id)}}.dump());
        resp.headers.emplace("location",
                             self_base + kEntries + "/" + std::to_string(assigned->entry.id));
        return resp;
    });

    // TS 29.673 5.2.2.4 and 5.2.2.5.
    server.add_route("POST", kSubscriptions, [&](const Request& req) {
        Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::CreateSubscription>(req, err);
        if (!body.has_value()) {
            return err;
        }
        if (!body->ucmfNotificationUri.starts_with("https://")) {
            return problem_response(
                400,
                "Bad Request",
                "ucmfNotificationUri has to be an https URI",
                "MANDATORY_IE_INCORRECT",
                {sbi_core::invalid_body_ie(
                    json::json_pointer(std::string("/") + "ucmfNotificationUri"), "scheme")});
        }
        const auto expires = sbi_core::confirm_expiry(
            body->suggestedExpires.has_value() ? sbi_core::parse_rfc3339(*body->suggestedExpires)
                                               : std::nullopt,
            std::chrono::system_clock::now(),
            longest);
        const auto id = subscribers->add(body->ucmfNotificationUri, expires);
        if (!id.has_value()) {
            return problem_response(
                500, "Internal Server Error", "too many subscriptions", "INSUFFICIENT_RESOURCES");
        }
        subscribers->notify(models_notification(), *id); // the AMF has the same list from now on
        auto resp = Response::json(
            201,
            json{{"dicEntryId", highest()}, {"confirmedExpires", sbi_core::format_rfc3339(expires)}}
                .dump());
        resp.headers.emplace("location", self_base + kSubscriptions + "/" + *id);
        return resp;
    });
    server.add_route(
        "DELETE", std::string(kSubscriptions) + "/{subscriptionId}", [&](const Request& req) {
            if (!subscribers->remove(req.path_params.at("subscriptionId"))) {
                return not_found("no such subscription", "SUBSCRIPTION_NOT_FOUND");
            }
            Response resp;
            resp.status = 204;
            return resp;
        });

    // Nucmf_Provisioning, TS 29.675 4.2.
    const auto no_provisioning = [] {
        return problem_response(404, "Not Found", "no such provisioning", std::nullopt);
    };
    server.add_route("POST", kProvisionings, [&](const Request& req) {
        Response err;
        const auto body = sbi_core::http2::parse_json_body<sbi_gen::RacsData>(req, err);
        if (!body.has_value()) {
            return err;
        }
        const auto outcome = provisionings->create(json::parse(req.body).at("racsConfigs"));
        auto resp = outcome_response(outcome, 201);
        if (const auto* done = std::get_if<ucmf::Provisionings::Done>(&outcome)) {
            resp.headers.emplace("location", self_base + kProvisionings + "/" + done->id);
            created();
        }
        count("provision", resp.status == 201 ? "created" : "refused");
        return resp;
    });
    const auto one = std::string(kProvisionings) + "/{provisioningId}";
    server.add_route("GET", one, [&](const Request& req) {
        const auto found = provisionings->get(req.path_params.at("provisioningId"));
        return found.has_value() ? Response::json(200, found->dump()) : no_provisioning();
    });
    server.add_route("PUT", one, [&](const Request& req) {
        Response err;
        if (!sbi_core::http2::parse_json_body<sbi_gen::RacsData>(req, err).has_value()) {
            return err;
        }
        const auto outcome = provisionings->replace(req.path_params.at("provisioningId"),
                                                    json::parse(req.body).at("racsConfigs"));
        if (outcome.has_value()) {
            created();
        }
        return outcome.has_value() ? outcome_response(*outcome, 200) : no_provisioning();
    });
    server.add_route("PATCH", one, [&](const Request& req) {
        const auto type = req.headers.find("content-type");
        if (type == req.headers.end() ||
            !type->second.starts_with("application/merge-patch+json")) {
            auto resp = problem_response(415,
                                         "Unsupported Media Type",
                                         "PATCH needs application/merge-patch+json",
                                         std::nullopt);
            resp.headers.emplace("accept-patch", "application/merge-patch+json");
            return resp;
        }
        // RacsConfigurationRm is nullable, so not the generated type.
        const auto body = json::parse(req.body, nullptr, false);
        if (!body.is_object() || !body.value("racsConfigs", json()).is_object() ||
            body.at("racsConfigs").empty()) {
            return problem_response(
                400, "Bad Request", "racsConfigs is needed", "INVALID_MSG_FORMAT");
        }
        const auto outcome =
            provisionings->patch(req.path_params.at("provisioningId"), body.at("racsConfigs"));
        if (outcome.has_value()) {
            created();
        }
        return outcome.has_value() ? outcome_response(*outcome, 200) : no_provisioning();
    });
    server.add_route("DELETE", one, [&](const Request& req) {
        if (!provisionings->remove(req.path_params.at("provisioningId"))) {
            return no_provisioning();
        }
        Response resp;
        resp.status = 204;
        return resp;
    });

    // What an earlier start did not have (TS 29.673 5.2.2.6).
    if (dictionary->version_changed()) {
        subscribers->notify(
            {{"dicEntryId", highest()},
             {"eventType", sbi_gen::EventType_Nucmf_UERCM::NEW_VERSION_ID_OF_PLMN_ASSIGNED_IDs},
             {"versionId", version}});
    }
    if (dictionary->models_changed()) {
        subscribers->notify(models_notification());
    }

    const std::jthread nrf_lifecycle(
        run_nrf_lifecycle, instance_id, nrf_base, profile_ipv4, std::uint16_t{port});
    const auto live_common_settings =
        nf_config::on_change(sbi_core::kCommonSettings, [&server](const auto& settings) {
            sbi_core::apply_common_settings(server, settings);
        });
    server.start();
    spdlog::info("ucmf: Version ID {}, highest entry {}, listening on https://{}:{}",
                 version,
                 dictionary->highest(),
                 bind_address,
                 port);
    sbi_core::run_multi_threaded(ioc);
    subscribers.reset(); // before the client it uses
    return 0;
}
