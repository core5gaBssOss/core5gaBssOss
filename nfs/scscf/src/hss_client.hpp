#pragma once

// The S-CSCF's use of the HSS over SBI (TS 23.228 Annex AA, replacing Cx): Nhss_imsUEAU,
// Nhss_imsUECM and Nhss_imsSDM of TS 29.562 V19.6.0, TS29562_Nhss_{imsUEAU,imsUECM,imsSDM}.yaml
// (specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6).

#include "sbi_core/http2_client.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "TS29562_Nhss_imsSDM.hpp"
#include "ims_sip/digest_aka.hpp"

namespace scscf {

struct AuthVector {
    ims_sip::Key128 rand{};
    ims_sip::Key128 autn{};
    ims_sip::Key128 ck{};
    ims_sip::Key128 ik{};
    std::vector<std::uint8_t> xres;
};

struct PublicIdentity {
    std::string uri; // "sip:..." or "tel:..."
    std::string display_name;
    bool barred = false;
};

// One service profile: its identities and the initial filter criteria they share (TS 29.562
// ImsServiceProfile.ifcs: the user's own iFCs and/or the numbers of shared iFC sets).
struct ServiceProfile {
    std::vector<std::string> identities;
    std::vector<sbi_gen::Ifc> ifcs;
    std::vector<std::int64_t> shared_ifc_sets;
};

struct Profile {
    // The implicit registration set, in the HSS's order: the first one not barred is the default
    // public user identity (TS 24.229 5.4.1.2.2F b).
    std::vector<PublicIdentity> identities;
    std::string ecf; // event charging function name; empty if not subscribed
    std::string ccf; // charging collection function name; empty if not subscribed
    std::vector<ServiceProfile> services;
};

struct HssError {
    bool refused = false; // the HSS answered 4xx: the user or the request is not acceptable
    std::string detail;
};

struct Resynchronisation {
    ims_sip::Key128 rand{};
    ims_sip::Auts auts{};
};

// The values of ImsRegistrationType this S-CSCF sends.
enum class Assignment {
    kInitial,
    kReRegistration,
    kUserDeregistration,
    kTimeoutDeregistration,
    kAdministrativeDeregistration,
    // TS 29.228 6.1.2.1: the HSS stops waiting for this authentication; a registration stays.
    kAuthenticationFailure,
    kAuthenticationTimeout
};

class Hss {
public:
    virtual ~Hss() = default;
    virtual tl::expected<AuthVector, HssError>
    auth_vector(const std::string& impi, const std::optional<Resynchronisation>& resync) = 0;
    virtual tl::expected<void, HssError>
    assign(const std::string& impi, const std::string& impu, Assignment assignment) = 0;
    virtual tl::expected<Profile, HssError> profile(const std::string& impu) = 0;
};

class SbiHss : public Hss {
public:
    struct Config {
        std::string hss_base;           // {apiRoot} of the HSS
        std::string server_name;        // this S-CSCF's SIP URI
        std::string instance_id;        // its NF instance ID
        std::string dereg_callback_uri; // where the HSS sends a DeregistrationNotification
    };
    SbiHss(sbi_core::http2::TlsConfig tls, Config config);

    tl::expected<AuthVector, HssError>
    auth_vector(const std::string& impi, const std::optional<Resynchronisation>& resync) override;
    tl::expected<void, HssError>
    assign(const std::string& impi, const std::string& impu, Assignment assignment) override;
    tl::expected<Profile, HssError> profile(const std::string& impu) override;

private:
    tl::expected<std::string, HssError>
    call(const std::string& method, const std::string& path, const std::string& body);
    sbi_core::http2::Client client_;
    Config config_;
};

} // namespace scscf
