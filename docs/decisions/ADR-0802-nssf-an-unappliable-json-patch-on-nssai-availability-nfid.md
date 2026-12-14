## ADR-0802: NSSF: an unappliable JSON Patch on nssai-availability/{nfId} answers 400 INVALID_MSG_FORMAT

**Date:** 2026-12-14. **Status:** Proposed.

**Context.** Before this change, `NssaiAvailabilityStore::patch` returned `nullopt` in two cases:
no resource for the nfId, and an RFC 6902 patch that cannot be applied (e.g. a "replace" of a
member that does not exist, RFC 6902 4.3). The NSSAIAvailabilityPatch handler
(`nfs/nssf/src/main.cpp`) answered both with 404 RESOURCE_NOT_FOUND.

For the unknown nfId that is right: TS 29.531 V19.7.0 table 6.2.7.3-1 defines RESOURCE_NOT_FOUND
(404) for Nnssf_NSSAIAvailability, and the PATCH and DELETE response tables 6.2.3.2.3.2/3 list it.
For a patch that cannot be applied to an existing resource it is wrong: the resource exists.

**Decision:** The store reports why it failed: `std::expected<json, PatchFailure>`, with
`PatchFailure::NotFound` or `PatchFailure::Unappliable`. An unappliable patch leaves the stored
value unchanged, as before. The handler answers:

- unknown nfId: 404 RESOURCE_NOT_FOUND (unchanged);
- existing nfId, unappliable patch: **400 INVALID_MSG_FORMAT** (TS 29.500 V19.7.1 table
  5.2.7.2-1). This is a wire change from 404. TS 29.531 defines no API-specific cause for it, and
  400 is in the PATCH response table. User-approved on 2026-12-14.

**Disclosed, not changed here.**

- The subscriptions PATCH (`/nssai-availability/subscriptions/{subscriptionId}`) has the same
  conflation. `NssaiAvailabilitySubscriptionStore::patch` returns `nullopt` for both cases, and
  the handler answers 404 SUBSCRIPTION_NOT_FOUND for both. The fix was scoped to `{nfId}`; the
  subscriptions route is left for the cause audit (approved for after CAPIF PR 3).
- A cause audit across all NFs, against TS 29.500 table 5.2.7.2-1 and each API's own
  application-error tables, is approved as a separate read-only ADR after wave 1. It is not done
  here.

**Rejected alternatives.**

- **Keep 404 for both:** it tells the AMF that its NSSAI availability data is gone when it is not.
- **409 Conflict or 422 Unprocessable Entity** (RFC 5789 2.2): neither is in the PATCH response
  table of TS 29.531 6.2.3.2.3.2. 400 is, with a TS 29.500 cause.
- **A new TS 29.531 cause:** inventing causes is forbidden.

**Verified** (2026-12-14, local Debug build with coverage, `ctest -j1`).

- `ctest -R Nssf` passed 26 of 26, including the new
  `NssfAuthorization.AnUnappliablePatchIsInvalidMsgFormatAndAnUnknownNfIdIsNotFound` (real nrf
  and nssf processes).
- **Fails without the fix:** with main's handler in `nfs/nssf/src/main.cpp`, the new test fails.
  An existing nfId with an unappliable patch answers 404 RESOURCE_NOT_FOUND. It passes again with
  the fix.
- **Not run here:** the full ctest suite; CI runs it.
- **Build note:** built in a tree that also held the unmerged CAPIF branch (#214 and PR 2). The
  NSSF does not use CAPIF code.
