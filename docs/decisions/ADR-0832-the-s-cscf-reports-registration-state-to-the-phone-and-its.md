## ADR-0832: The S-CSCF reports registration state to the phone and its P-CSCF

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** A phone and its P-CSCF subscribe to the registration state at the S-CSCF (TS 24.229
5.1.1.3, 5.2.3). Without it they do not learn that the network has ended a registration (5.4.1.5),
and the P-CSCF (ADR-0831) would keep the IPsec of a user who is no longer registered.

**Decision:** `nfs/scscf` becomes a notifier of the "reg" event package (TS 24.229 5.4.2.1.1 and
5.4.2.1.2, RFC 3680, RFC 6665).

- The registrar reports each change once, after it has made it and with that user's other requests
  waiting. A new contact that replaces the old one is one change, so the subscription goes on.
- `reg_event.cpp` keeps the subscriptions and writes the document: always the full state, only
  identities that are not barred, and the contacts of others who share an identity.
- Allowed are the user's own identities and the URIs in the registration's Path. Others get 403.
- A contact's event is "registered" for the identity in the REGISTER, "created" for those that came
  with it, then "refreshed". It ends as "unregistered" (the phone, or a new contact), "expired",
  "rejected" (the HSS says PERMANENT_TERMINATION, or it refuses the profile) or "deactivated" (any
  other reason: the phone may register again).
- When a user's last registration ends, the notification ends the subscription, with the reason
  "noresource". So does an answer to a NOTIFY that RFC 6665 4.2.2 names, or none.
- `max_reg_event_subscriptions_per_user` bounds the subscriptions to one user; above it, 503.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `tests/integration/test_scscf_reg_event.cpp`, 10 tests with a scripted HSS and clock. The test for
  a replaced contact fails if the registrar reports the old contact separately.
- `tests/integration/test_scscf.cpp`, with real nrf, hss and scscf processes over UDP and TCP: a
  subscriber gets the state, and then the end of the registration.
- One document was read by an XML parser. It was not validated against the RFC 3680 schema.

**Disclosed.**

- Application servers cannot subscribe: the profile kept here has no filter criteria yet.
- No GRUUs (RFC 5628), wildcarded identities or the policies of 7.10.3 in the document.
- RFC 3680 4.10 recommends at most one notification every 5 seconds. There is no such limit.
- Subscriptions are in memory. After a restart the registrations are gone as well.

**Rejected alternatives.**

- *Partial state.* TS 24.229 5.4.2.1.2 asks for the full state each time.
- *The SIP dialog library of reSIProcate (DUM).* It brings its own threads and registration model
  for two messages that are simple to write.
