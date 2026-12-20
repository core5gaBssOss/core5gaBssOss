#pragma once

// The I-CSCF's use of the HSS over SBI (TS 23.228 Table AA.2.2.2-1, replacing Cx):
// Nhss_imsUECM_Authorize for the registration status query (Cx-Query) and the location query
// (Cx-Location-Query), Nhss_imsSDM_Get of the S-CSCF selection assistance information for a
// reselection (Cx-Select-Pull). TS 29.562 V19.6.0, TS29562_Nhss_{imsUECM,imsSDM}.yaml
// (specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6).

#include "sbi_core/http2_client.hpp"

#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "scscf_selector.hpp"

namespace icscf {

struct HssError {
    enum class Kind {
        kUnknownUser, // 404: the HSS does not know the identity
        kRefused,     // another 4xx: the HSS knows it and says no
        kFailed       // no answer, 5xx, or an answer that cannot be used
    };
    Kind kind = Kind::kFailed;
    std::string detail;
};

// What a status or location query returns: the assigned S-CSCF, or how to choose one.
struct Location {
    std::string server_name; // empty: none is assigned
    Assistance assistance;
};

struct Registration { // what only a REGISTER has
    std::string impi;
    std::string visited_network; // empty if the P-CSCF named none
    bool deregistration = false;
};

class Hss {
public:
    virtual ~Hss() = default;
    // Without `registration` this is the location query of a session.
    virtual tl::expected<Location, HssError>
    authorize(const std::string& impu, const std::optional<Registration>& registration) = 0;
    virtual tl::expected<Assistance, HssError> assistance(const std::string& impu) = 0;
};

class SbiHss : public Hss {
public:
    SbiHss(sbi_core::http2::TlsConfig tls, std::string hss_base);
    tl::expected<Location, HssError>
    authorize(const std::string& impu, const std::optional<Registration>& registration) override;
    tl::expected<Assistance, HssError> assistance(const std::string& impu) override;

private:
    tl::expected<std::string, HssError> call(sbi_core::http2::ClientRequest request);
    sbi_core::http2::Client client_;
    std::string hss_base_;
};

} // namespace icscf
