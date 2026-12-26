#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "aka_crypto/kdf.hpp"
#include "aka_crypto/milenage.hpp"

// Private to nfs/ausf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. In-memory only, no persistence across restarts, no expiry/TTL --
// same disclosed simplification as every other NF's store so far (ADR-0015). See
// docs/DECISIONS.md ADR-0027.
//
// Holds exactly what AUSF needs to remember between POST /ue-authentications (which creates the
// context) and the later confirmation/deletion calls: the key material UDM handed back, keyed by
// an AUSF-generated authCtxId. Two disjoint shapes share one struct (rather than a variant/two
// classes) because the confirmation-side code only ever reads the fields for the auth_type it
// already knows it's handling -- see nfs/ausf/src/main.cpp.

namespace ausf {

struct AuthContext {
    std::string supi;
    std::string serving_network_name;
    std::string auth_type; // "5G_AKA" or "EAP_AKA_PRIME" --
                           // sbi_gen::AuthType_Nausf_UEAuthentication's values --, or kExternal
    // ADR-0908: the AAA server of the credentials holder is the EAP server; the NSSAAF's authCtxId.
    static constexpr const char* kExternal = "external";
    std::string nssaaf_login;

    // 5G-AKA path (PUT .../5g-aka-confirmation compares ConfirmationData.resStar against this).
    aka_crypto::ResStar xres_star{};
    aka_crypto::Kausf kausf_5g_aka{};

    // EAP-AKA' path. kausf_eap: the most significant 256 bits of EMSK, TS 33.501 6.1.3.1 step 10
    // (ADR-0908, which corrects ADR-0027).
    std::array<uint8_t, 16> rand{};
    bool resynchronized = false; // once in a login (TS 33.102 6.3.5)
    std::array<uint8_t, 32> k_aut{};
    aka_crypto::Res64 xres{};
    aka_crypto::Kausf kausf_eap{};
    std::array<uint8_t, 64> msk{};
    bool nswo = false; // ADR-0912, TS 33.501 annex S: the WLAN gets the MSK, there is no KAUSF

    // ADR-0495, TS 33.535 6.1 step 2-3: the UDM's AKMA indication and the UE's RID.
    bool akma_ind = false;
    std::string routing_id;
};

class AuthContextStore {
public:
    std::string create(AuthContext ctx);
    std::optional<AuthContext> get(const std::string& auth_ctx_id);
    void replace(const std::string& auth_ctx_id, AuthContext ctx); // nothing when it is gone
    bool remove(const std::string& auth_ctx_id);
    // Nausf_UEAuthentication's deregister operation removes by supi, not authCtxId -- a SEAF/AMF
    // asking to tear down a UE's security context doesn't necessarily still have the authCtxId
    // (e.g. it may have been created by a different AMF instance in the same set). Returns true if
    // at least one context was removed.
    bool remove_by_supi(const std::string& supi);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, AuthContext> contexts_;
    std::uint64_t next_id_ = 1;
};

// Gap-closure (docs/CAPABILITY_GAP_ANALYSIS.md task #104, ADR-0091): a real, distinct resource
// type from AuthContext above -- Nausf_UEAuthentication's own `/prose-authentications` group has
// a distinct real security scope (`nausf-auth:prose-authentications`) and produces different key
// material (CP-PRUK/KNR_ProSe, TS 33.503, not KSEAF/KAMF) -- kept as its own store rather than
// widening AuthContext with ProSe-only fields.
struct ProSeAuthContext {
    std::string supi;
    std::string serving_network_name;
    // TS 33.503's own real KDF inputs (Nonce_1 from the request, relay service code) -- both
    // needed again at prose-auth time (CP-PRUK/CP-PRUK-ID*/KNR_ProSe derivation), not just at
    // creation.
    std::int64_t relay_service_code = 0;
    std::vector<std::uint8_t> nonce1;

    // Same real EAP-AKA' verification material generate-auth-data's own EAP-AKA' branch already
    // uses (k_aut/xres) -- ProSe always uses EAP-AKA' (TS 33.503 clause 6.1.3.2), reusing the
    // exact same challenge/response verification, not a parallel implementation.
    std::array<std::uint8_t, 32> k_aut{};
    aka_crypto::Res64 xres{};
    aka_crypto::Kausf kausf_p{}; // real KAUSF from this EAP-AKA' run, relabeled KAUSF_P per spec
};

class ProSeAuthContextStore {
public:
    std::string create(ProSeAuthContext ctx);
    std::optional<ProSeAuthContext> get(const std::string& auth_ctx_id);
    bool remove(const std::string& auth_ctx_id);

private:
    std::mutex mutex_;
    std::unordered_map<std::string, ProSeAuthContext> contexts_;
    std::uint64_t next_id_ = 1;
};

} // namespace ausf
