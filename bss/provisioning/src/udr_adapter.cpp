#include "udr_adapter.hpp"

#include <stdexcept>

namespace provisioning {

using nlohmann::json;

namespace {

json snssai_json(const Snssai& s) {
    json j{{"sst", s.sst}};
    if (!s.sd.empty()) {
        j["sd"] = s.sd;
    }
    return j;
}

// The smPolicySnssaiData map key. TS 29.519 says only "the key of the map is the S-NSSAI" with no
// wire encoding; this is the project's own "<sst>-<sd>" form, the one the PCF reads with
// (nfs/pcf/src/main.cpp snssai_map_key, ADR-0072).
std::string snssai_map_key(const Snssai& s) {
    return std::to_string(s.sst) + "-" + s.sd;
}

} // namespace

UdrAdapterConfig parse_udr_adapter_config(const json& config) {
    UdrAdapterConfig c;
    c.udr_base_url = config.at("udr_base_url").get<std::string>();
    c.serving_plmn_id = config.at("serving_plmn_id").get<std::string>();
    const json& auth = config.at("authentication");
    c.authentication_method = auth.at("method").get<std::string>();
    c.authentication_management_field = auth.at("management_field").get<std::string>();
    c.initial_sqn = auth.at("initial_sqn").get<std::string>();
    c.nswo_allowed = auth.value("nswo_allowed", false);
    for (const auto& [key, p] : config.at("network_profiles").items()) {
        NetworkProfile np;
        for (const auto& s : p.at("snssais")) {
            np.snssais.push_back(Snssai{s.at("sst").get<int>(), s.value("sd", "")});
        }
        if (np.snssais.empty()) {
            throw std::runtime_error("network_profiles." + key + ".snssais must not be empty");
        }
        np.dnn = p.at("dnn").get<std::string>();
        np.ue_ambr_uplink = p.at("ue_ambr").at("uplink").get<std::string>();
        np.ue_ambr_downlink = p.at("ue_ambr").at("downlink").get<std::string>();
        np.local_offloading = p.value("local_offloading", false);
        np.policy_counter = p.value("policy_counter", std::string{});
        if (const auto sms = p.find("sms"); sms != p.end()) {
            np.mo_sms = sms->at("mo").get<bool>();
            np.mt_sms = sms->at("mt").get<bool>();
        }
        c.network_profiles.emplace(key, std::move(np));
    }
    return c;
}

UdrAdapter::UdrAdapter(UdrAdapterConfig config, sbi_core::http2::TlsConfig tls)
    : config_(std::move(config)), client_(std::move(tls)) {}

namespace {

// The network documents for one subscriber under profile `p` (no credentials).
json network_documents(const UdrAdapterConfig& config,
                       const NetworkProfile& p,
                       const std::string& msisdn) {
    // AccessAndMobilitySubscriptionData (TS29503_Nudm_SDM.yaml): nssai.defaultSingleNssais is
    // required inside Nssai; gpsis carries the MSISDN (Gpsi "msisdn-<digits>"); subscribedUeAmbr
    // is AmbrRm {uplink, downlink}.
    json default_nssais = json::array();
    for (const auto& s : p.snssais) {
        default_nssais.push_back(snssai_json(s));
    }
    json am_data{
        {"nssai", {{"defaultSingleNssais", default_nssais}}},
        {"subscribedUeAmbr", {{"uplink", p.ue_ambr_uplink}, {"downlink", p.ue_ambr_downlink}}}};
    if (!msisdn.empty()) {
        am_data["gpsis"] = json::array({"msisdn-" + msisdn});
    }

    // SessionManagementSubscriptionData: singleNssai required. One document, for the default
    // S-NSSAI -- the same floor the UDR's seeded subscribers carry. dnnConfigurations is left
    // unset, as it is for the seeded subscribers (disclosed, ADR-0382).
    json sm_data{{"singleNssai", snssai_json(p.snssais.front())}};

    // SmPolicyData: smPolicySnssaiData (required, minProperties 1) -> SmPolicySnssaiData{snssai
    // required} -> smPolicyDnnData{dnn: SmPolicyDnnData{dnn required}}.
    json dnn_data{{"dnn", p.dnn}};
    if (!p.policy_counter.empty()) {
        // ADR-0855: which counter the PCF asks the CHF about (TS29519_Policy_Data.yaml). The status
        // is required there; the PCF does not use it, it takes the CHF's.
        dnn_data["subscSpendingLimits"] = true;
        dnn_data["spendLimInfo"] = {
            {p.policy_counter,
             {{"policyCounterId", p.policy_counter}, {"currentStatus", "unknown"}}}};
    }
    json snssai_map = json::object();
    for (const auto& s : p.snssais) {
        snssai_map[snssai_map_key(s)] = {
            {"snssai", snssai_json(s)},
            {"smPolicyDnnData", {{p.dnn, dnn_data}}},
        };
    }

    // SmfSelectionSubscriptionData has no required members; it is empty as long as it would only
    // repeat what is so without it.
    json smf_selection = json::object();
    if (p.local_offloading) {
        for (const auto& s : p.snssais) {
            // TS 29.571 5.4.4.2: the SST alone without an SD.
            smf_selection["subscribedSnssaiInfos"][s.sd.empty() ? std::to_string(s.sst)
                                                                : snssai_map_key(s)] = {
                {"dnnInfos",
                 json::array({json{{"dnn", p.dnn}, {"localOffloadingMngtInd", true}}})}};
        }
    }

    return json{
        {"servingPlmnId", config.serving_plmn_id},
        {"amData", am_data},
        {"smfSelectionData", smf_selection},
        {"smData", sm_data},
        // AmPolicyData has no required members; nothing product-derived to put in it yet.
        {"amPolicyData", json::object()},
        {"smPolicyData", {{"smPolicySnssaiData", snssai_map}}},
        // ADR-0852: what the AMF (SmsSubscriptionData) and the SMSF (SmsManagementSubscriptionData)
        // ask before they allow SMS.
        {"smsData", {{"smsSubscribed", p.mo_sms || p.mt_sms}}},
        {"smsMngData", {{"moSmsSubscribed", p.mo_sms}, {"mtSmsSubscribed", p.mt_sms}}},
    };
}

// AuthenticationSubscription. encPermanentKey/encOpcKey carry K/OPc in clear hex with no
// protectionParameterId -- the lab has no key-protection (HSM/transport-key) scheme yet;
// disclosed in ADR-0382, not presented as encryption.
json authentication_subscription(const UdrAdapterConfig& config,
                                 const std::string& supi,
                                 const SimCredentials& sim) {
    return json{{"authenticationMethod", config.authentication_method},
                {"encPermanentKey", sim.k},
                {"encOpcKey", sim.opc},
                {"authenticationManagementField", config.authentication_management_field},
                {"sequenceNumber", {{"sqn", sim.sqn.empty() ? config.initial_sqn : sim.sqn}}},
                {"nswoAllowed", config.nswo_allowed},
                {"supi", supi}};
}

} // namespace

tl::expected<json, std::string> UdrAdapter::build_documents(const SubscriberSpec& spec,
                                                            std::string* profile_key) const {
    auto it = config_.network_profiles.find(spec.offering_id);
    if (it == config_.network_profiles.end()) {
        it = config_.network_profiles.find("default");
    }
    if (it == config_.network_profiles.end()) {
        return tl::unexpected("no network profile for offering '" + spec.offering_id +
                              "' and no 'default' profile configured");
    }
    if (profile_key != nullptr) {
        *profile_key = it->first;
    }
    json docs = network_documents(config_, it->second, spec.msisdn);
    docs["authenticationSubscription"] = authentication_subscription(config_, spec.supi, spec.sim);
    return docs;
}

bool UdrAdapter::has_profile(const std::string& profile_key) const {
    return config_.network_profiles.contains(profile_key);
}

std::string UdrAdapter::profile_of(const std::string& offering_id) const {
    return has_profile(offering_id) ? offering_id
           : has_profile("default") ? "default"
                                    : std::string();
}

tl::expected<UdrProvisionOutcome, UdrWriteError> UdrAdapter::remove(const std::string& supi) {
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = config_.udr_base_url + "/oam-provisioning/v1/subscribers/" + supi;
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::unexpected(UdrWriteError{false, "UDR unreachable: " + resp.error()});
    }
    if (resp->status != 204 && resp->status != 404) {
        return tl::unexpected(UdrWriteError{false, "UDR returned " + std::to_string(resp->status)});
    }
    return UdrProvisionOutcome{.http_status = static_cast<int>(resp->status), .profile_key = {}};
}

