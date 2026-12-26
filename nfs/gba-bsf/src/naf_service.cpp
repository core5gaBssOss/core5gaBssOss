#include "naf_service.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

#include "TS29309_Nbsp_GBA.hpp"
#include "aka_crypto/hex.hpp"

namespace gba_bsf {
namespace {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

// TS 29.309 6.1.7.3 defines no application errors, and none of the common ones says "this NAF may
// not" or "no such key", so these answers have no cause.
Response refused(int status, const std::string& why) {
    return problem_response(status, status == 404 ? "Not Found" : "Forbidden", why, std::nullopt);
}

Response incorrect(const char* pointer, const std::string& why) {
    return problem_response(400,
                            "Bad Request",
                            pointer + (": " + why),
                            "MANDATORY_IE_INCORRECT",
                            {sbi_core::invalid_body_ie(json::json_pointer(pointer), why)});
}

// The settings of this user that this NAF asked for and may have (TS 33.220 4.5.3 step 3).
struct Settings {
    json list = json::array();
    bool complete = true; // those that the BSF requires for this NAF are there
};

Settings settings_for(const Naf& naf, const json& guss, const std::vector<std::uint32_t>& wanted) {
    Settings out;
    std::set<std::uint32_t> found;
    if (guss.is_object()) {
        for (const auto& item : guss.value("ussList", json::array())) {
            const auto& uss = item.at("uss");
            const auto id = uss.at("gsId").get<std::uint32_t>();
            if (uss.contains("nafGroup") && uss.at("nafGroup") != naf.naf_group) {
                continue;
            }
            found.insert(id);
            if (naf.gs_ids.contains(id) && std::ranges::find(wanted, id) != wanted.end()) {
                auto given = item;
                given["uss"].erase("nafGroup"); // 4.4.6: a NAF does not learn its group
                out.list.push_back(std::move(given));
            }
        }
    }
    out.complete = std::ranges::includes(found, naf.required_gs_ids);
    return out;
}

template <typename Asked> std::vector<std::uint32_t> wanted_ids(const Asked& asked) {
    std::vector<std::uint32_t> out;
    for (const auto id : asked.gsIds.value_or(std::vector<sbi_gen::Uint32>{})) {
        out.push_back(static_cast<std::uint32_t>(id));
    }
    return out;
}

// The parts that both answers have.
template <typename Answer>
void fill(Answer& out,
          const Key256& ks,
          const aka_crypto::Key128& rand,
          const std::string& impi,
          const std::string& id,
          bool uicc_key,
          const Settings& settings,
          Clock::time_point created,
          Clock::time_point expires) {
    out.meKeyMaterial = aka_crypto::to_hex(ks_naf(ks, rand, impi, id));
    if (uicc_key) {
        out.uiccKeyMaterial = aka_crypto::to_hex(ks_int_naf(ks, rand, impi, id));
    }
    out.keyExpiryTime = sbi_core::format_rfc3339(expires);
    out.bootstrappingInfoCreationTime = sbi_core::format_rfc3339(created);
    if (!settings.list.empty()) {
        out.ussList = settings.list.get<std::vector<sbi_gen::UssListItem>>();
    }
    out.gbaType = sbi_gen::GbaType{"3G_GBA"};
}

} // namespace

std::vector<Naf> nafs_of(const json& config) {
    std::vector<Naf> out;
    for (const auto& item : config) {
        Naf naf;
        naf.certificate_name = item.at("certificate_name").get<std::string>();
        naf.fqdns = item.at("fqdns").get<std::set<std::string>>();
        naf.gs_ids = item.value("gs_ids", std::set<std::uint32_t>{});
        naf.required_gs_ids = item.value("required_gs_ids", std::set<std::uint32_t>{});
        naf.naf_group = item.value("naf_group", "");
        naf.private_identity = item.value("private_identity", false);
        naf.push = item.value("push", false);
        if (naf.certificate_name.empty() || naf.certificate_name == "localhost" ||
            naf.fqdns.empty()) {
            throw std::invalid_argument("a NAF needs a certificate_name and fqdns");
        }
        out.push_back(std::move(naf));
    }
    return out;
}

NafService::NafService(std::vector<Naf> nafs,
                       std::chrono::seconds longest_push_key,
                       Bootstrapping& bootstrapping,
                       Subscribers& subscribers)
    : nafs_(std::move(nafs)), longest_push_key_(longest_push_key), bootstrapping_(bootstrapping),
      subscribers_(subscribers) {}

const Naf* NafService::caller(const Request& req) const {
    const auto it = std::ranges::find_if(nafs_, [&](const Naf& naf) {
        return naf.certificate_name == req.peer_cert_cn ||
               std::ranges::find(req.peer_cert_dns_names, naf.certificate_name) !=
                   req.peer_cert_dns_names.end();
    });
    if (it == nafs_.end()) {
        spdlog::warn("gba-bsf: '{}' is not one of the NAFs", req.peer_cert_cn);
        return nullptr;
    }
    return &*it;
}

Response NafService::bootstrapping_info(const Request& req, Clock::time_point now) {
    Response err;
    const auto asked =
        sbi_core::http2::parse_json_body<sbi_gen::BootstrappingInfoRequest>(req, err);
    if (!asked.has_value()) {
        return err;
    }
    const auto* naf = caller(req);
    if (naf == nullptr || !naf->fqdns.contains(asked->nafId.nafFqdn)) {
        return refused(403, "this NAF may not have keys for " + asked->nafId.nafFqdn);
    }
    const auto id = naf_id(asked->nafId.nafFqdn, asked->nafId.uaSecProtId);
    if (!id.has_value()) {
        return incorrect("/nafId/uaSecProtId", "not 10 hexadecimal digits");
    }
    const auto session = bootstrapping_.session(asked->btId, now);
    if (!session.has_value()) {
        return refused(404, "there is no key for this B-TID; the UE has to bootstrap again");
    }
    const auto settings = settings_for(*naf, session->guss, wanted_ids(*asked));
    if (!settings.complete) {
        return refused(403, "the user has no security settings for this service");
    }
    sbi_gen::BootstrappingInfoResponse out;
    fill(out,
         session->ks,
         session->rand,
         session->impi,
         *id,
         session->gba_u && asked->gbaUAware.value_or(false),
         settings,
         session->created,
         session->expires);
    if (naf->private_identity) {
        out.impi = session->impi;
    }
    return Response::json(200, json(out).dump());
}

Response NafService::push_info(const Request& req, Clock::time_point now) {
    Response err;
    const auto asked = sbi_core::http2::parse_json_body<sbi_gen::PushInfoRequest>(req, err);
    if (!asked.has_value()) {
        return err;
    }
    const auto* naf = caller(req);
    if (naf == nullptr || !naf->push || !naf->fqdns.contains(asked->nafId.nafFqdn)) {
        return refused(403, "this NAF may not push with " + asked->nafId.nafFqdn);
    }
    const auto id = naf_id(asked->nafId.nafFqdn, asked->nafId.uaSecProtId);
    if (!id.has_value()) {
        return incorrect("/nafId/uaSecProtId", "not 10 hexadecimal digits");
    }
    const auto expires = sbi_core::parse_rfc3339(asked->requestedLifeTime);
    if (!expires.has_value() || *expires <= now) {
        return incorrect("/requestedLifeTime", "not a time to come");
    }
    if (*expires > now + longest_push_key_) {
        return refused(403, "the key would live longer than this BSF allows");
    }
    if (asked->uiccOrMe.value != sbi_gen::UiccOrMe::GBA_ME &&
        asked->uiccOrMe.value != sbi_gen::UiccOrMe::GBA_U) {
        return incorrect("/uiccOrMe", "neither GBA_ME nor GBA_U");
    }

    // The identities that a UE has are those of Nhss_gbaUEAU's {ueId}.
    const bool digits =
        !asked->ueId.empty() && asked->ueId.find_first_not_of("0123456789") == std::string::npos;
    std::string ue_id;
    if (asked->ueIdType.value == sbi_gen::UeIdType::PRIVATE) {
        ue_id = (digits ? "imsi-" : "impi-") + asked->ueId;
    } else if (asked->ueIdType.value == sbi_gen::UeIdType::PUBLIC) {
        ue_id = (digits ? "msisdn-" : "impu-") + asked->ueId;
    } else {
        return incorrect("/ueIdType", "neither PUBLIC nor PRIVATE");
    }
    std::optional<Resync> resync;
    if (asked->auts.has_value() != asked->rand.has_value()) {
        return problem_response(
            400,
            "Bad Request",
            "auts and rand come together",
            "OPTIONAL_IE_INCORRECT",
            {sbi_core::invalid_body_ie(
                json::json_pointer(asked->auts.has_value() ? "/rand" : "/auts"), "missing")});
    }
    if (asked->auts.has_value()) {
        const auto rand = aka_crypto::from_hex<16>(*asked->rand);
        const auto auts = aka_crypto::from_hex<14>(*asked->auts);
        if (!rand.has_value() || !auts.has_value()) {
            return problem_response(400,
                                    "Bad Request",
                                    "auts or rand is not hexadecimal of the right length",
                                    "OPTIONAL_IE_INCORRECT");
        }
        resync = Resync{.rand = *rand, .auts = *auts};
    }

    auto subscriber = subscribers_.get(ue_id, resync);
    if (!subscriber.has_value()) {
        switch (subscriber.error()) {
            case SourceError::UnknownUser:
                return refused(404, "no such user");
            case SourceError::ResyncRefused:
                return refused(403, "the auts is not one of this user");
            case SourceError::Unavailable:
                break;
        }
        return problem_response(
            503, "Service Unavailable", "no authentication vector can be had now", std::nullopt);
    }
    const bool gba_u = asked->uiccOrMe.value == sbi_gen::UiccOrMe::GBA_U;
    if (gba_u && !has_gba_u_uicc(subscriber->guss)) {
        return refused(403, "the UICC of this user cannot keep the keys (GBA_U)");
    }
    const auto settings = settings_for(*naf, subscriber->guss, wanted_ids(*asked));
    if (!settings.complete) {
        return refused(403, "the user has no security settings for this service");
    }
    if (gba_u) {
        bootstrapping_.forget(subscriber->impi);
        subscriber->av = for_gba_u(std::move(subscriber->av));
    }
    const auto info = gba_bsf::push_info({.uicc_app_label = asked->uiccAppLabel,
                                          .gba_u = gba_u,
                                          .naf_id = *id,
                                          .key_expiry = *expires,
                                          .p_tid = asked->ptId},
                                         subscriber->av,
                                         subscriber->impi);
    if (!info.has_value()) {
        return problem_response(400,
                                "Bad Request",
                                "uiccAppLabel, nafId or ptId is longer than 255 octets",
                                "MANDATORY_IE_INCORRECT");
    }
    sbi_gen::PushInfoResponse out;
    fill(out,
         ks_of(subscriber->av),
         subscriber->av.rand,
         subscriber->impi,
         *id,
         gba_u,
         settings,
         now,
         *expires);
    out.gbaPushInfo = aka_crypto::to_hex(*info);
    if (naf->private_identity && asked->privateIdRequest.value_or(false) &&
        asked->ueIdType.value == sbi_gen::UeIdType::PUBLIC) {
        out.impi = subscriber->impi;
    }
    return Response::json(200, json(out).dump());
}

} // namespace gba_bsf
