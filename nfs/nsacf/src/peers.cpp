#include "peers.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <utility>

namespace nsacf {
namespace {

using nlohmann::json;
using sbi_core::http2::Client;

// Somebody waits for the answer, and a share that is on its way must arrive before the next round
// of the primary (rebalance_seconds is 5 or more).
constexpr std::chrono::milliseconds kTimeout{3000};

std::optional<sbi_core::http2::ClientResponse>
send(Client& client, const std::string& method, const std::string& url, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    req.timeout = kTimeout;
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    auto resp = client.send(req);
    if (!resp.has_value()) {
        spdlog::warn("nsacf: {} {}: {}", method, url, resp.error());
        return std::nullopt;
    }
    if (resp->status >= 300) {
        spdlog::warn("nsacf: {} {} answered {}: {}", method, url, resp->status, resp->body);
    }
    return *resp;
}

Answer ask(Client& client,
           const std::string& instance_id,
           const std::string& service_area,
           const std::string& base_url,
           const Operation& operation) {
    const bool ues = operation.kind == Kind::Ues;
    json info{{"supi", operation.supi},
              {"anType", operation.an_type},
              {"acuOperationList", json::array({operation.item})}};
    if (!ues) {
        info["pduSessionId"] = operation.pdu_session_id;
    }
    json body{{ues ? "ueACRequestInfo" : "pduACRequestInfo", json::array({info})},
              {"nfId", instance_id}};
    if (ues) {
        body["nfType"] = "NSACF"; // PduACRequestData has no such member
    }
    if (!service_area.empty()) {
        body["nsacServiceArea"] = service_area;
    }
    const auto resp =
        send(client, "POST", base_url + "/nnsacf-nsac/v1/slices/" + (ues ? "ues" : "pdus"), body);
    if (!resp.has_value()) {
        return {};
    }
    if (resp->status == 204) {
        return {Answer::Result::Admitted, {}};
    }
    if (resp->status != 200) {
        return {};
    }
    try {
        const auto answer = json::parse(resp->body);
        const auto& snssai = operation.item.at("snssai");
        for (const auto& one :
             answer.value(ues ? "ueAdmissionList" : "pduAdmissionList", json::array())) {
            const char* member = ues ? "maxNumUes" : "maxNumPdus";
            if (one.at("snssai") == snssai && one.contains(member)) {
                return {Answer::Result::Admitted, one.at(member).get<std::int64_t>()};
            }
        }
        for (const auto& [supi, failures] :
             answer.value("acuFailureList", json::object()).items()) {
            for (const auto& failure : failures) {
                return {failure.at("reason") == "SLICE_NOT_FOUND" ? Answer::Result::UnknownSlice
                                                                  : Answer::Result::Refused,
                        {}};
            }
        }
        return {Answer::Result::Admitted, {}};
    } catch (const json::exception& e) {
        spdlog::warn("nsacf: {} answered something unreadable: {}", base_url, e.what());
        return {};
    }
}

std::optional<std::int64_t> count(Client& client,
                                  const std::string& nrf_base_url,
                                  const std::string& instance_id,
                                  const std::string& base_url,
                                  const json& snssai,
                                  Kind kind) {
    const bool ues = kind == Kind::Ues;
    const auto subscriptions = base_url + "/nnsacf-slice-ee/v1/subscriptions";
    // One report, in the answer. No other one comes, so the notification URI (mandatory) is never
    // used.
    const auto resp = send(client,
                           "POST",
                           subscriptions,
                           {{"nfId", instance_id},
                            {"eventNotifyUri", nrf_base_url},
                            {"maxReports", 1},
                            {"event",
                             {{"eventType", ues ? "NUM_OF_REGD_UES" : "NUM_OF_ESTD_PDU_SESSIONS"},
                              {"eventTrigger", "PERIODIC"},
                              {"eventFilter", json::array({snssai})},
                              {"immediateFlag", true}}}});
    if (!resp.has_value() || resp->status != 201) {
        return std::nullopt;
    }
    try {
        const auto created = json::parse(resp->body);
        send(client,
             "DELETE",
             subscriptions + "/" + created.at("subscriptionId").get<std::string>(),
             nullptr);
        const auto& status = created.at("report").at("sliceStautsInfo"); // as the YAML spells it
        return ues ? status.at("reachedNumUes").at("numericValNumUes").get<std::int64_t>()
                   : status.at("reachedNumPduSess").at("numericValNumPduSess").get<std::int64_t>();
    } catch (const json::exception& e) {
        spdlog::warn("nsacf: {} answered something unreadable: {}", base_url, e.what());
        return std::nullopt;
    }
}

std::optional<std::vector<Peers::Nsacf>>
discover(Client& client, const std::string& nrf_base_url, const std::string& own_id) {
    const auto resp = send(
        client,
        "GET",
        nrf_base_url + "/nnrf-disc/v1/nf-instances?target-nf-type=NSACF&requester-nf-type=NSACF",
        nullptr);
    if (!resp.has_value() || resp->status != 200) {
        return std::nullopt;
    }
    std::vector<Peers::Nsacf> out;
    try {
        for (const auto& profile : json::parse(resp->body).value("nfInstances", json::array())) {
            Peers::Nsacf nf;
            nf.instance_id = profile.at("nfInstanceId").get<std::string>();
            nf.service_areas = profile.value("nsacfInfo", json::object())
                                   .value("nsacSaiList", std::vector<std::string>{});
            for (const auto& service : profile.value("nfServices", json::array())) {
                const auto points = service.value("ipEndPoints", json::array());
                if (service.value("serviceName", std::string{}) == "nnsacf-nsac" &&
                    !points.empty()) {
                    nf.base_url = "https://" + points[0].at("ipv4Address").get<std::string>() +
                                  ":" + std::to_string(points[0].at("port").get<int>());
                }
            }
            if (nf.instance_id != own_id && !nf.base_url.empty()) {
                out.push_back(std::move(nf));
            }
        }
    } catch (const json::exception& e) {
        spdlog::warn("nsacf: the NRF answered something unreadable: {}", e.what());
        return std::nullopt;
    }
    return out;
}

} // namespace

Peers sbi_peers(Client& client,
                const std::string& nrf_base_url,
                const std::string& instance_id,
                const std::string& service_area) {
    Peers out;
    out.ask = [&client, instance_id, service_area](const auto& base_url, const auto& operation) {
        return ask(client, instance_id, service_area, base_url, operation);
    };
    out.quota = [&client](const std::string& base_url,
                          const json& snssai,
                          Kind kind,
                          const std::string& plmn) -> std::optional<std::int64_t> {
        const bool ues = kind == Kind::Ues;
        const auto resp = send(client,
                               "POST",
                               base_url + "/nnsacf-nsac/v1/slices/roaming-quotas/query",
                               {{"snssai", snssai},
                                {"plmnId", plmn_json(plmn)},
                                {"quotaType", ues ? "MAX_UE_NUM" : "MAX_PDU_NUM"}});
        if (!resp.has_value() || resp->status != 200) {
            return std::nullopt;
        }
        const auto answer = json::parse(resp->body, nullptr, false);
        const char* member = ues ? "maxUesNumber" : "maxPdusNumber";
        return answer.is_object() && answer.contains(member) && answer[member].is_number_integer()
                   ? std::optional(answer[member].get<std::int64_t>())
                   : std::nullopt;
    };
    out.set_maximum = [&client](const std::string& base_url,
                                const json& snssai,
                                Kind kind,
                                std::int64_t maximum) {
        const auto resp = send(
            client,
            "POST",
            base_url + "/nnsacf-nsac/v1/slices/local-configs/update",
            {{"snssai", snssai}, {kind == Kind::Ues ? "maxUesNumber" : "maxPdusNumber", maximum}});
        return resp.has_value() && resp->status == 204;
    };
    out.count = [&client, nrf_base_url, instance_id](
                    const std::string& base_url, const json& snssai, Kind kind) {
        return count(client, nrf_base_url, instance_id, base_url, snssai, kind);
    };
    out.discover = [&client, nrf_base_url, instance_id] {
        return discover(client, nrf_base_url, instance_id);
    };
    return out;
}

} // namespace nsacf