tl::expected<json, std::string> UdrAdapter::build_network_documents(const std::string& supi,
                                                                    const std::string& msisdn,
                                                                    const std::string& profile_key,
                                                                    bool odb_barred,
                                                                    bool sms_barred) const {
    (void)supi; // the documents carry no SUPI; it is the path's ueId
    const auto it = config_.network_profiles.find(profile_key);
    if (it == config_.network_profiles.end()) {
        return tl::unexpected("no network profile '" + profile_key + "' configured");
    }
    json docs = network_documents(config_, it->second, msisdn);
    if (odb_barred) {
        // AccessAndMobilitySubscriptionData.odbPacketServices (TS29503_Nudm_SDM.yaml), type
        // OdbPacketServices (TS29571_CommonData.yaml); semantics TS 23.015.
        docs["amData"]["odbPacketServices"] = "ALL_PACKET_SERVICES";
        // The same member of SessionManagementSubscriptionData: what the SMF acts on (ADR-0876).
        docs["smData"]["odbPacketServices"] = "ALL_PACKET_SERVICES";
    }
    if (sms_barred) {
        docs["smsData"] = {{"smsSubscribed", false}};
        docs["smsMngData"] = {{"moSmsSubscribed", false}, {"mtSmsSubscribed", false}};
    }
    return docs;
}

