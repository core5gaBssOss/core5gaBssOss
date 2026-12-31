## ADR-0993: The CAPIF core function serves all APIs of TS 29.222

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** ADR-0794 built the first four of the APIs of TS 29.222: an application (API invoker) could be onboarded and
find service APIs, but got no right to call one. The user asked for the whole of CAPIF, not for one node. This ADR is the
CAPIF core function (CCF), ADR-0994 the servers that offer APIs, ADR-0995 two CCFs and the resource owner.

**Decision:** `nfs/capif` also serves these, by TS 29.222 V19.8.0 and TS 33.122 V19.4.0:

| API | What it does |
|---|---|
| CAPIF_Security_API | negotiates PKI or OAuth for each server, issues the access tokens, takes them back |
| CAPIF_Events_API | tells about service APIs, API invokers, calls, policies and provider domains |
| CAPIF_Logging_API_Invocation_API | takes the logs of calls from the exposing functions |
| CAPIF_Auditing_API | gives the logs to the provider that wrote them |
| CAPIF_Access_Control_Policy_API | gives each exposing function the limits of each API invoker |
| CAPIF_Routing_Info_API | names the exposing functions of a service API |
| CAPIF_Open_Discover_Service_API | lets an application look for APIs before it is onboarded |

- Tokens are signed (ES256) with a key of the CCF alone. The claims are those of TS 29.222 table 8.5.4.2.8-1.
- A revocation is kept by itself. Deleting the security context and negotiating again does not undo it; the
  operator does, with `/capif-operations/v1/revocations`.
- The limits per API and API invoker are settings (`access_control_policies`), shipped as 50 calls a second.
- Events, notices and logs go through a bounded queue, so a slow receiver does not hold up a request.
- `/capif-operations/v1` (overview, giving back a revocation) is this project's own. Only the certificate names in `operators` may use it.

**Verified.** `capif_integration_tests` with the real CCF over TLS and Valkey, and `capif_access_tests` for the
decisions without a network. Counts and what was not run are in ADR-0994.

**Limits.** Not built: TLS-PSK, the scope format of CAPIF_Ext2, periodic event reports, test and WebSocket
notifications, refresh tokens, an onboarding secret, topology hiding. Notifications are in memory and tried again only for a short time. A
slow subscriber delays the others in the queue. A request with a query parameter that is not supported gets 400. The CCF is not registered at the NRF, because TS 29.510 has no
type for it.

**Rejected alternatives.** *Tokens from the NRF:* TS 33.122 has the CCF issue them, and an application outside is no NF.
*Revocations in the security context:* the first version had it so, and an application could undo its own revocation.
