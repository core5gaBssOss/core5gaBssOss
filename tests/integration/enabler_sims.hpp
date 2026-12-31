#pragma once

// For the tests of the application enablers: devices with a key of their SIM (AKMA, TS 33.535).

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "aka_crypto/akma.hpp"
#include "aka_crypto/hex.hpp"
#include "app_keys/key_source.hpp"
#include "enabler_peers.hpp"
#include "phone_client.hpp"
#include "test_tokens.hpp"

#include <gtest/gtest.h>

namespace nf_test {

struct Sim {
    std::string a_kid;
    std::array<std::uint8_t, 32> kaf{};
    std::shared_ptr<PhoneClient> client;
};

// The key for the application at `fqdn`, as the AUSF gives it to the AAnF on port 7824 after the
// device's authentication (TS 33.535 6.1). `gpsi` msisdn-<n> is the SUPI imsi-<n>.
inline Sim make_sim(const std::string& gpsi,
                    const std::string& unique,
                    const std::string& fqdn,
                    const std::string& media_type) {
    const auto digits = gpsi.substr(gpsi.find('-') + 1);
    const aka_crypto::Kakma kakma{9, 7, static_cast<std::uint8_t>(digits.back())};
    Sim out;
    out.a_kid = "device." + digits + "." + unique + "@akma.5gc.mnc070.mcc999.3gppnetwork.org";
    sbi_core::http2::Client ausf(tls_of("ausf"));
    attach_test_tokens(ausf);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = "https://127.0.0.1:7824/naanf-akma/v1/register-anchorkey";
    req.headers.emplace("content-type", "application/json");
    req.body = nlohmann::json{{"supi", "imsi-" + digits},
                              {"aKId", out.a_kid},
                              {"kAkma", aka_crypto::to_hex(kakma)}}
                   .dump();
    const auto anchored = ausf.send(req);
    EXPECT_TRUE(anchored.has_value() && anchored->status == 200);
    const auto af =
        aka_crypto::af_id_octets(app_keys::af_id(fqdn, app_keys::kTls13PskProtocol)).value();
    const auto kaf = aka_crypto::derive_kaf(kakma, af);
    std::ranges::copy(kaf, out.kaf.begin());
    out.client = std::make_shared<PhoneClient>(
        "3GPP-AKMA;" + out.a_kid, std::vector<std::uint8_t>{kaf.begin(), kaf.end()}, media_type);
    return out;
}

} // namespace nf_test
