#include "subscribers.hpp"

#include "sbi_core/impi.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "TS29503_Nudm_UEAU_grp.hpp"
#include "TS29562_Nhss_gbaSDM.hpp"
#include "TS29562_Nhss_gbaUEAU.hpp"
#include "aka_crypto/hex.hpp"

namespace gba_bsf {
namespace {

using nlohmann::json;

std::optional<Vector> vector_of(const sbi_gen::N3GAkaAv& av) {
    const auto rand = aka_crypto::from_hex<16>(av.rand);
    const auto autn = aka_crypto::from_hex<16>(av.autn);
    const auto ck = aka_crypto::from_hex<16>(av.ck);
    const auto ik = aka_crypto::from_hex<16>(av.ik);
    auto xres = aka_crypto::from_hex(av.xres);
    if (!rand || !autn || !ck || !ik || !xres || xres->size() < 4) {
        return std::nullopt;
    }
    return Vector{.rand = *rand, .autn = *autn, .xres = std::move(*xres), .ck = *ck, .ik = *ik};
}

template <typename Request> void add_resync(Request& ask, const std::optional<Resync>& resync) {
    if (resync.has_value()) {
        ask.resynchronizationInfo = sbi_gen::ResynchronizationInfo_Nhss_imsUEAU{
            .rand = aka_crypto::to_hex(resync->rand), .auts = aka_crypto::to_hex(resync->auts)};
    }
}

tl::expected<json, SourceError> call(sbi_core::http2::Client& client,
                                     const char* method,
                                     const std::string& url,
                                     const std::string& body,
                                     const char* who) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = url;
    if (!body.empty()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body;
    }
    const auto resp = client.send(req);
    if (!resp.has_value()) {
        spdlog::error("gba-bsf: the {} did not answer: {}", who, resp.error());
        return tl::make_unexpected(SourceError::Unavailable);
    }
    if (resp->status == 200) {
        return json::parse(resp->body, nullptr, false);
    }
    if (resp->status == 404) {
        return tl::make_unexpected(SourceError::UnknownUser);
    }
    spdlog::error("gba-bsf: the {} answered {}: {}", who, resp->status, resp->body);
    return tl::make_unexpected(resp->status == 400 || resp->status == 403
                                   ? SourceError::ResyncRefused
                                   : SourceError::Unavailable);
}

} // namespace

SbiSubscribers::SbiSubscribers(Config config, const sbi_core::http2::TlsConfig& tls)
    : config_(std::move(config)), client_(tls) {
    client_.set_timeouts(config_.timeout, config_.timeout);
}

tl::expected<SubscriberAnswer, SourceError>
SbiSubscribers::get(const std::string& ue_id, const std::optional<Resync>& resync) {
    auto out = config_.hss_base.empty() ? tl::make_unexpected(SourceError::UnknownUser)
                                        : from_hss(ue_id, resync);
    if (!out.has_value() && out.error() == SourceError::UnknownUser && !config_.udm_base.empty()) {
        out = from_udm(ue_id, resync);
    }
    if (!out.has_value() && out.error() == SourceError::ResyncRefused && !resync.has_value()) {
        return tl::make_unexpected(SourceError::Unavailable); // it refused something else
    }
    return out;
}

tl::expected<SubscriberAnswer, SourceError>
SbiSubscribers::from_hss(const std::string& ue_id, const std::optional<Resync>& resync) {
    sbi_gen::AuthenticationInfoRequest_Nhss_gbaUEAU ask;
    ask.authenticationScheme =
        sbi_gen::AuthenticationScheme{sbi_gen::AuthenticationScheme::DIGEST_AKAV1_MD5};
    add_resync(ask, resync);
    const auto id = sbi_core::uri::encode_path_segment(ue_id);
    const auto vector = call(client_,
                             "POST",
                             config_.hss_base + "/nhss-gba-ueau/v1/" + id +
                                 "/security-information/generate-auth-data",
                             json(ask).dump(),
                             "HSS");
    if (!vector.has_value()) {
        return tl::make_unexpected(vector.error());
    }
    const auto data = call(client_,
                           "GET",
                           config_.hss_base + "/nhss-gba-sdm/v1/" + id + "/subscriber-data",
                           "",
                           "HSS");
    if (!data.has_value() && data.error() != SourceError::UnknownUser) {
        return tl::make_unexpected(SourceError::Unavailable);
    }
    try {
        const auto result = vector->get<sbi_gen::AuthenticationInfoResult_Nhss_gbaUEAU>();
        const auto av = result.n3gAkaAv ? vector_of(*result.n3gAkaAv) : std::nullopt;
        SubscriberAnswer out;
        out.impi = result.impi.value_or(
            ue_id.starts_with("impi-") ? ue_id.substr(5)
            : ue_id.starts_with("imsi-")
                ? sbi_core::impi::from_imsi(ue_id.substr(5), config_.mnc_digits).value_or("")
                : "");
        if (!av.has_value() || out.impi.empty()) {
            spdlog::error("gba-bsf: the HSS's answer has no usable vector or no IMPI");
            return tl::make_unexpected(SourceError::Unavailable);
        }
        out.av = *av;
        if (data.has_value()) {
            const auto subscriber = data->get<sbi_gen::GbaSubscriberData>();
            if (subscriber.guss.has_value()) {
                out.guss = *subscriber.guss;
            }
        }
        return out;
    } catch (const json::exception& e) {
        spdlog::error("gba-bsf: the HSS's answer: {}", e.what());
        return tl::make_unexpected(SourceError::Unavailable);
    }
}

tl::expected<SubscriberAnswer, SourceError>
SbiSubscribers::from_udm(const std::string& ue_id, const std::optional<Resync>& resync) {
    // Only a SUPI names a user at the UDM here.
    const auto imsi = ue_id.starts_with("imsi-")   ? std::optional(ue_id.substr(5))
                      : ue_id.starts_with("impi-") ? sbi_core::impi::imsi_of(ue_id.substr(5))
                                                   : std::nullopt;
    const auto impi = imsi ? sbi_core::impi::from_imsi(*imsi, config_.mnc_digits) : std::nullopt;
    if (!impi.has_value()) {
        return tl::make_unexpected(SourceError::UnknownUser);
    }
    sbi_gen::GbaAuthenticationInfoRequest ask;
    ask.authType.value = sbi_gen::GbaAuthType::DIGEST_AKAV1_MD5;
    add_resync(ask, resync);
    const auto answer = call(client_,
                             "POST",
                             config_.udm_base + "/nudm-ueau/v1/imsi-" + *imsi +
                                 "/gba-security-information/generate-av",
                             json(ask).dump(),
                             "UDM");
    if (!answer.has_value()) {
        return tl::make_unexpected(answer.error());
    }
    try {
        const auto result = answer->get<sbi_gen::GbaAuthenticationInfoResult>();
        const auto av = result.n3gAkaAv ? vector_of(*result.n3gAkaAv) : std::nullopt;
        if (av.has_value()) {
            return SubscriberAnswer{.av = *av,
                                    .impi = ue_id.starts_with("impi-") ? ue_id.substr(5) : *impi,
                                    .guss = {}};
        }
    } catch (const json::exception& e) {
        spdlog::error("gba-bsf: the UDM's answer: {}", e.what());
        return tl::make_unexpected(SourceError::Unavailable);
    }
    spdlog::error("gba-bsf: the UDM's answer has no usable vector");
    return tl::make_unexpected(SourceError::Unavailable);
}

} // namespace gba_bsf