tl::expected<UdrProvisionOutcome, UdrWriteError> UdrAdapter::put(const std::string& path,
                                                                 const std::string& body) {
    sbi_core::http2::ClientRequest req;
    req.method = "PUT";
    req.url = config_.udr_base_url + "/oam-provisioning/v1/subscribers/" + path;
    req.headers.emplace("content-type", "application/json");
    req.body = body;
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::unexpected(UdrWriteError{false, "UDR unreachable: " + resp.error()});
    }
    if (resp->status != 201 && resp->status != 204) {
        // The UDR's ProblemDetails never echoes field values, so its body is safe to record.
        return tl::unexpected(UdrWriteError{resp->status == 409,
                                            "UDR returned " + std::to_string(resp->status) + ": " +
                                                resp->body.substr(0, 512)});
    }
    UdrProvisionOutcome out;
    out.http_status = static_cast<int>(resp->status);
    return out;
}

tl::expected<UdrProvisionOutcome, UdrWriteError>
UdrAdapter::provision_network(const std::string& supi,
                              const std::string& msisdn,
                              const std::string& profile_key,
                              bool odb_barred,
                              bool sms_barred) {
    auto body = build_network_documents(supi, msisdn, profile_key, odb_barred, sms_barred);
    if (!body.has_value()) {
        return tl::unexpected(UdrWriteError{false, body.error()});
    }
    auto out = put(supi, body->dump());
    if (out.has_value()) {
        out->profile_key = profile_key;
    }
    return out;
}

tl::expected<json, int> UdrAdapter::subscriber(const std::string& supi) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = config_.udr_base_url + "/oam-provisioning/v1/subscribers/" + supi;
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status != 200) {
        return tl::unexpected(resp.has_value() ? static_cast<int>(resp->status) : 0);
    }
    auto body = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    return body.is_object() ? tl::expected<json, int>(std::move(body)) : tl::unexpected(0);
}

tl::expected<json, int> UdrAdapter::consent(const std::string& supi, const json& change) {
    sbi_core::http2::ClientRequest req;
    req.method = change.is_null() ? "GET" : "PATCH";
    req.url = config_.udr_base_url + "/oam-provisioning/v1/subscribers/" + supi + "/uc-data";
    if (!change.is_null()) {
        req.headers.emplace("content-type", "application/merge-patch+json");
        req.body = change.dump();
    }
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status != 200) {
        return tl::unexpected(resp.has_value() ? static_cast<int>(resp->status) : 0);
    }
    auto body = json::parse(resp->body, nullptr, /*allow_exceptions=*/false);
    if (!body.is_object()) {
        return tl::unexpected(0);
    }
    return body;
}

tl::expected<UdrProvisionOutcome, UdrWriteError>
UdrAdapter::provision_credentials(const std::string& supi, const SimCredentials& sim) {
    return put(supi + "/authentication-subscription",
               authentication_subscription(config_, supi, sim).dump());
}

tl::expected<UdrProvisionOutcome, std::string> UdrAdapter::provision(const SubscriberSpec& spec) {
    UdrProvisionOutcome out;
    auto body = build_documents(spec, &out.profile_key);
    if (!body.has_value()) {
        return tl::unexpected(body.error());
    }
    sbi_core::http2::ClientRequest req;
    req.method = "PUT";
    req.url = config_.udr_base_url + "/oam-provisioning/v1/subscribers/" + spec.supi;
    req.headers.emplace("content-type", "application/json");
    req.body = body->dump();
    auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::unexpected("UDR unreachable: " + resp.error());
    }
    out.http_status = resp->status;
    if (resp->status != 201 && resp->status != 204) {
        // The UDR's ProblemDetails never echoes field values, so its body is safe to record.
        return tl::unexpected("UDR returned " + std::to_string(resp->status) + ": " +
                              resp->body.substr(0, 512));
    }
    return out;
}

} // namespace provisioning
