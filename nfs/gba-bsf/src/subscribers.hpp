#pragma once

// ADR-0911: where the GBA BSF gets an authentication vector and the user security settings: the HSS
// over N65 (TS29562_Nhss_gbaUEAU.yaml, TS29562_Nhss_gbaSDM.yaml), or the UDM over N68
// (TS29503_Nudm_UEAU.yaml, GenerateGbaAv), which has no settings (TS 33.220 N.1.2).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "gba_keys.hpp"

namespace gba_bsf {

struct Resync {
    aka_crypto::Key128 rand{};
    aka_crypto::Auts auts{};
};

struct SubscriberAnswer {
    Vector av;
    std::string impi;
    nlohmann::json guss; // Guss of TS29562_Nhss_gbaSDM.yaml, null when there is none
};

enum class SourceError { UnknownUser, ResyncRefused, Unavailable };

// Thread-safe.
class Subscribers {
public:
    virtual ~Subscribers() = default;
    // `ue_id` as in the {ueId} of Nhss_gbaUEAU: "impi-", "imsi-", "msisdn-" or "impu-".
    virtual tl::expected<SubscriberAnswer, SourceError>
    get(const std::string& ue_id, const std::optional<Resync>& resync) = 0;
};

class SbiSubscribers : public Subscribers {
public:
    struct Config {
        std::string hss_base; // empty: there is none, or it does not support N65
        std::string udm_base; // empty: N68 is not used
        std::size_t mnc_digits = 2;
        std::chrono::milliseconds timeout{2000};
    };
    SbiSubscribers(Config config, const sbi_core::http2::TlsConfig& tls);

    // The HSS first. A user it does not know may have the subscription at the UDM.
    tl::expected<SubscriberAnswer, SourceError> get(const std::string& ue_id,
                                                    const std::optional<Resync>& resync) override;

private:
    tl::expected<SubscriberAnswer, SourceError> from_hss(const std::string& ue_id,
                                                         const std::optional<Resync>& resync);
    tl::expected<SubscriberAnswer, SourceError> from_udm(const std::string& ue_id,
                                                         const std::optional<Resync>& resync);

    const Config config_;
    sbi_core::http2::Client client_;
};

} // namespace gba_bsf
