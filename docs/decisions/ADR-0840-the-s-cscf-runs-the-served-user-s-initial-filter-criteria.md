## ADR-0840: The S-CSCF runs the served user's initial filter criteria and routes over ISC to application servers

**Date:** 2026-12-21. **Status:** Proposed.

**Context.** Voice step 4b (ADR-0745, ADR-0572) needs the IMS node that sends Diameter Ro for each call. TS 32.260 V19.3.0 4.3 places Ro for IMS sessions in the MRFC, a SIP AS, or an IMS-GWF that the S-CSCF reaches over ISC. The S-CSCF had no initial filter criteria (iFC) and no ISC routing (disclosed in `nfs/scscf/src/calls.hpp` since ADR-0835), so no AS could be put in a call's path. This ADR builds that part of the S-CSCF. The IMS-GWF itself is the next PR.

**Decision.**
1. **The iFCs come from the HSS profile** that the S-CSCF already reads at registration: Nhss_imsSDM profile-data, `ImsServiceProfile.ifcs` of TS29562_Nhss_imsSDM.yaml (TS 29.562 V19.6.0). Each service profile keeps its own `ifcList` and its `cscfFilterSetIdList`. The S-CSCF holds the content of the shared sets as configuration (`shared_ifc_sets`, TS 29.228 shared iFC sets). A set number that the configuration lacks is skipped.
2. **Ordering and matching** follow TS 29.228 V19.2.0 B.2.2, B.2.3, Annex C and table F.1:
   - Lower priority numbers run first.
   - A missing trigger point is unconditional.
   - CNF is an AND of ORed groups; DNF is an OR of ANDed groups. `conditionNegated` negates one SPT.
   - Request-URI is matched against the hostport (SIP) or the telephone-subscriber (tel). SIP header and SDP SPTs match against each instance and each comma-separated value.
   - Patterns are POSIX extended regular expressions.
3. **ISC routing**, TS 24.229 V19.7.0 5.4.3.2 steps 3 to 5, 14A and 5.4.3.3 steps 2 to 4:
   - A matching request gets the AS URI on top of the Route, then the S-CSCF's own URI with an original dialog identifier (ODI, 5.4.3.4) in its user part.
   - It also gets P-Served-User with `sescase` and `regstate` (RFC 5502 and RFC 8498), and a type 3 orig-ioi.
   - A request that comes back with that ODI continues with the next iFC. When no iFC is left, the request goes on as before: to the I-CSCF (originating) or to the user's contact over its Path (terminating), without P-Served-User.
4. **Default handling.** Its source is the YAML's `ApplicationServer.sessionContinue`; when it is absent, the default is SESSION_CONTINUED (24.229: "or no default handling is indicated"). Two kinds of AS failure apply, as 5.4.3.2 lists them:
   - an INVITE gets no answer at all, not even 100 Trying, within `as_answer_timeout_ms` (default 4000);
   - a 408 or 5xx comes before any provisional answer, and no request has come back with the ODI.

   On such a failure the AS is passed by, and the Record-Route entry towards it is taken back. When `sessionContinue` is false, the AS's answer goes back instead, or a 408 if the AS stayed silent. The SIP relay (`libs/ims-sip`) gained an optional `fail_over` hook for this, which sends the same server transaction on a new branch. Ways without it behave as before.
5. **Record-Route.** The S-CSCF record-routes every pass, an operator-policy choice that 13 b allows. A leg between the S-CSCF and an AS is marked `as_leg`. When a registration ends, only the user's own leg is released; its BYEs pass through the AS legs.

**Disclosed, not built (also in `calls.hpp` and `filter_criteria.hpp`).**
- Services for unregistered users: the ORIGINATING_UNREGISTERED and TERMINATING_UNREGISTERED iFCs don't run. An unregistered user's call still gets 480.
- A Request-URI that an AS changed on the terminating side (call forwarding) goes to the I-CSCF as it is. There are no ORIGINATING_CDIV iFCs and no History-Info.
- ServiceInformation is not put into the body. P-Charging-Function-Addresses (step 8) is not added.
- Every AS is taken to be in the trust domain, so access-network-charging-info is kept towards it.
- REGISTER triggers and third-party registration are not built. An SPT that only names a registration type never matches.
- SWS/LWS folding of header values relies on reSIProcate's unfolding.
- A non-INVITE has no silence timer: its failure is the stack's own 408 after Timer F.
- An ODI lives 185 s. A request that comes back later gets 481.
- The lab configuration has no shared sets yet (`shared_ifc_sets: []`). The HSS seeds name set 1, so no AS is invoked until the IMS-GWF PR configures one.

**Rejected alternatives.**
- **Not record-routing towards the AS:** 13 b allows it. But then a subsequent request from the phone would skip the S-CSCF between the P-CSCF and the AS, and the S-CSCF could not release the call when the registration ends.
- **One dialog entry for both legs:** a B2BUA AS changes the dialog identifiers, so the legs must be told apart.
- **Retrying inside the Calls code with a new client transaction of its own:** the relay owns the server transaction, its CANCEL and its timers. A hook there keeps one transaction per request.
- **A silence timer for every method:** a proxy AS does not send 100 Trying for a non-INVITE. A short timer would end requests that are progressing normally.

**Verified (2026-12-21, local, scscf_registrar_tests 50 passed).** These tests cover the decision:
- ScscfIsc.AnOriginatingCallGoesToTheMatchingAsAndOnWhenItComesBack
- FilterCriteriaRunInPriorityOrderSharedSetsIncluded
- AStaleOriginalDialogIdentifierIsRefused
- ATerminatingCallGoesThroughItsAsBeforeTheUe
- AnAsThatDoesNotAnswerIsPassedBy
- AnAsFailingBeforeRingingIsPassedByButNotOnceItCameBack
- SessionTerminatedEndsTheCallWhenTheAsFails
- ScscfFilterCriteria.AnnexCExampleInBothForms
- RequestUriSessionCaseAndSdp
- OwnAndSharedSetsInPriorityOrder

Other suites, all passed:
- pcscf_register_tests 30 passed and icscf_proxy_tests 20 passed, both using the changed relay.
- The 20 process-level Scscf tests (ctest -R 'Scscf\.').

Three mutations each fail a named test: removing the default handling, removing the came-back check, and reading DNF as CNF.
