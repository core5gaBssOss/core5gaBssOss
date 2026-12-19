## ADR-0807: ProblemDetails cause audit against TS 29.500 table 5.2.7.2-1 and each API's application errors (read-only)

**Date:** 2026-12-18. **Status:** Proposed.

**Context.** REVIEW-5ae0ef1 SBI-03 required every ProblemDetails `cause` to come from TS 29.500
table 5.2.7.2-1 or from the application-error table of the API that sends it, with the HTTP status
that table gives. Since then, many NFs and causes have been added. This audit checks every NF on
`origin/main` (ebedb4fe) against the spec tables. It changes no code. Each finding that changes
what goes on the wire is left for the user to decide.

**Method.**

- **Specs.** The stage-3 specs were fetched with `tools/specs/fetch_3gpp_specs.py`: the newest
  Release-19 version of each, not committed (ADR-0507). They are:
  - TS 29.500 V19.7.1;
  - TS 29.122, 29.222, 29.502-29.505, 29.507-29.515, 29.518-29.522, 29.525, 29.531, 29.534-29.537,
    29.540-29.543, 29.551, 29.554, 29.564, 29.565, 29.572-29.575, 29.591, 29.594, 29.598;
  - TS 32.291.
- **Spec tables.** Every row of every table whose first two cells are an upper-case name and a
  3-digit HTTP status was collected, as cause → (status, table) per TS. That is 50 rows for TS
  29.500.
- **Code.** Every upper-case string literal in `nfs/`, `bss/` and `libs/` was collected, leaving
  out tests and generated code: 1082 uses. A literal is a candidate when it is in a spec table or
  sits near cause or problem code. Each NF was mapped to the specs of the APIs it serves; for the
  PCF that is TS 29.507, 29.512-29.514, 29.525, 29.534, 29.537, 29.543, 29.551 and 29.554, and for
  the NEF TS 29.122, 29.522, 29.541, 29.551 and 29.591.
- **Classification.** Each use is checked against TS 29.500, then against its own APIs' tables,
  then against any other API's table; anything else counts as unknown. The status is taken from the
  same statement or the five lines before it.
- **Manual review.** Every use that was not a plain match was read in the code:
  - the 63 uses with no status in reach;
  - the 5 flagged as a status mismatch;
  - the 9 that use a cause from another API's table;
  - the 44 unknown literals.

**Result.** Of 1082 candidate literals:

- 684 are TS 29.500 causes with the table's status;
- 343 are causes of the NF's own APIs with that table's status;
- the rest are not ProblemDetails causes at all, but enum values in response bodies (e.g. the
  ADRF's storeResult/deleteResult, the SEPP's N32fErrorType, the SMF's AcuFailureItem reasons),
  HTTP methods, NF types, environment variable names, or causes the SMF reads from the AMF's or
  PCF's answers (TS 29.518, TS 29.512 table 5.7.3-2).

These were false hits of the first pass and are correct:

- **NEF:** CONTEXT_NOT_FOUND 404 for Nnef_SMContext (TS 29.541 table 6.1.7.3-1); QUOTA_EXCEEDED 403
  (TS 29.122).
- **PCF:** APPLICATION_AM_CONTEXT_NOT_FOUND (TS 29.534), MBS_* (TS 29.537), PDTQ_POLICY_NOT_FOUND
  (TS 29.543) and BDT_POLICY_NOT_FOUND (TS 29.554), each 404 as its table gives.
- **SMF:** POLICY_CONTEXT_NOT_FOUND 404 as the notification receiver (TS 29.512 table 5.7.3-2).
- **UDM and ADRF:** INBOUND_SERVER_ERROR 502; the 429 is a peer's status in a comment.

**Findings** (two, both non-conformant; neither is fixed here):

1. **`nfs/sepp/src/main.cpp:574-578` — a cause from another API's table.** POST `/n32f-terminate`
   on the N32 Handshake API (TS 29.573 6.1) answers an unknown n32fContextId with 404 and cause
   CONTEXT_NOT_FOUND.
   - The 404 is in TS29573_N32_Handshake.yaml.
   - CONTEXT_NOT_FOUND is not in this API's table 6.1.6.3-1, which lists REQUESTED_PARAM_MISMATCH,
     REQUESTED_PURPOSE_NOT_ALLOWED, NEGOTIATION_NOT_ALLOWED, N32C_EXCHANGE_CAPABILITY_ONGOING and
     SECURITY_PARAM_EXCHANGE_COLLISION.
   - TS 29.573 defines CONTEXT_NOT_FOUND only for N32-f: table 6.2.6.3-1 (JOSE protected message
     forwarding) and table 5.3.3.4-1 (N32-f over TLS), with **403** in both, and as an
     N32fErrorType value (table 6.1.5.3.7-1).
   - The SEPP's two N32-f uses (`main.cpp:660-663`, `815-818`) send 403, as specified.
   - **Options:**
     - (a) 404 with no cause, since neither table defines one for this case;
     - (b) keep CONTEXT_NOT_FOUND, borrowed from N32-f, and disclose it.
2. **`libs/sbi-core/src/http2_server.cpp:619-623` — status and cause do not match.** When a handler
   hits an exhausted connection pool (`nf_config::PoolExhaustedError`), every NF answers 503 with
   cause SYSTEM_FAILURE. TS 29.500 table 5.2.7.2-1 gives SYSTEM_FAILURE as 500. Its 503 causes,
   NF_CONGESTION and NF_SERVICE_CONGESTION, mean the NF is performing overload control.
   - **Options:**
     - (a) 500 SYSTEM_FAILURE (or INSUFFICIENT_RESOURCES, also 500);
     - (b) 503 with NF_SERVICE_CONGESTION, i.e. treat pool exhaustion as overload;
     - (c) 503 with no cause.
   - The status decides whether consumers retry with another instance (TS 29.500 6.10), so this is
     a wire decision.

**Decision:** record the two findings. Fixing either changes the wire, so each waits for the user's
choice of option, and each fix comes as its own PR with a test that fails without it.

**Not covered** (disclosed):

- A cause that reaches a response only through a variable built at run time and never appears as a
  literal, for example a cause relayed from a peer's answer. The literal scan does not see these.
- Whether a TS 29.500 cause is used where the API defines a more specific one.
- `invalidParams` for the NOTE 1 causes (ADR-0607 covers that).
- Non-SBI interfaces: NGAP, NAS, PFCP, Diameter, GTP, MAP and LI HI/X.
- The TM Forum `Error` bodies in `bss/`.
- Statuses where the code answers with no cause.
- CAPIF PR 2/3 (#222, #230), not yet on main. Their causes were checked when they were written
  (ADR-0794).

**Rejected alternatives.**

- **Fixing the two findings in this PR.** The audit was asked for read-only, and both fixes change
  responses on the wire, so they need the user's choice first.
- **Taking the cause catalogue from the YAML.** The OpenAPI files do not enumerate ProblemDetails
  causes (cause is a free string in TS29571_CommonData.yaml), so the spec text tables are the only
  source.

**Update (2026-12-18), the user's decisions:**

1. **SEPP, option (a):** `/n32f-terminate` for an unknown N32-f context answers 404 with no cause.
   #239 (branch `fix/sepp-n32f-terminate-no-cause`).
2. **sbi-core, option (a):** an exhausted connection pool answers 500 with SYSTEM_FAILURE.
   #240 (branch `fix/sbi-pool-exhausted-500`). The comments in the four BSS services that list "the
   pool-exhaustion 503s" among the framework's errors are corrected in #241 (Charging/BSS) and
   #242 (Products and Catalog).
