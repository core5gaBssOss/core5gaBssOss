#pragma once

// Nimsas_ImsEE, TS29175_Nimsas_ImsEE.yaml (specs/5G_APIs-REL-19, TS 29.175 V19.7.0 6.4):
//   {apiRoot}/nimsas-ee/v1  POST /subscriptions
//                           GET, PUT, PATCH, DELETE /subscriptions/{subscriptionId}

#include "sbi_core/http2_server.hpp"

#include <string>

#include "control.hpp"
#include "events.hpp"
#include "sessions.hpp"

namespace imsas {

// `events` must outlive the server.
void add_event_routes(sbi_core::http2::Server& server,
                      Events& events,
                      const std::string& self_base);

// Nimsas_MediaControl (ADR-0925), for the DCSF: for an offer of a phone, or for a change that a
// company asked for (`sessions`, may be null). Both must outlive the server.
void add_control_routes(sbi_core::http2::Server& server, Control& control, Sessions* sessions);

// Nimsas_ImsSessionManagement (ADR-1105), TS29175_Nimsas_ImsSessionManagement.yaml:
//   {apiRoot}/nimsas-ism/v1  POST /ims-sessions
//                            PUT, PATCH, DELETE /ims-sessions/{sessionId}
// Its /ims-sessions/event-subscriptions is not here: TS 29.175 has no text for it.
void add_session_routes(sbi_core::http2::Server& server,
                        Sessions& sessions,
                        const std::string& self_base);

} // namespace imsas
