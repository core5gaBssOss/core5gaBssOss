#pragma once

// Nimsas_ImsEE, TS29175_Nimsas_ImsEE.yaml (specs/5G_APIs-REL-19, TS 29.175 V19.7.0 6.4):
//   {apiRoot}/nimsas-ee/v1  POST /subscriptions
//                           GET, PUT, PATCH, DELETE /subscriptions/{subscriptionId}

#include "sbi_core/http2_server.hpp"

#include <string>

#include "events.hpp"

namespace imsas {

// `events` must outlive the server.
void add_event_routes(sbi_core::http2::Server& server,
                      Events& events,
                      const std::string& self_base);

} // namespace imsas
