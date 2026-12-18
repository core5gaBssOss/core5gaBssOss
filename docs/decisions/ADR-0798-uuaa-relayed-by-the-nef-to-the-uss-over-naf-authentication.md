## ADR-0798: UUAA relayed by the NEF to the USS over Naf_Authentication, with a USS test double (UAS first step)

**Date:** 2026-12-14. **Status:** Accepted. First implementation step of ADR-0541 (UAS).

**Context.** The NEF has served `Nnef_Authentication` (TS29256) since ADR-0208, but answered every
request with a fixed 403 `UAVAuthFailure`: there was no USS to relay to. ADR-0541 orders the UAS
track: first a USS test double serving `Naf_Authentication` (TS29255), so the NEF's UUAA path can
be tested end to end; then the UAE server (TS29257); then AMF and UDM UAV fields.

**Procedures implemented (stage 2, TS 23.256 V19.5.0):**
- 5.2.2.2 UUAA-MM, steps 2-6: consumer -> NEF (Nnef_Authentication_AuthenticateAuthorize); NEF
  resolves the USS and sends Naf_Authentication_AuthenticateAuthorize with its own Notification
  Endpoint (step 3); multiple round trips (step 4); final response (step 5) forwarded (step 6).
- 5.2.3 UUAA-SM (same NEF operation, consumer SMF / SMF+PGW-C).
- 5.2.4 USS-initiated re-authentication, authorization update and revocation, as far as the NEF
  relays them: Naf_Authentication notification in, Nnef_Authentication_AuthNotify out.

Not in this step: 5.2.2.2 steps 7-8 (Namf_EventExposure subscription by the NEF), C2
authorization (5.2.5, 5.4), and anything the AMF or SMF do with the result.

**Stage 3.** TS 29.256 V19.4.0 5.2.2.2 (AuthenticateAuthorize), 5.2.2.3 (AuthNotify), table
6.1.7.3-1 (application errors); TS 29.255 V19.3.0 4.2.2.2, 4.2.2.3;
TS29255_Naf_Authentication.yaml v1.2.0 (now in the code generator, so its DTOs are generated;
the shared names `UAVAuthInfo`, `UAVAuthResponse`, `AuthContainer`, `AuthResult` are now
suffixed `_Nnef_Authentication` / `_Naf_Authentication` by the generator's collision rule,
ADR-0017).

**Decision.**
- `nfs/nef/src/uav_auth.{hpp,cpp}`: the mapping between the two APIs, USS resolution and a
  bounded UUAA context store (keyed by GPSI + Service Level Device Identity, and by the NEF's
  notifyCorrId). The routes are in `nfs/nef/src/main.cpp`:
  - `POST /nnef-authentication/v1/uav-authentications` relays each round trip to
    `POST {uss}/naf-auth/v1/request-auth`;
  - `POST /nnef-callback/v1/uav-auth-notify` is the NEF's notifyUri for the USS's
    `reauthRevokeNotification` callback; it relays an `AuthNotification` to the consumer's
    `authNotificationURI` and, on REVOKE delivered, removes the context (TS 29.256 5.2.2.3.1
    step 2a). No token on either notification (TS 33.501 13.4.1.0).
