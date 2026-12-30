#include "ue_context_transfer.hpp"

#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <aka_crypto/eap_aka_prime.hpp>
#include <aka_crypto/hex.hpp>
#include <charconv>
#include <fmt/format.h>
#include <utility>

#include "reduced_capability.hpp"
#include "udm_registration.hpp"
#include "v2x.hpp"

namespace amf {

using nlohmann::json;

namespace {

constexpr const char* kPrefix = "5g-guti-";

json guami_of(const Guami& g) {
    return guami_json(g.mcc, g.mnc, g.region_id, g.set_id, g.pointer);
}

json snssai_json(const ngap::SNssaiBytes& slice) {
    json out{{"sst", slice.sst}};
    if (slice.sd.has_value()) {
        out["sd"] = aka_crypto::to_hex(*slice.sd);
    }
    return out;
}

ngap::SNssaiBytes snssai_of(const json& slice) {
    ngap::SNssaiBytes out;
    out.sst = slice.at("sst").get<std::uint8_t>();
    if (slice.contains("sd")) {
        out.sd = aka_crypto::from_hex<3>(slice.at("sd").get<std::string>());
    }
    return out;
}

// "NIA2" or "NEA2" to 2; 128-bit algorithms only, never the null ones (TS 33.501 5.3.2, 5.5.2).
std::optional<int> algorithm(const std::string& name, const char* kind) {
    if (name.size() == 4 && name.starts_with(kind) && (name[3] == '1' || name[3] == '2')) {
        return name[3] - '0';
    }
    return std::nullopt;
}

} // namespace

std::string ue_context_id(const Guami& guami, std::uint32_t tmsi) {
    return kPrefix + guami.mcc + guami.mnc + guami_of(guami).at("amfId").get<std::string>() +
           fmt::format("{:08x}", tmsi);
}

std::optional<std::uint32_t> tmsi_of(const std::string& id, const Guami& own) {
    constexpr std::size_t kTmsiDigits = 8;
    if (!id.starts_with(kPrefix) || id.size() < kTmsiDigits) {
        return std::nullopt;
    }
    std::uint32_t tmsi = 0;
    const char* end = id.data() + id.size();
    const auto read = std::from_chars(end - kTmsiDigits, end, tmsi, 16);
    if (read.ec != std::errc{} || read.ptr != end) {
        return std::nullopt;
    }
    // Hexadecimal digits may be of either case.
    std::string lower = id;
    for (auto& c : lower) {
        c = c >= 'A' && c <= 'F' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return lower == ue_context_id(own, tmsi) ? std::optional{tmsi} : std::nullopt;
}

json ue_context_for_transfer(const UeSecurityContext& security,
                             std::uint32_t uplink_count,
                             std::uint32_t next_downlink_count,
                             const json& known,
                             const std::string& smf_sm_contexts) {
    json mm{
        {"accessType", sbi_name(security.access)},
        {"nasSecurityMode",
         {{"integrityAlgorithm", fmt::format("NIA{}", security.nas_algorithms.integrity)},
          {"cipheringAlgorithm", fmt::format("NEA{}", security.nas_algorithms.ciphering)}}},
        {"nasUplinkCount", uplink_count},
        {"nasDownlinkCount", next_downlink_count},
        {"ueSecurityCapability", aka_crypto::eap::base64_encode(security.ue_security_capability)}};
    for (const auto& slice : security.allowed_nssai) {
        mm["allowedNssai"].push_back(snssai_json(slice));
    }
    if (security.eps_algorithms.has_value()) { // ADR-0930, TS 33.501 6.7.2 NOTE 2a
        mm["epsNasSecurityMode"] = {
            {"integrityAlgorithm", fmt::format("EIA{}", security.eps_algorithms->integrity)},
            {"cipheringAlgorithm", fmt::format("EEA{}", security.eps_algorithms->ciphering)}};
        mm["s1UeNetworkCapability"] =
            aka_crypto::eap::base64_encode(security.s1_ue_network_capability);
    }
    json out{
        {"supi", security.supi},
        {"seafData",
         {{"ngKsi",
           {{"tsc", (security.ngksi & 8) != 0 ? "MAPPED" : "NATIVE"}, {"ksi", security.ngksi & 7}}},
          {"keyAmf", {{"keyType", "KAMF"}, {"keyVal", aka_crypto::to_hex(security.kamf)}}}}},
        {"mmContextList", json::array({std::move(mm)})}};
    if (security.pei.has_value()) {
        out["pei"] = *security.pei;
    }
    // ADR-0983, TS 23.501 5.41.
    const auto rat = known.value("registration", json::object()).value(kNrRatType, "NR");
    if (rat == "NR_REDCAP") {
        out["redCapInd"] = true;
    } else if (rat == "NR_EREDCAP") {
        out["eRedCapInd"] = true;
    }
    // ADR-0998, TS 23.287 6.5.2: V2xContext, with the PC5 QoS parameters in it.
    if (const auto v2x = v2x_of(known); !v2x.context.empty()) {
        out[kV2xContext] = v2x.context;
        if (const auto qos = ngap::pc5_qos_to_json(v2x.pc5_qos); !qos.is_null()) {
            out[kV2xContext]["pc5QoSPara"] = qos;
        }
    }
    const auto snssais = known.value("smContextSnssais", json::object());
    const auto dnns = known.value("smContextDnns", json::object());
    const auto refs = known.value("smContextRefs", json::object());
    for (const auto& [psi, stored] : refs.items()) {
        if (!snssais.contains(psi) || !dnns.contains(psi)) {
            spdlog::warn("amf: PDU session {} of SUPI {} is not transferred: its slice or DNN is "
                         "not known",
                         psi,
                         security.supi);
            continue;
        }
        const auto ref = stored.get<std::string>();
        out["sessionContextList"].push_back(
            {{"pduSessionId", std::stoi(psi)},
             {"smContextRef", ref.starts_with("http") ? ref : smf_sm_contexts + "/" + ref},
             {"sNssai", snssais.at(psi)},
             {"dnn", dnns.at(psi)},
             {"accessType", sbi_name(security.access)}});
    }
    return out;
}

tl::expected<TransferredUe, std::string> read_transferred_ue(const json& ue_context) {
    TransferredUe out;
    try {
        auto& security = out.security;
        security.supi = ue_context.at("supi").get<std::string>();
        const auto& key = ue_context.at("seafData").at("keyAmf");
        const auto& ksi = ue_context.at("seafData").at("ngKsi");
        const auto kamf = aka_crypto::from_hex<32>(key.at("keyVal").get<std::string>());
        if (key.at("keyType") != "KAMF" ||
            (ksi.at("tsc") != "NATIVE" && ksi.at("tsc") != "MAPPED") || !kamf.has_value() ||
            ue_context.at("seafData").value("keyAmfHDerivationInd", false) ||
            ue_context.at("seafData").value("keyAmfChangeInd", false)) {
            return tl::make_unexpected("its KAMF is not the UE's current one");
        }
        security.kamf = *kamf;
        security.ngksi = static_cast<std::uint8_t>((ksi.at("ksi").get<std::uint8_t>() & 7) |
                                                   (ksi.at("tsc") == "MAPPED" ? 8 : 0));
        const auto& mm = ue_context.at("mmContextList").at(0);
        security.access = mm.at("accessType") == sbi_name(Access::NonThreeGpp) ? Access::NonThreeGpp
                                                                               : Access::ThreeGpp;
        const auto& mode = mm.at("nasSecurityMode");
        const auto integrity = algorithm(mode.at("integrityAlgorithm").get<std::string>(), "NIA");
        const auto ciphering = algorithm(mode.at("cipheringAlgorithm").get<std::string>(), "NEA");
        if (!integrity.has_value() || !ciphering.has_value()) {
            return tl::make_unexpected("NAS algorithms that this AMF does not have");
        }
        security.nas_algorithms.integrity =
            static_cast<decltype(security.nas_algorithms.integrity)>(*integrity);
        security.nas_algorithms.ciphering =
            static_cast<decltype(security.nas_algorithms.ciphering)>(*ciphering);
        security.uplink_count = mm.at("nasUplinkCount").get<std::uint32_t>();
        security.downlink_count = mm.at("nasDownlinkCount").get<std::uint32_t>();
        const auto capability =
            aka_crypto::eap::base64_decode(mm.at("ueSecurityCapability").get<std::string>());
        if (!capability.has_value()) {
            return tl::make_unexpected("an unreadable UE security capability");
        }
        security.ue_security_capability = *capability;
        if (mm.contains("epsNasSecurityMode") && mm.contains("s1UeNetworkCapability")) {
            const auto& eps = mm.at("epsNasSecurityMode");
            const auto eia = algorithm(eps.at("integrityAlgorithm").get<std::string>(), "EIA");
            const auto eea = algorithm(eps.at("cipheringAlgorithm").get<std::string>(), "EEA");
            const auto s1 =
                aka_crypto::eap::base64_decode(mm.at("s1UeNetworkCapability").get<std::string>());
            if (eia.has_value() && eea.has_value() && s1.has_value()) {
                security.eps_algorithms =
                    NasAlgorithms{.ciphering = static_cast<std::uint8_t>(*eea),
                                  .integrity = static_cast<std::uint8_t>(*eia)};
                security.s1_ue_network_capability = *s1;
            }
        }
        for (const auto& slice : mm.value("allowedNssai", json::array())) {
            security.allowed_nssai.push_back(snssai_of(slice));
        }
        if (ue_context.contains("pei")) {
            security.pei = ue_context.at("pei").get<std::string>();
        }
        if (auto v2x = ue_context.value(kV2xContext, json::object()); !v2x.empty()) {
            if (const auto qos = v2x.find("pc5QoSPara"); qos != v2x.end()) {
                out.v2x[kV2xPc5Qos] = pc5_qos_hex(ngap::pc5_qos_from_json(*qos));
                v2x.erase(qos);
            }
            out.v2x[kV2xContext] = std::move(v2x);
        }
        for (const auto& session : ue_context.value("sessionContextList", json::array())) {
            const auto psi = std::to_string(session.at("pduSessionId").get<int>());
            out.sessions["smContextRefs"][psi] = session.at("smContextRef");
            out.sessions["smContextSnssais"][psi] = session.at("sNssai");
            out.sessions["smContextDnns"][psi] = session.at("dnn");
        }
    } catch (const json::exception& e) {
        return tl::make_unexpected(std::string("an incomplete UE context: ") + e.what());
    }
    return out;
}

tl::expected<ContextTransferSettings, std::string> parse_context_transfer(const json& setting) {
    ContextTransferSettings out;
    try {
        out.enabled = setting.value("enabled", out.enabled);
        const auto timeout = setting.value("timeout_ms", std::int64_t{3000});
        if (timeout < 1 || timeout > 30000) {
            return tl::make_unexpected("timeout_ms must be 1 to 30000");
        }
        out.timeout = std::chrono::milliseconds(timeout);
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    return out;
}

OldAmf::OldAmf(ContextTransferSettings settings,
               std::string nrf_base,
               sbi_core::http2::TlsConfig tls)
    : nrf_base_(std::move(nrf_base)), client_(std::move(tls)) {
    client_.set_timeouts(settings.timeout, settings.timeout);
}

tl::expected<OldAmf::Answer, OldAmf::NoContext>
OldAmf::transfer(const Guami& old_amf,
                 std::uint32_t tmsi,
                 Access access,
                 const std::vector<std::uint8_t>& registration) {
    const auto no_context = [](std::string why, bool refused = false) {
        return tl::make_unexpected(NoContext{std::move(why), refused});
    };
    sbi_core::http2::ClientRequest search;
    search.method = "GET";
    search.url = nrf_base_ +
                 "/nnrf-disc/v1/nf-instances?target-nf-type=AMF&requester-nf-type=AMF"
                 "&service-names=namf-comm&guami=" +
                 sbi_core::uri::encode_query_value(guami_of(old_amf).dump());
    const auto found = client_.send(search);
    if (!found.has_value() || found->status != 200) {
        return no_context("the NRF gave no answer about its old AMF");
    }
    std::optional<std::string> root;
    try {
        const auto answer = json::parse(found->body);
        for (const auto& profile : answer.at("nfInstances")) {
            for (const char* list : {"nfServiceList", "nfServices"}) {
                for (const auto& service : profile.value(list, json::array())) {
                    if (!root.has_value() && service.value("serviceName", "") == "namf-comm") {
                        root = sbi_core::nrf::service_api_root(profile, service);
                    }
                }
            }
        }
    } catch (const json::exception& e) {
        return no_context(std::string("an unreadable answer of the NRF: ") + e.what());
    }
    if (!root.has_value()) {
        return no_context("no AMF at the NRF has the GUAMI of its 5G-GUTI");
    }

    Answer out;
    out.ue_uri = *root + "/namf-comm/v1/ue-contexts/" + ue_context_id(old_amf, tmsi);
    sbi_core::multipart::Part data;
    data.content_type = "application/json";
    data.body = json{{"reason", "MOBI_REG"},
                     {"accessType", sbi_name(access)},
                     {"regRequest",
                      {{"n1MessageClass", "5GMM"},
                       {"n1MessageContent", {{"contentId", "registration-request"}}}}}}
                    .dump();
    sbi_core::multipart::Part nas;
    nas.content_type = "application/vnd.3gpp.5gnas";
    nas.content_id = "registration-request";
    nas.body.assign(registration.begin(), registration.end());
    const auto encoded = sbi_core::multipart::encode({data, nas});
    sbi_core::http2::ClientRequest ask;
    ask.method = "POST";
    ask.url = out.ue_uri + "/transfer";
    ask.headers.emplace("content-type", encoded.content_type_header);
    ask.body = encoded.body;
    const auto said = client_.send(ask);
    if (!said.has_value()) {
        return no_context("its old AMF did not answer: " + said.error());
    }
    if (said->status != 200) {
        return no_context("its old AMF answered " + std::to_string(said->status),
                          said->status == 403);
    }
    const auto body = json::parse(said->body, nullptr, false);
    if (!body.is_object() || !body.contains("ueContext")) {
        return no_context("its old AMF gave no UE context");
    }
    auto ue = read_transferred_ue(body.at("ueContext"));
    if (!ue.has_value()) {
        return no_context("its old AMF gave " + ue.error());
    }
    out.ue = std::move(*ue);
    return out;
}

void OldAmf::update_status(const std::string& ue_uri,
                           bool transferred,
                           const std::vector<std::uint8_t>& released) {
    if (ue_uri.empty()) {
        return;
    }
    json body{{"transferStatus", transferred ? "TRANSFERRED" : "NOT_TRANSFERRED"}};
    if (transferred) {
        body["pcfReselectedInd"] = true; // this AMF makes an AM Policy Association of its own
    }
    for (const auto id : released) {
        body["toReleaseSessionList"].push_back(id);
    }
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = ue_uri + "/transfer-update";
    req.headers.emplace("content-type", "application/json");
    req.body = body.dump();
    const auto resp = client_.send(req);
    if (!resp.has_value() || resp->status != 200) {
        spdlog::warn("amf: the old AMF did not take the status of a transfer: {}",
                     resp.has_value() ? std::to_string(resp->status) : resp.error());
    }
}

} // namespace amf
