#pragma once

// ADR-0911, N65: the HSS's services for the bootstrapping server function (GBA BSF), TS 33.220
// N.2.1, TS 29.562 V19.6.0 5.4 and 5.5, TS29562_Nhss_gbaUEAU.yaml and TS29562_Nhss_gbaSDM.yaml
// (specs/5G_APIs-REL-19, forge.3gpp.org REL-19, commit bca84b6). Routes:
//
//   {apiRoot}/nhss-gba-ueau/v1  POST /{ueId}/security-information/generate-auth-data
//   {apiRoot}/nhss-gba-sdm/v1   GET  /{ueId}/subscriber-data
//                               POST /{ueId}/subscriptions, PATCH and DELETE .../{subscriptionId}
//
// DISCLOSED: only DIGEST_AKAV1_MD5; GBA_Digest (DIGEST_HTTP) is refused with 501. The user security
// settings are configuration, so no change of them is ever notified.

#include "sbi_core/http2_server.hpp"

#include <string>
#include <tl/expected.hpp>

#include "hss_store.hpp"
#include "ims_store.hpp"

namespace hss {

struct GbaUser {
    std::string imsi;
    std::string impi; // empty: none is known for this user
};

struct GbaApi {
    const ImsStore& ims;
    SubscriberStore& subscribers;
    SubscriptionStore& subscriptions;
    std::string self_base; // the {apiRoot} of Location URIs
};

// `ue_id` is the {ueId} of the path: "imsi-", "msisdn-", "impi-", "impu-" or an IMS identity
// without a prefix. An IMPI is one of the subscriber's own or of its ISIM, or the one that a UE
// without an ISIM makes from its IMSI (TS 23.003 13.3).
std::optional<GbaUser> gba_user(const GbaApi& api, const std::string& ue_id);

// `api` must outlive the server.
void add_gba_routes(sbi_core::http2::Server& server, GbaApi& api);

} // namespace hss