- **USS selection (configuration, not code).** `config/nef.json`: `uss_base_urls` maps a USS FQDN
  (the request's `authServerAddress`) to its base URL; `uss_default_base_url` (empty = none);
  `uss_response_timeout_ms` (default 5000). A named USS that is not configured is never
  substituted. An intermediate round trip (no `authServerAddress`, TS 29.256 5.2.2.2.1) goes to
  the USS of the ongoing UUAA. TS 23.256 5.2.2.2 step 2 also allows resolving the USS from the
  CAA-Level UAV ID or per serving area; neither is implemented.
- **Errors.** USS 403 -> 403 `AUTHENTICATION_FAILURE` with `uasResourceRelease` from the USS's
  `uasResRelInd`; final `AUTH_FAIL` in a 200 -> 403 `AUTHENTICATION_FAILURE` (TS 29.256 5.2.2.2.1
  2b); no USS answer within the timeout -> 504 `PEER_NOT_RESPONDING` (table 6.1.7.3-1). This
  project's choices: no USS configured for the request -> 403 `SERVICE_NOT_ALLOWED`; any other USS
  status or a malformed USS body -> 500 `SYSTEM_FAILURE`; context store full -> 500
  `INSUFFICIENT_RESOURCES`.
- **Notification types.** TS 29.255 `NotifyType` -> TS 29.256 `NotifType`: REAUTHENTICATE ->
  REAUTH, REAUTHORIZE -> UPDATEAUTH, REVOKE -> REVOKE, from the TS 29.256 5.2.2.3.1 text.
- **USS test double.** `tests/integration/uss_test_double.hpp`, an in-process HTTP/2 + TLS server
  scripted by each test. It is a test fixture, not a USS NF: no binary, no compose or Helm entry.

**Maintainer decisions (2026-12-13), each disclosed against the specifications:**
- The AA payload (`AuthContainer.authMsgPayload`, a `RefToBinaryData`) travels as
  multipart/related parts, as the NEF's other binary APIs do. Both YAMLs declare
  `application/json` bodies only, which leaves `RefToBinaryData` with no carrier.
- `authMsgType` is not carried: TS 29.256 types it as Bytes ("Service-level-AA payload type",
  TS 24.501 9.11.2.15), TS 29.255 as the enum UUAA / C2AUTH; no mapping is defined.
- `authSessAmbr` is not carried: TS 29.255 returns a `BitRate`, TS 29.256 an `Ambr` with uplink
  and downlink; no mapping is defined.

**Disclosed.**
- No access token to the USS: the USS is not registered with this project's NRF, the YAML allows
  `security: - {}`, and TS 33.256 USS security is out of scope.
- Not carried either: the deprecated `authMsg` (RefToBinaryData in TS 29.256, string in TS
  29.255), and `uavLocInfo` (TS 23.256 step 3 lets the NEF translate a Cell ID into a geographic
  area; there is no such translation here).
- The USS call is synchronous on the NEF's handler thread, as the NEF's other downstream calls are.
- Lab and Helm configs carry an empty `uss_base_urls`, so UUAA there answers 403
  `SERVICE_NOT_ALLOWED` until an operator configures a USS.
- The AMF and SMF do not yet invoke UUAA; this step makes the NEF side real and testable.

**Verified** (measured 2026-12-14 on mastermindAI, a build of this branch at -j4):
- `nef_uav_auth_tests`: 7/7 passed (pure logic).
- `test_nef_uas_uuaa.cpp` (real nrf + nef over TLS 1.3 + mTLS HTTP/2, the USS test double, an
  in-process consumer endpoint): 4/4 passed: two round trips then AUTH_SUCCESS with the NEF's
  notifyCorrId, the AA payloads relayed as parts both ways, and a USS REVOKE delivered to the
  consumer as notifType REVOKE then 404 once the context is gone; USS 403 -> 403
  AUTHENTICATION_FAILURE with uasResourceRelease; no USS answer within 1500 ms -> 504
  PEER_NOT_RESPONDING; unconfigured USS -> 403 SERVICE_NOT_ALLOWED with the USS not called.
- `NefAuthenticationIntegration.UAVAuthenticationReturnsRealHonest403NoBackend` (ADR-0208,
  now also asserting SERVICE_NOT_ALLOWED): passed.
- Against main's NEF (built from origin/main with main's generated code): the same 5 tests fail
  (0/5).
- The full `integration_tests` target was not built or run locally; the CI train runs it.

**Rejected alternatives.**
- *Hand-written JSON for the Naf side.* TS29255 is in REL-19 YAML, so its DTOs are generated.
- *A USS NF binary.* ADR-0541 asks for a test double; a USS is outside the 5GC.
- *Base64 the AA payload inside JSON.* Not what `RefToBinaryData` means.
- *Fall back to the default USS when the named one is unknown.* It would send a UAV's credentials
  to a USS it did not name.
