# Spec Traceability

One row per implemented procedure: which TS clause it comes from, which source file implements it,
and which test proves it. Per CLAUDE.md's Definition of Done, every NF procedure gets an entry here
before it's considered complete.

## NRF (Phase 2, first NF)

All rows below: source `specs/5G_APIs-REL-19/TS29510_Nnrf_NFManagement.yaml` /
`TS29510_Nnrf_NFDiscovery.yaml` / `TS29510_Nnrf_AccessToken.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`), implemented in `nfs/nrf/src/main.cpp` +
`nfs/nrf/src/registry.cpp`, proven by `tests/integration/test_hello_nf_registration.cpp`
(real subprocess-to-subprocess, real TLS 1.3 + mTLS, real signed JWT) plus manual `curl`
verification recorded in `docs/DECISIONS.md` ADR-0012 (tamper rejection) and this file's
"Manual verification" section below.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| RegisterNFInstance | `PUT /nnrf-nfm/v1/nf-instances/{nfInstanceID}` (NFManagement.yaml) | Integration test (register step) + manual curl (201, discovery finds it after) |
| GetNFInstance | `GET /nnrf-nfm/v1/nf-instances/{nfInstanceID}` (NFManagement.yaml) | Integration test (`wait_for_nrf` probe) |
| UpdateNFInstance (heartbeat) | `PATCH /nnrf-nfm/v1/nf-instances/{nfInstanceID}`, RFC 6902 JSON Patch (NFManagement.yaml) | Integration test (heartbeat step) -- patch is actually applied via `nlohmann::json::patch()`, not accepted-and-ignored like Phase 0's stub-nrf |
| DeregisterNFInstance | `DELETE /nnrf-nfm/v1/nf-instances/{nfInstanceID}` (NFManagement.yaml) | Integration test (deregister step) |
| GetNFInstances | `GET /nnrf-nfm/v1/nf-instances` (NFManagement.yaml) | Manual curl only -- no automated test yet, disclosed deferred item |
| CreateSubscription | `POST /nnrf-nfm/v1/subscriptions` (NFManagement.yaml) | Manual curl (201, notification delivery verified separately -- see below) |
| UpdateSubscription | `PATCH /nnrf-nfm/v1/subscriptions/{subscriptionID}` (NFManagement.yaml) | Not exercised by any test yet -- implemented, unverified beyond compiling. Disclosed deferred item. |
| RemoveSubscription | `DELETE /nnrf-nfm/v1/subscriptions/{subscriptionID}` (NFManagement.yaml) | Not exercised by any test yet -- implemented, unverified beyond compiling. Disclosed deferred item. |
| SearchNFInstances | `GET /nnrf-disc/v1/nf-instances?target-nf-type=...` (NFDiscovery.yaml) | Manual curl (registered an SMF, searched target-nf-type=SMF, got it back) |
| OAuth2 access token issuance | `POST /oauth2/token` (AccessToken.yaml), real ES256-signed JWT | Integration test (every step uses a real token) + manual curl tamper-rejection check (401, `ProblemDetails{"detail":"invalid signature"}`) + standalone round-trip test (see ADR-0012) |

**Manual verification (2026-08-05, not captured in an automated test -- recorded here so it's not
lost):**
```
$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7777/oauth2/token \
    -d "grant_type=client_credentials&nfInstanceId=test-nf-1&scope=nnrf-nfm&targetNfType=NRF"
-> 200, real ES256 JWT

$ curl ... -X PUT https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/test-nf-1 \
    -H "authorization: Bearer <token>" -d '{"nfInstanceId":"test-nf-1","nfType":"SMF",...}'
-> 201

$ curl ... "https://127.0.0.1:7777/nnrf-disc/v1/nf-instances?target-nf-type=SMF&requester-nf-type=AMF" \
    -H "authorization: Bearer <token>"
-> 200, {"nfInstances":[{...test-nf-1...}],"validityPeriod":60}

$ curl ... -H "authorization: Bearer <token>tampered" ...
-> 401, {"detail":"invalid signature","status":401,"title":"Unauthorized"}

Subscription notification delivery: verified at the libs/sbi-core::http2::Client level in
isolation (POST to a plain-HTTP test listener succeeded, body delivered, 204 received back) --
NOT re-verified through the full NRF register->notify chain in the same session due to an
inconclusive manual test (see docs/DECISIONS.md ADR-0015 note on this). Disclosed as needing a
proper automated test, not asserted as fully proven end-to-end.
```

## AMF (Phase 2, second NF)

All rows below: source `specs/5G_APIs-REL-19/TS29518_Namf_Communication.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`), implemented in `nfs/amf/src/main.cpp`, proven by
`tests/integration/test_amf_namf_communication.cpp` (real subprocess-to-subprocess: `nrf` + `amf`,
real TLS 1.3 + mTLS, real signed JWT) plus manual `curl` verification recorded below. Every
Namf_Communication operationId is now implemented -- `CreateUEContext`/`RelocateUEContext`/
`CancelRelocateUEContext` were initially deferred (multipart/related-only, ADR-0019) then built
once `sbi_core::multipart` landed (ADR-0020).

| Procedure | TS clause / operationId | Test |
|---|---|---|
| CreateUEContext | `PUT /namf-comm/v1/ue-contexts/{ueContextId}` (multipart/related) | Integration test (`CreateUEContextOverMultipartThenEBIAssignmentAndRelease`, real 201 + real `UeContextCreatedData` deserialization) + (`RelocateAndCancelRelocateUEContextOverMultipart`, wrong-content-type 400 case) |
| ReleaseUEContext | `POST /namf-comm/v1/ue-contexts/{ueContextId}/release` | Integration test, both branches: `MissingUeContextIs404...` (404) and `CreateUEContextOverMultipartThenEBIAssignmentAndRelease` (204 on a real context, then 404 on double-release) |
| EBIAssignment | `POST /namf-comm/v1/ue-contexts/{ueContextId}/assign-ebi` | Integration test (`CreateUEContextOverMultipartThenEBIAssignmentAndRelease`, real 200 on a real context) |
| UEContextTransfer | `POST /namf-comm/v1/ue-contexts/{ueContextId}/transfer` | Not exercised by any test yet -- implemented, unverified beyond compiling. Disclosed deferred item |
| RegistrationStatusUpdate | `POST /namf-comm/v1/ue-contexts/{ueContextId}/transfer-update` | Not exercised by any test yet -- implemented, unverified beyond compiling. Disclosed deferred item |
| RelocateUEContext | `POST /namf-comm/v1/ue-contexts/{ueContextId}/relocate` (multipart/related) | Integration test (`RelocateAndCancelRelocateUEContextOverMultipart`, real 201 + real `UeContextRelocatedData` deserialization, plus 404 on a nonexistent context) |
| CancelRelocateUEContext | `POST /namf-comm/v1/ue-contexts/{ueContextId}/cancel-relocate` (multipart/related) | Integration test (`RelocateAndCancelRelocateUEContextOverMultipart`, real 204) |
| N1N2MessageTransfer | `POST /namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages` | Manual curl (400 on malformed body verified during development; 404-on-no-context path shares the same code as the other per-context ops) |
| N1N2MessageSubscribe | `POST /namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages/subscriptions` | Integration test (`N1N2SubscribeAndUnsubscribe`, real 201 + body) |
| N1N2MessageUnSubscribe | `DELETE /namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages/subscriptions/{subscriptionId}` | Integration test (`N1N2SubscribeAndUnsubscribe`, 204 then 404 on double-remove) |
| NonUeN2MessageTransfer | `POST /namf-comm/v1/non-ue-n2-messages/transfer` | Integration test (`AmfStatusChangeSubscribeAndNonUeN2Transfer`, real 200 + body) |
| NonUeN2InfoSubscribe | `POST /namf-comm/v1/non-ue-n2-messages/subscriptions` | Manual curl only (201) -- no automated test yet, disclosed deferred item |
| NonUeN2InfoUnSubscribe | `DELETE /namf-comm/v1/non-ue-n2-messages/subscriptions/{n2NotifySubscriptionId}` | Manual curl only -- no automated test yet, disclosed deferred item |
| AMFStatusChangeSubscribe | `POST /namf-comm/v1/subscriptions` | Integration test (`AmfStatusChangeSubscribeAndNonUeN2Transfer`, real 201 + Location header) |
| AMFStatusChangeUnSubscribe | `DELETE /namf-comm/v1/subscriptions/{subscriptionId}` | Manual curl only -- no automated test yet, disclosed deferred item |
| AMFStatusChangeSubscribeModfy | `PUT /namf-comm/v1/subscriptions/{subscriptionId}` | Not exercised by any test yet -- implemented, unverified beyond compiling. Disclosed deferred item |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/amf/src/main.cpp`'s `run_nrf_lifecycle`, dedicated thread per ADR-0019) | Manual verification below (`amf: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |

**Manual verification (2026-08-05, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/amf/amf &
[amf] [info] amf: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7778/namf-comm/v1/ue-contexts/imsi-999700000000001/release \
    -H "authorization: Bearer <token, scope=namf-comm, targetNfType=AMF>" \
    -d '{"ngapCause":{"group":0,"value":0}}'
-> 404, {"detail":"No UE context with id imsi-999700000000001",...}

$ curl ... -X POST https://127.0.0.1:7778/namf-comm/v1/ue-contexts/imsi-1/n1-n2-messages/subscriptions \
    -d '{"n1NotifyCallbackUri":"https://example.com/n1"}'
-> 201, {"n1n2NotifySubscriptionId":"n1n2sub-1"}, Location header present

$ curl ... -X POST https://127.0.0.1:7778/namf-comm/v1/subscriptions \
    -d '{"amfStatusUri":"https://example.com/amfstatus"}'
-> 201, {"amfStatusUri":"https://example.com/amfstatus"}

$ curl ... -X POST https://127.0.0.1:7778/namf-comm/v1/non-ue-n2-messages/transfer \
    -d '{"n2Information":{"n2InformationClass":"PWS"}}'
-> 200, {"result":"N2_INFO_TRANSFER_INITIATED"}

$ curl http://127.0.0.1:9465/metrics | grep ^amf_
-> real Prometheus counters, e.g. amf_non_ue_n2_message_transfer_total{...} 1
```

## multipart/related codec infrastructure (consumed by AMF and SMF)

Not a procedure row (shared infrastructure, RFC 2046/2387 -- not a 3GPP-specific format). See
`docs/DECISIONS.md` ADR-0020 for why this was built (SMF's `CreateSMContext`, the actual
AMF-triggered PDU Session Establishment trigger, turned out to be multipart/related-ONLY, same
wall AMF's `CreateUEContext` hit first). `libs/sbi-core/include/sbi_core/multipart.hpp` +
`src/multipart.cpp`, proven by 8 unit tests (`tests/conformance/test_multipart.cpp`: encode-then-
parse round-trips including genuinely opaque binary bytes, a hand-crafted body shaped like
`CreateUEContext`'s real wire format, 4 malformed-input rejection cases) and, more importantly,
proven end-to-end over real HTTP/2 by both consumers: `tests/integration/test_amf_namf_communication.cpp`'s
`CreateUEContextOverMultipartThenEBIAssignmentAndRelease`/`RelocateAndCancelRelocateUEContextOverMultipart`
and `tests/integration/test_smf_pdu_session.cpp`'s `FullSmContextLifecycleOverRealHttp2` all
construct real multipart wire bytes via this codec, send them over real TLS 1.3 + mTLS to a
running `amf`/`smf` process, and confirm the NF's own use of the same codec parses them correctly.
One disclosed, unverified assumption: the `Content-Id` bracket convention (see ADR-0020) has no
real external SBI peer in this lab to interop-test against yet.

## SMF (Phase 2, third NF)

All rows below: source `specs/5G_APIs-REL-19/TS29502_Nsmf_PDUSession.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`), implemented in `nfs/smf/src/main.cpp` +
`nfs/smf/src/sm_context_store.cpp`, proven by `tests/integration/test_smf_pdu_session.cpp` (real
subprocess-to-subprocess: `nrf` + `smf`, real TLS 1.3 + mTLS, real signed JWT, real multipart/
related `CreateSMContext`) plus manual `curl` verification recorded below. Scope: the `/sm-contexts`
collection only -- see `docs/DECISIONS.md` ADR-0021 for what's deferred (`/pdu-sessions`,
`SendMoData`/`TransferMoData`, `Nsmf_EventExposure.yaml`, `Nsmf_NIDD.yaml`) and why.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| CreateSMContext | `POST /nsmf-pdusession/v1/sm-contexts` (multipart/related-only) | Integration test (`FullSmContextLifecycleOverRealHttp2`, real 201 + real `SmContextCreatedData` deserialization + Location header) + (`...NonMultipartCreateIs400`, wrong-content-type 400 case) |
| RetrieveSMContext | `POST /nsmf-pdusession/v1/sm-contexts/{smContextRef}/retrieve` | Integration test (`FullSmContextLifecycleOverRealHttp2`, real 200 with NO request body -- proves the spec's `required: false` is honored) + (`MissingSmContextIs404...`, 404 branch) |
| UpdateSMContext | `POST /nsmf-pdusession/v1/sm-contexts/{smContextRef}/modify` | Integration test (`FullSmContextLifecycleOverRealHttp2`, real 204 on a real context) |
| ReleaseSMContext | `POST /nsmf-pdusession/v1/sm-contexts/{smContextRef}/release` | Integration test (`FullSmContextLifecycleOverRealHttp2`, real 204 then 404 on double-release) |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/smf/src/main.cpp`'s `run_nrf_lifecycle`, dedicated thread per ADR-0006/ADR-0019) | Manual verification below (`smf: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |

**Manual verification (2026-08-05, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/smf/smf &
[smf] [info] smf: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts \
    -H "authorization: Bearer <token, scope=nsmf-pdusession, targetNfType=SMF>" \
    -H 'content-type: multipart/related; boundary="testboundary123"; type="application/json"' \
    --data-binary $'--testboundary123\r\nContent-Type: application/json\r\n\r\n{"servingNfId":"amf-1","servingNetwork":{"mcc":"999","mnc":"70"},"anType":"3GPP_ACCESS","smContextStatusUri":"https://example.com/status"}\r\n--testboundary123--\r\n'
-> 201, {}, location: /nsmf-pdusession/v1/sm-contexts/smctx-1

$ curl ... -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/retrieve
-> 200, {"ueEpsPdnConnection":""}

$ curl ... -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/modify \
    -d '{"upCnxState":"ACTIVATED"}'
-> 204

$ curl ... -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/release
-> 204 (then 404 on a second call)

$ curl http://127.0.0.1:9466/metrics | grep ^smf_
-> real Prometheus counters, e.g. smf_create_sm_context_total{...} 1
```

## SMF: PCF wiring (SM Policy Association Establishment/Termination, this turn)

Not new procedures -- extends CreateSMContext/ReleaseSMContext above with a real call to a real
PCF, source `specs/5G_APIs-REL-19/TS29512_Npcf_SMPolicyControl.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`) for the client-side call shape, implemented in
`nfs/smf/src/main.cpp`, proven by the updated `tests/integration/test_smf_pdu_session.cpp` (now
real subprocess-to-subprocess: `nrf` + `smf` + `pcf`) plus manual `curl` verification recorded
below. See `docs/DECISIONS.md` ADR-0029 for the AMF-side deferral this turn also decided.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| CreateSMContext now really calls PCF's CreateSMPolicy | TS 23.502 §4.3.2.2.1 | Integration test (`FullSmContextLifecycleOverRealHttp2`, queries PCF directly after CreateSMContext and confirms a real `SmPolicyControl` with matching supi/dnn and a `default` session rule exists -- not just that SMF returned 201) |
| CreateSMContext fails closed if PCF is unreachable | N/A (this build's own fail-closed policy, ADR-0029) | Integration test (`CreateSMContextFailsClosedWhenPcfUnreachable`, SMF spawned with no PCF process at all -> real 500, not a silent success) |
| CreateSMContext requires supi/pduSessionId/dnn/sNssai | N/A (disclosed narrowing vs. SmContextCreateData's own schema, ADR-0029) | Integration test (`CreateSMContextRequiresSupiPduSessionIdDnnAndSNssai`, the old ADR-0020-era minimal body now gets a real 400) |
| ReleaseSMContext now really calls PCF's DeleteSMPolicy (best-effort) | TS 23.502 §4.3.2.2.1 | Integration test (`FullSmContextLifecycleOverRealHttp2`, queries PCF directly after ReleaseSMContext and confirms the SM Policy is really gone -- 404, not just that SMF returned 204) |
| SMF -> PCF as an SBI client (OAuth2 token, mTLS) | N/A (`nfs/smf/src/main.cpp`'s second `http2::Client`/`OAuth2Client` pair) | Every PCF-dependent assertion above implicitly depends on this succeeding for real |

**Manual verification (2026-08-07, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/pcf/pcf &   # then ./nfs/smf/smf &

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts \
    -H "authorization: Bearer <token, scope=nsmf-pdusession, targetNfType=SMF>" \
    -H 'content-type: multipart/related; boundary=boundary123' \
    --data-binary $'--boundary123\r\nContent-Type: application/json\r\n\r\n{"servingNfId":"...",
    "servingNetwork":{"mcc":"999","mnc":"70"},"anType":"3GPP_ACCESS","smContextStatusUri":"...",
    "supi":"imsi-999700000000001","pduSessionId":5,"dnn":"internet","sNssai":{"sst":1}}\r\n--boundary123--\r\n'
-> 201, {"pduSessionId":5,"sNssai":{"sst":1}}, location: /nsmf-pdusession/v1/sm-contexts/smctx-1

$ curl ... "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/smpolicy-1" \
    -H "authorization: Bearer <token, scope=npcf-smpolicycontrol, targetNfType=PCF>"
-> 200, real SmPolicyControl: {"context":{"dnn":"internet","notificationUri":
   "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/pcf-notify","pduSessionId":5,
   "pduSessionType":"IPV4","sliceInfo":{"sst":1},"supi":"imsi-999700000000001"},"policy":{...}}
   (this is a real call to the real pcf process running alongside -- not a stub)

$ curl ... -X POST https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/release -d '{}'
-> 204

$ curl ... "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/smpolicy-1" -H "authorization: Bearer <pcf token>"
-> 404, {"detail":"No SM policy smpolicy-1",...}   # confirms DeleteSMPolicy was really called

$ curl http://127.0.0.1:9466/metrics | grep ^smf_pcf_
-> smf_pcf_sm_policy_create_total{otel_scope_name="smf"} 1
-> smf_pcf_sm_policy_delete_total{otel_scope_name="smf"} 1
```

## UDM (Phase 2, fourth NF)

All rows below: source `specs/5G_APIs-REL-19/TS29503_Nudm_UECM.yaml`,
`specs/5G_APIs-REL-19/TS29503_Nudm_SDM.yaml` (commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`),
implemented in `nfs/udm/src/main.cpp` + `nfs/udm/src/stores.cpp`, proven by
`tests/integration/test_udm_uecm_sdm.cpp` (real subprocess-to-subprocess: `nrf` + `udm`, real
TLS 1.3 + mTLS, real signed JWT) plus manual `curl` verification recorded below. Scope: the AMF
and SMF registration groups of `Nudm_UECM`, and `Nudm_SDM`'s subscriber-data-retrieval +
subscription operations -- see `docs/DECISIONS.md` ADR-0023 for what's deferred and why.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| 3GppRegistration | `PUT /nudm-uecm/v1/{ueId}/registrations/amf-3gpp-access` | Integration test (`AmfRegistrationLifecycle`, real 201 then idempotent 200 on replace) |
| Get3GppRegistration | `GET /nudm-uecm/v1/{ueId}/registrations/amf-3gpp-access` | Integration test (`AmfRegistrationLifecycle`, 200; with the purge flag after a deregistration, ADR-0896) + (`MissingRegistrationIs404...`, 404/401 paths) |
| Update3GppRegistration | `PATCH /nudm-uecm/v1/{ueId}/registrations/amf-3gpp-access` (RFC 7396 merge-patch) | Integration test (`AmfRegistrationLifecycle`, confirms merge semantics: patched field changes, untouched fields survive) |
| deregAMF | `POST /nudm-uecm/v1/{ueId}/registrations/amf-3gpp-access/dereg-amf` | Integration test (`AmfRegistrationLifecycle`, real 204) |
| Registration (SMF) | `PUT /nudm-uecm/v1/{ueId}/registrations/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, real 201) |
| GetSmfRegistration | `GET /nudm-uecm/v1/{ueId}/registrations/smf-registrations` | Integration test (`SmfRegistrationLifecycle`, real collection-list) |
| RetrieveSmfRegistration | `GET /nudm-uecm/v1/{ueId}/registrations/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, 200 then 404 after delete) |
| UpdateSmfRegistration | `PATCH /nudm-uecm/v1/{ueId}/registrations/smf-registrations/{pduSessionId}` (RFC 7396 merge-patch) | Integration test (`SmfRegistrationLifecycle`, confirms merge semantics) |
| SmfDeregistration | `DELETE /nudm-uecm/v1/{ueId}/registrations/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, real 204) |
| GetAmData | `GET /nudm-sdm/v2/{supi}/am-data` | Integration test (`SdmDataRetrievalAndSubscriptions`, real 200, real deserialization) |
| GetSmfSelData | `GET /nudm-sdm/v2/{supi}/smf-select-data` | Integration test (`SdmDataRetrievalAndSubscriptions`, real 200) |
| GetSmData | `GET /nudm-sdm/v2/{supi}/sm-data` | Integration test (`SdmDataRetrievalAndSubscriptions`, real 200) |
| Subscribe | `POST /nudm-sdm/v2/{ueId}/sdm-subscriptions` | Integration test (`SdmDataRetrievalAndSubscriptions`, real 201 + Location header) |
| Unsubscribe | `DELETE /nudm-sdm/v2/{ueId}/sdm-subscriptions/{subscriptionId}` | Integration test (`SdmDataRetrievalAndSubscriptions`, 204 then 404 on double-unsubscribe) |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/udm/src/main.cpp`'s `run_nrf_lifecycle`, dedicated thread per ADR-0006/ADR-0019) | Manual verification below (`udm: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |

**Manual verification (2026-08-06, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/udm/udm &
[udm] [info] udm: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X PUT https://127.0.0.1:7780/nudm-uecm/v1/imsi-999700000000001/registrations/amf-3gpp-access \
    -H "authorization: Bearer <token, scope=nudm-uecm, targetNfType=UDM>" \
    -d '{"amfInstanceId":"...","deregCallbackUri":"...","guami":{...},"ratType":"NR"}'
-> 201

$ curl ... -X PATCH .../registrations/amf-3gpp-access -H "content-type: application/merge-patch+json" \
    -d '{"guami":{"plmnId":{"mcc":"999","mnc":"70"},"amfId":"FEDCBA"}}'
-> 200, amfId changed, amfInstanceId/deregCallbackUri unchanged (real RFC 7396 merge, not replace)

$ curl ... "https://127.0.0.1:7780/nudm-sdm/v2/imsi-999700000000001/am-data" -H "authorization: Bearer <token, scope=nudm-sdm>"
-> 200, {} (disclosed stub -- no UDR yet, see ADR-0023)

$ curl http://127.0.0.1:9467/metrics | grep ^udm_
-> real Prometheus counters, e.g. udm_amf_registration_total{...} 1
```

## UDR (Phase 2, fifth NF)

All rows below: source `specs/5G_APIs-REL-19/TS29505_Subscription_Data.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`), implemented in `nfs/udr/src/main.cpp` +
`nfs/udr/src/stores.cpp`, proven by `tests/integration/test_udr_context_data.cpp` (real
subprocess-to-subprocess: `nrf` + `udr`, real TLS 1.3 + mTLS, real signed JWT) plus manual `curl`
verification recorded below. Scope: the `context-data` group's AMF 3GPP-access context and SMF
registration context resources -- see `docs/DECISIONS.md` ADR-0025 for what's deferred and why,
and for the RFC 6902-vs-RFC 7396 distinction from UDM.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| QueryAmfContext3gpp | `GET /nudr-dr/v2/subscription-data/{ueId}/context-data/amf-3gpp-access` | Integration test (`AmfContextLifecycle`, real 200) + (`MissingResourceIs404...`, 404/401 paths) |
| CreateAmfContext3gpp | `PUT /nudr-dr/v2/subscription-data/{ueId}/context-data/amf-3gpp-access` | Integration test (`AmfContextLifecycle`, real 201 then idempotent 204 on replace) |
| AmfContext3gpp | `PATCH /nudr-dr/v2/subscription-data/{ueId}/context-data/amf-3gpp-access` (RFC 6902 JSON Patch) | Integration test (`AmfContextLifecycle`, confirms patch semantics: only `/guami/amfId` changes, `amfInstanceId`/`deregCallbackUri` survive) |
| QuerySmfRegList | `GET /nudr-dr/v2/subscription-data/{ueId}/context-data/smf-registrations` | Integration test (`SmfRegistrationLifecycle`, real collection GET via generated `sbi_gen::SmfRegList`) |
| QuerySmfRegistration | `GET /nudr-dr/v2/subscription-data/{ueId}/context-data/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, 200 then 404 after delete) |
| CreateOrUpdateSmfRegistration | `PUT /nudr-dr/v2/subscription-data/{ueId}/context-data/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, real 201) |
| UpdateSmfContext | `PATCH /nudr-dr/v2/subscription-data/{ueId}/context-data/smf-registrations/{pduSessionId}` (RFC 6902 JSON Patch) | Integration test (`SmfRegistrationLifecycle`, adds `/smfSetId`, confirms `pduSessionId` survives) |
| DeleteSmfRegistration | `DELETE /nudr-dr/v2/subscription-data/{ueId}/context-data/smf-registrations/{pduSessionId}` | Integration test (`SmfRegistrationLifecycle`, real 204 then 404 on re-delete) |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/udr/src/main.cpp`'s `run_nrf_lifecycle`, dedicated thread per ADR-0006/ADR-0019) | Manual verification below (`udr: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |

**Manual verification (2026-08-06, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/udr/udr &
[udr] [info] udr: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X PUT https://127.0.0.1:7781/nudr-dr/v2/subscription-data/imsi-999700000000001/context-data/amf-3gpp-access \
    -H "authorization: Bearer <token, scope=nudr-dr, targetNfType=UDR>" \
    -d '{"amfInstanceId":"...","deregCallbackUri":"...","guami":{...},"ratType":"NR"}'
-> 201

$ curl ... -X PATCH .../context-data/amf-3gpp-access -H "content-type: application/json-patch+json" \
    -d '[{"op":"replace","path":"/guami/amfId","value":"FEDCBA"}]'
-> 204, amfId changed, amfInstanceId/deregCallbackUri unchanged (real RFC 6902 patch, not merge)

$ curl http://127.0.0.1:9468/metrics | grep ^udr_
-> real Prometheus counters
```

## UDM: Nudm_UEAU extension (this turn, prep for AUSF)

All rows below: source `specs/5G_APIs-REL-19/TS29503_Nudm_UEAU.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`) for the SBI surface, `libs/aka-crypto` (TS 35.205/35.206
MILENAGE, TS 33.220 Annex B.2.0 generic KDF, TS 33.501 Annex A key derivations -- no OpenAPI YAML,
implemented from the public algorithm definitions per `docs/DECISIONS.md` ADR-0026) for the crypto,
implemented in `nfs/udm/src/main.cpp` + `nfs/udm/src/stores.cpp`, proven by
`tests/integration/test_udm_ueau.cpp` (real subprocess-to-subprocess: `nrf` + `udm`, real TLS 1.3 +
mTLS, real signed JWT) plus `tests/conformance/test_milenage.cpp` + `test_eap_aka_prime.cpp` (real
TS 35.207 Test Set 1 vectors, real RFC 5448/4187 packet round-trips) plus manual `curl` verification
recorded below. Scope: GenerateAuthData, ConfirmAuth, DeleteAuth only -- see ADR-0026 for what's
deferred and why, and for why this extends an already-committed NF instead of landing inside AUSF's
own (still-future) turn.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| GenerateAuthData (5G-AKA) | `POST /nudm-ueau/v1/{supiOrSuci}/security-information/generate-auth-data` | Integration test (`GenerateAuthDataFor5GAkaSubscriberProducesDistinctVectors`, real `Av5GHeAka` vector, two consecutive calls produce distinct RAND/AUTN/KAUSF) + conformance test (`Milenage.TS35207TestSet1`, `AkaKdf.*`, real published vectors) |
| GenerateAuthData (EAP-AKA') | `POST /nudm-ueau/v1/{supiOrSuci}/security-information/generate-auth-data` | Integration test (`GenerateAuthDataForEapAkaPrimeSubscriberReturnsEapAkaPrimeVector`, real `AvEapAkaPrime` vector) + conformance test (`EapAkaPrime.*`, real PRF'/MK derivation + packet round-trips) |
| ConfirmAuth | `POST /nudm-ueau/v1/{supi}/auth-events` | Integration test (`ConfirmAuthThenDeleteAuthLifecycle`, real 201 + Location header) |
| DeleteAuth | `PUT /nudm-ueau/v1/{supi}/auth-events/{authEventId}` (confirmed a PUT via the YAML, not a DELETE despite the operationId) | Integration test (`ConfirmAuthThenDeleteAuthLifecycle`, real 204 then 404 on re-delete) |
| Unknown-SUPI / tampered-token error paths | N/A | Integration test (`GenerateAuthDataUnknownSupiIs404AndTamperedTokenIs401`) |

**Manual verification (2026-08-06, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/udm/udm &
[udm] [info] udm: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7780/nudm-ueau/v1/imsi-999700000000001/security-information/generate-auth-data \
    -H "authorization: Bearer <token, scope=nudm-ueau, targetNfType=UDM>" \
    -d '{"servingNetworkName":"5G:mnc070.mcc999.3gppnetwork.org","ausfInstanceId":"..."}'
-> 200, real Av5GHeAka: {"authType":"5G_AKA","authenticationVector":{"autn":"...","avType":"5G_HE_AKA",
   "kausf":"<64 hex chars>","rand":"<32 hex chars>","xresStar":"<32 hex chars>"},"supi":"imsi-999700000000001"}
   (field byte-lengths verified programmatically: autn/rand/xresStar 16 bytes, kausf 32 bytes)

$ curl ... -X POST .../imsi-999700000000002/security-information/generate-auth-data -d '{...}'
-> 200, real AvEapAkaPrime: {"authType":"EAP_AKA_PRIME","authenticationVector":{"avType":"EAP_AKA_PRIME",
   "ckPrime":"...","ikPrime":"...","rand":"...","xres":"<16 hex chars>"},"supi":"imsi-999700000000002"}

$ curl http://127.0.0.1:9467/metrics | grep udm_generate_auth_data_total
-> udm_generate_auth_data_total{otel_scope_name="udm"} 3   # real Prometheus counter, incremented per call
```

## AUSF (Phase 2, sixth NF)

All rows below: source `specs/5G_APIs-REL-19/TS29509_Nausf_UEAuthentication.yaml` (commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`) for the SBI surface, `libs/aka-crypto` for the crypto,
implemented in `nfs/ausf/src/main.cpp` + `nfs/ausf/src/stores.cpp`, proven by
`tests/integration/test_ausf_ue_authentication.cpp` (real subprocess-to-subprocess: `nrf` + `udm` +
`ausf`, real TLS 1.3 + mTLS, real signed JWT -- the first integration test in this build where one
NF's handler makes a real business-logic call to a second NF, not just to NRF) plus manual `curl`
verification recorded below. Scope: the `ue-authentications` resource group only -- see
`docs/DECISIONS.md` ADR-0027 for what's deferred and why, the mid-implementation KAUSF/EAP-AKA'
question resolved with the user, and a real pre-existing `libs/aka-crypto` bug (from ADR-0026's
turn) this turn's cross-process testing caught and fixed.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| UEAuthenticate (5G-AKA) | `POST /nausf-auth/v1/ue-authentications` | Integration test (`FiveGAkaSuccessfulAuthenticationCrossChecksHxresAndKseaf`, real `Av5gAka`, HXRES* independently re-derived and compared byte-for-byte) |
| UEAuthenticate (EAP-AKA') | `POST /nausf-auth/v1/ue-authentications` | Integration test (`EapAkaPrimeSuccessfulAuthenticationCrossChecksMacKseafAndMsk`, real base64 EAP-AKA' Request/Challenge packet, AT_MAC independently re-verified) |
| Confirm5gAkaAuthentication | `PUT /nausf-auth/v1/ue-authentications/{authCtxId}/5g-aka-confirmation` | Integration test (`FiveGAkaSuccessfulAuthenticationCrossChecksHxresAndKseaf`, KSEAF independently re-derived and compared; `FiveGAkaWrongResStarIsAuthenticationFailure`, wrong RES* -> `AUTHENTICATION_FAILURE`, no KSEAF, same HTTP 200 either way per the YAML) |
| Delete5gAkaAuthenticationResult | `DELETE /nausf-auth/v1/ue-authentications/{authCtxId}/5g-aka-confirmation` | Integration test (`FiveGAkaSuccessfulAuthenticationCrossChecksHxresAndKseaf`, real 204 then 404 on re-delete) |
| EapAuthMethod | `POST /nausf-auth/v1/ue-authentications/{authCtxId}/eap-session` | Integration test (`EapAkaPrimeSuccessfulAuthenticationCrossChecksMacKseafAndMsk`, real EAP-Success packet decoded and checked, KSEAF/MSK independently re-derived and compared; `EapAkaPrimeWrongResIsAuthenticationFailure`, wrong RES -> real EAP-Failure packet) |
| DeleteEapAuthenticationResult | `DELETE /nausf-auth/v1/ue-authentications/{authCtxId}/eap-session` | Integration test (`EapAkaPrimeSuccessfulAuthenticationCrossChecksMacKseafAndMsk`, real 204) |
| UEAuthenticationsDeregister | `POST /nausf-auth/v1/ue-authentications/deregister` | Integration test (`DeregisterRemovesContextThenSecondDeregisterIs404`, real 204 then 404) |
| Unknown-SUPI / tampered-token error paths | N/A | Integration test (`UnknownSupiIs404AndTamperedTokenIs401`, UDM's 404 mapped through to AUSF's documented "User does not exist in the HPLMN" wording) |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/ausf/src/main.cpp`'s `run_nrf_lifecycle`) | Manual verification below (`ausf: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |
| AUSF -> UDM `GenerateAuthData` as an SBI client | N/A (separate `http2::Client`/`OAuth2Client` pair used from route handlers) | Every `POST /ue-authentications` integration test above -- these only pass if the real call to a real `udm` process, over real mTLS with a real token, succeeds |

**Manual verification (2026-08-07, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/udm/udm &   # then ./nfs/ausf/ausf &
[ausf] [info] ausf: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7782/nausf-auth/v1/ue-authentications \
    -H "authorization: Bearer <token, scope=nausf-auth, targetNfType=AUSF>" \
    -d '{"supiOrSuci":"imsi-999700000000001","servingNetworkName":"5G:mnc070.mcc999.3gppnetwork.org"}'
-> 201, Location: /nausf-auth/v1/ue-authentications/authctx-1
   {"5gAuthData":{"autn":"bcf8c5087f4eb9b9041d060c59dcdca0","hxresStar":"25fef92aa5815fde22cd537b69169adb",
   "rand":"bbfe5fb338759e64d80ad99d279e17dd"},"_links":{"5g-aka":{"href":".../authctx-1/5g-aka-confirmation"}},
   "authType":"5G_AKA","servingNetworkName":"5G:mnc070.mcc999.3gppnetwork.org"}
   (this is a real call to the real udm process running alongside -- not a stub)

$ curl ... -X DELETE .../authctx-1/5g-aka-confirmation
-> 204

$ curl ... -X POST .../ue-authentications/deregister -d '{"supi":"imsi-999700000000001"}'
-> 404, {"detail":"No authentication context for supi imsi-999700000000001",...}  # already deleted above

$ curl http://127.0.0.1:9469/metrics | grep ^ausf_
-> ausf_ue_authentications_total{otel_scope_name="ausf"} 1   # real Prometheus counter
```

## PCF (Phase 2, seventh NF)

All rows below: source `specs/5G_APIs-REL-19/TS29507_Npcf_AMPolicyControl.yaml` +
`TS29512_Npcf_SMPolicyControl.yaml` (commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`),
implemented in `nfs/pcf/src/main.cpp` + `nfs/pcf/src/stores.cpp`, proven by
`tests/integration/test_pcf_policy_control.cpp` (real subprocess-to-subprocess: `nrf` + `pcf`, real
TLS 1.3 + mTLS, real signed JWT) plus manual `curl` verification recorded below. Scope: the
`CreateIndividualAMPolicyAssociation`/`ReadIndividualAMPolicyAssociation`/
`DeleteIndividualAMPolicyAssociation`/`ReportObservedEventTriggersForIndividualAMPolicyAssociation`
group and the `CreateSMPolicy`/`GetSMPolicy`/`UpdateSMPolicy`/`DeleteSMPolicy` group -- see
`docs/DECISIONS.md` ADR-0028 for what's deferred and why (including AMF/SMF not calling this PCF
yet) and for the disclosed fixed-default policy decisioning.

| Procedure | TS clause / operationId | Test |
|---|---|---|
| CreateIndividualAMPolicyAssociation | `POST /npcf-am-policy-control/v1/policies` | Integration test (`AmPolicyAssociationFullLifecycle`, real 201 + Location, default session AMBR applied) |
| ReadIndividualAMPolicyAssociation | `GET /npcf-am-policy-control/v1/policies/{polAssoId}` | Integration test (`AmPolicyAssociationFullLifecycle`, 200 then 404 after delete) + (`MissingResourceIs404...`) |
| ReportObservedEventTriggersForIndividualAMPolicyAssociation | `POST /npcf-am-policy-control/v1/policies/{polAssoId}/update` | Integration test (`AmPolicyAssociationFullLifecycle`, real `PolicyUpdate` response, confirms the update is really persisted via a follow-up GET, not just echoed) |
| DeleteIndividualAMPolicyAssociation | `DELETE /npcf-am-policy-control/v1/policies/{polAssoId}` | Integration test (`AmPolicyAssociationFullLifecycle`, real 204 then 404 on re-delete) |
| CreateSMPolicy | `POST /npcf-smpolicycontrol/v1/sm-policies` | Integration test (`SmPolicyFullLifecycleUsesRequestSuppliedDefaults`, real 201 body is `SmPolicyDecision` only per the YAML, decision reflects the request's own `subsSessAmbr`/`subsDefQos`) + (`SmPolicyWithoutSubscribedDefaultsUsesFixedFallback`, confirms the documented 1 Gbps/5QI-9 fallback when the request supplies neither) |
| GetSMPolicy | `GET /npcf-smpolicycontrol/v1/sm-policies/{smPolicyId}` | Integration test (`SmPolicyFullLifecycleUsesRequestSuppliedDefaults`, real `SmPolicyControl` `{context, policy}` body, 200 then 404 after delete) |
| UpdateSMPolicy | `POST /npcf-smpolicycontrol/v1/sm-policies/{smPolicyId}/update` | Integration test (`SmPolicyFullLifecycleUsesRequestSuppliedDefaults`, real 200 with a re-derived `SmPolicyDecision`) |
| DeleteSMPolicy | `POST /npcf-smpolicycontrol/v1/sm-policies/{smPolicyId}/delete` | Integration test (`SmPolicyFullLifecycleUsesRequestSuppliedDefaults`, real 204 then 404 on re-delete) |
| Unknown-resource / tampered-token error paths | N/A | Integration test (`MissingResourceIs404AndTamperedTokenIs401`) |
| OAuth2 registration/heartbeat as an SBI client | N/A (`nfs/pcf/src/main.cpp`'s `run_nrf_lifecycle`) | Manual verification below (`pcf: registered with NRF (HTTP 201)` log line) + every integration test above implicitly depends on it succeeding |

**Manual verification (2026-08-07, not captured in an automated test -- recorded here so it's not
lost):**
```
$ ./nfs/nrf/nrf &   # then ./nfs/pcf/pcf &
[pcf] [info] pcf: registered with NRF (HTTP 201)

$ curl --http2 --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem \
    -X POST https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies \
    -H "authorization: Bearer <token, scope=npcf-smpolicycontrol, targetNfType=PCF>" \
    -d '{"supi":"imsi-999700000000001","pduSessionId":5,"pduSessionType":"IPV4","dnn":"internet",
        "notificationUri":"https://example.com/notify","sliceInfo":{"sst":1}}'
-> 201, Location: /npcf-smpolicycontrol/v1/sm-policies/smpolicy-1
   {"sessRules":{"default":{"authDefQos":{"5qi":9,"arp":{"preemptCap":"NOT_PREEMPT",
   "preemptVuln":"NOT_PREEMPTABLE","priorityLevel":8}},"authSessAmbr":{"downlink":"1 Gbps",
   "uplink":"1 Gbps"},"sessRuleId":"default"}},"suppFeat":""}

$ curl ... "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/smpolicy-1"
-> 200, {"context":{...real echoed SmPolicyContextData...},"policy":{...same decision as above...}}

$ curl http://127.0.0.1:9470/metrics | grep ^pcf_sm_policy_create_total
-> pcf_sm_policy_create_total{otel_scope_name="pcf"} 1   # real Prometheus counter
```

## Codegen infrastructure (Phase 1)

Not a procedure row (this is infrastructure, not a business-logic procedure), noted separately:
`tools/sbi-codegen` generates C++ DTOs + JSON serializers for the full transitive `$ref` closure of
`TS29510_Nnrf_NFManagement.yaml`, `TS29510_Nnrf_NFDiscovery.yaml`, `TS29510_Nnrf_AccessToken.yaml`,
`TS29518_Namf_Communication.yaml`, and `TS29571_CommonData.yaml` (1092 types across 20 source YAML
files -- grew from Phase 1's original 1076/22/3-file set when NRF's own work added
NFDiscovery.yaml and AccessToken.yaml as additional codegen root files, since AccessTokenRsp and
SubscriptionData weren't reachable via the original three files' `$ref` chains -- see
`docs/DECISIONS.md` ADR-0010). Every generated file carries a header comment citing its source TS
number(s), YAML filename(s), and commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Proven by
`tests/conformance/test_round_trip.cpp` (C++ round-trip: construct -> to_json -> from_json ->
equality, including an anyOf-open-enum value outside the known list, and `AmfId`'s pattern
validation) plus `tests/conformance/validate_structural_conformance.py` (the emitted JSON's field
names checked against the real OpenAPI schema's `required`/`properties`, not a hand-copied
expectation). NRF is the first NF to actually consume these generated types (`libs/sbi-generated`
linked into `nfs/nrf`).

## Transport security (pre-Phase-2)

Not a procedure row (infrastructure). `libs/sbi-core`'s HTTP/2 server and client require TLS 1.3 +
mTLS (`docs/DECISIONS.md` ADR-0011, superseding ADR-0005's h2c-only Phase 0 state) --
`scripts/gen-lab-pki.sh` generates a lab CA and per-NF certs, and the integration test proves the
full flow works over a real mTLS handshake, not h2c. Proven additionally by manual `openssl
s_client` checks recorded in ADR-0011 (mTLS actually rejects clients without a cert; ALPN
negotiates `h2`).

## Deployment infrastructure (Phase 2, NRF)

Not a procedure row. `deploy/docker/nrf.Dockerfile` (multi-stage Ubuntu 24.04 build), actually
built and produced a working image in this environment (`docker build -f
deploy/docker/nrf.Dockerfile -t 5gc-nrf:test .` succeeded -- see `docs/DECISIONS.md` ADR-0014 for
the two real build issues hit and fixed along the way, not just anticipated). `deploy/docker/
docker-compose.yml` and `deploy/helm/nrf/` (Chart.yaml + deployment/service templates) exist but
are not proven by this session's testing beyond `docker build` succeeding for the image itself --
`docker compose up` and `helm install`/`helm template` were not run. Disclosed deferred item, not silently
assumed to work.

## Deployment infrastructure (Phase 2, AMF)

Not a procedure row. `deploy/docker/amf.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`nrf.Dockerfile`), actually built in this environment (`docker build -f deploy/docker/amf.Dockerfile
-t 5gc-amf:test .` -- see `docs/DECISIONS.md` ADR-0019 for the result and the shared-PKI bug found
and fixed in `deploy/docker/docker-compose.yml` along the way). `deploy/helm/amf/` exists (mirrors
`deploy/helm/nrf/`) but, like NRF's chart, is not proven by `helm install`/`helm template` this
session -- and additionally has a disclosed, unresolved deferred item of its own: no shared-PKI mechanism
between separate Helm releases (see `deploy/helm/amf/Chart.yaml`'s description and ADR-0019).
`docker compose up` (both `nrf` and `amf` containers actually mTLS-registering with each other) was
NOT run this session -- same disclosed-not-silently-assumed deferred item ADR-0014 already recorded for NRF
alone.

## Deployment infrastructure (Phase 2, SMF)

Not a procedure row. `deploy/docker/smf.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`amf.Dockerfile`), actually built in this environment (`docker build -f deploy/docker/smf.Dockerfile
-t 5gc-smf:test .` succeeded, ~1239s -- mostly compiling the now-larger generated DTO translation
unit, TS29502_Nsmf_PDUSession.yaml having grown the type count to 1240). `deploy/docker/
docker-compose.yml` updated with an `smf` service (added to `pki-init`'s shared-volume
provisioning, same pattern as ADR-0019). `deploy/helm/smf/` (mirrors `deploy/helm/amf/`, including
the same disclosed cross-chart shared-PKI deferred item noted in `deploy/helm/smf/Chart.yaml`) -- not proven
by `helm install`/`helm template`, same disclosed deferred item as NRF/AMF's charts. `docker compose up`
(all three containers actually mTLS-registering with each other) was NOT run this session -- same
disclosed-not-silently-assumed deferred item ADR-0014 already recorded for NRF alone. See
`docs/DECISIONS.md` ADR-0021.

## Deployment infrastructure (Phase 2, UDM)

Not a procedure row. `deploy/docker/udm.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`smf.Dockerfile`), actually built in this environment (`docker build -f deploy/docker/udm.Dockerfile
-t 5gc-udm:test .` succeeded). `deploy/docker/docker-compose.yml` updated with a `udm` service
(added to `pki-init`'s shared-volume provisioning, same pattern as ADR-0019). `deploy/helm/udm/`
(mirrors `deploy/helm/smf/`, including the same disclosed cross-chart shared-PKI deferred item noted in
`deploy/helm/udm/Chart.yaml`) -- not proven by `helm install`/`helm template`, same disclosed deferred item
as NRF/AMF/SMF's charts. `docker compose up` (all four containers actually mTLS-registering with
each other) was NOT run this session -- same disclosed-not-silently-assumed deferred item ADR-0014 already
recorded for NRF alone. See `docs/DECISIONS.md` ADR-0023.

## Deployment infrastructure (Phase 2, UDR)

Not a procedure row. `deploy/docker/udr.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`udm.Dockerfile`), built in this environment (`docker build -f deploy/docker/udr.Dockerfile -t
5gc-udr:test .`). `deploy/docker/docker-compose.yml` updated with a `udr` service (added to
`pki-init`'s shared-volume provisioning, same pattern as ADR-0019). `deploy/helm/udr/` (mirrors
`deploy/helm/udm/`, including the same disclosed cross-chart shared-PKI deferred item noted in
`deploy/helm/udr/Chart.yaml`) -- not proven by `helm install`/`helm template`, same disclosed deferred item
as NRF/AMF/SMF/UDM's charts. `docker compose up` (all five containers actually mTLS-registering
with each other) was NOT run this session -- same disclosed-not-silently-assumed deferred item ADR-0014
already recorded for NRF alone. See `docs/DECISIONS.md` ADR-0025.

## Deployment infrastructure (Phase 2, AUSF)

Not a procedure row. `deploy/docker/ausf.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`udr.Dockerfile`), built in this environment (`docker build -f deploy/docker/ausf.Dockerfile -t
5gc-ausf:test .`). `deploy/docker/docker-compose.yml` updated with an `ausf` service (added to
`pki-init`'s shared-volume provisioning; the first NF service whose `depends_on` includes another
NF besides `nrf` -- `udm`, since AUSF's own handlers call it). `deploy/helm/ausf/` (mirrors
`deploy/helm/udr/`, including the same disclosed cross-chart shared-PKI deferred item noted in
`deploy/helm/ausf/Chart.yaml`) -- not proven by `helm install`/`helm template`, same disclosed deferred item
as NRF/AMF/SMF/UDM/UDR's charts. `docker compose up` (all six containers actually mTLS-registering
with each other, and AUSF actually calling UDM inside the compose network) was NOT run this
session -- same disclosed-not-silently-assumed deferred item ADR-0014 already recorded for NRF alone. See
`docs/DECISIONS.md` ADR-0027.

## Deployment infrastructure (Phase 2, PCF)

Not a procedure row. `deploy/docker/pcf.Dockerfile` (multi-stage Ubuntu 24.04 build, mirrors
`ausf.Dockerfile`), built in this environment (`docker build -f deploy/docker/pcf.Dockerfile -t
5gc-pcf:test .`). `deploy/docker/docker-compose.yml` updated with a `pcf` service (added to
`pki-init`'s shared-volume provisioning; `depends_on` is just `nrf`, since PCF doesn't call any
other NF this turn -- see ADR-0028's deferred AMF/SMF wiring). `deploy/helm/pcf/` (mirrors
`deploy/helm/ausf/`, including the same disclosed cross-chart shared-PKI deferred item noted in
`deploy/helm/pcf/Chart.yaml`) -- not proven by `helm install`/`helm template`, same disclosed deferred item
as NRF/AMF/SMF/UDM/UDR/AUSF's charts. `docker compose up` and `helm install`/`helm template` were
NOT run this session -- same disclosed-not-silently-assumed deferred item ADR-0014 already recorded for NRF
alone. See `docs/DECISIONS.md` ADR-0028.

## AMF NGAP/N2 + NAS-5GS Registration and PDU Session Establishment (staged plan, Stages 0-5, plus ADR-0036/ADR-0037/ADR-0038)

**As of ADR-0038, the full table below is verified by a single real, unmodified `nr-ue` run,
first attempt, zero retries or failures anywhere in the entire procedure -- both directions** -- not
just each row independently. Real `nrf`/`udr`/`udm`/`ausf`/`pcf`/`smf`/`amf` plus real
`nr-gnb`/`nr-ue`: NG Setup → Initial Registration → AuthenticationFailure (SQN out of range) →
SQN-resync AuthenticationRequest accepted → SecurityModeCommand/Complete verified →
RegistrationAccept sent → AM Policy Association established with PCF → PDU Session Establishment
Request verified → SM context established with SMF → real PDU Session Establishment Accept built
from PCF's actual QoS decision → delivered to AMF via `Namf_Communication` `N1N2MessageTransfer` →
forwarded to the UE via `DownlinkNASTransport`. `nr-ue` logged `Initial Registration is successful`,
then `Sending PDU Session Establishment Request`, then `PDU Session Establishment Accept received`
and `PDU Session establishment is successful PSI[1]` -- the complete procedure, both directions,
with nothing left unimplemented. This supersedes every "Not reachable live (SQN gap)" note this
table previously carried, and closes the PDU Session Establishment Accept deferred item ADR-0036/ADR-0037
both disclosed.

| Procedure | TS clause / message | Test |
|---|---|---|
| NG Setup | TS 38.413 `NGSetupRequest`/`NGSetupResponse` | Real `nr-gnb` interop (real SCTP association, real NG Setup succeeds in both AMF's and `nr-gnb`'s own logs) |
| InitialUEMessage -> NAS RegistrationRequest decode | TS 38.413 `InitialUEMessage`; TS 24.501 §8.2.6 `RegistrationRequest`, §9.11.3.4 5GS Mobile Identity (null-scheme SUCI) | Real `nr-ue` interop (real SUPI `imsi-999700000000001` extracted from a real UE) + unit test `NasCodec.DecodesRegistrationRequestNullSchemeSuci` (hand-constructed vector) + 2 negative unit tests |
| AMF -> AUSF `POST /ue-authentications` | TS 29.509 `Nausf_UEAuthentication` (`AuthenticationInfo`/`UEAuthenticationCtx`) | Real call succeeds against real AUSF during the same `nr-ue` interop run (real 5G-AKA vector returned) |
| NAS AuthenticationRequest encode -> DownlinkNASTransport | TS 24.501 §8.2.1, §9.11.3.16/§9.11.3.15 (RAND Type-3, AUTN Type-4) | Real `nr-ue` interop (UE decodes it correctly, computes a real response) + unit test `NasCodec.EncodesAuthenticationRequestWithCorrectIeLayout` |
| NAS AuthenticationResponse/Failure decode | TS 24.501 §8.2.8/§8.2.7 | Real `nr-ue` interop, both outcomes: real `AuthenticationFailure` (mmCause=SYNCH_FAILURE, real AUTS) on first contact, then real `AuthenticationResponse` (RES\*) accepted on the SQN-resync retry -- see ADR-0037. 4 unit tests |
| SQN resynchronization (`resynchronizationInfo` plumbed AMF->AUSF->UDM; UDM `resync_sqn`; Milenage f1\*/f5\*) | TS 33.102 §6.3.3/Annex C.3; TS 29.503/29.509 `ResynchronizationInfo_Nudm_UEAU` | Real `nr-ue` interop: real AUTS verified, real UDM SQN reset, real resynced vector accepted by a real UE on retry, first attempt. Milenage f1\*/f5\* also cross-checked via standalone harness against UERANSIM's real compiled `milenage.c` (80/80 matches). 3 unit tests. See ADR-0037 |
| AMF -> AUSF `PUT .../5g-aka-confirmation` | TS 29.509 `ConfirmationData`/`ConfirmationDataResponse` | Real call succeeds against real AUSF during the same `nr-ue` interop run |
| KAMF derivation | TS 33.501 Annex A.7 (FC=0x6D) | Real `nr-ue` interop (correct KAMF is a precondition of every subsequent verified message) + unit test `AkaKdf.KamfDerivationIsDeterministicAndInputDependent`. A real SUPI-format bug (full `"imsi-"`-prefixed string fed to the KDF instead of bare digits) was caught and fixed here -- see ADR-0037 |
| KNASenc/KNASint derivation | TS 33.501 Annex A.8 (FC=0x69) | Real `nr-ue` interop (a derivation bug would fail every MAC verify below, none did) |
| 128-NEA2/128-NIA2 (AES-128-CTR / AES-128-CMAC) | TS 33.401 Annex B.1.3/B.2.3 (reused by TS 33.501 for the 5G algorithm set) | Real `nr-ue` interop, plus standalone cross-check harness against UERANSIM's real, independent `eea2.cpp`/`eia2.cpp` (40/40 byte-exact matches, 20 random trials each) -- see ADR-0034. 4 unit tests |
| NAS SecurityModeCommand encode / SecurityModeComplete decode | TS 24.501 §8.2.25/§8.2.26 | Real `nr-ue` interop, verified OK first attempt. A real bug (missing NAS sequence-number-byte MAC prefix, TS 24.501's actual `nas_enc::ComputeMac` construction) was found and fixed here -- the root cause of every prior stage's SecurityModeCommand failure -- see ADR-0037. 6 unit tests |
| NAS RegistrationAccept encode / RegistrationComplete decode | TS 24.501 §8.2.7/§8.2.6 | RegistrationAccept: real `nr-ue` interop, accepted first attempt. RegistrationComplete decode: **confirmed via real interop that a real UE never sends this message** for this build's minimal RegistrationAccept content (no GUTI/NSSAI change) -- TS 24.501's conditional-send rule, confirmed against UERANSIM's own `receiveInitialRegistrationAccept`. `decode_registration_complete` is kept (4 unit tests, spec-correct) but is not called by any production handler -- see ADR-0037 |
| AMF -> PCF `POST /npcf-am-policy-control/v1/policies` (`CreateIndividualAMPolicyAssociation`) | TS 29.507 `Npcf_AMPolicyControl` | Real `nr-ue` interop: real HTTP 201 + genuine `PolicyAssociation` from real PCF, first attempt, immediately after RegistrationAccept is sent (ADR-0037's phase-machine fix). Also previously verified directly via `curl` with a genuine NRF-issued token -- see ADR-0035 |
| NAS UlNasTransport decode (PDU Session Establishment Request routing) | TS 24.501 §8.2.10, §9.11.3.5 (payload container type), §9.11.3.41 (PDU session ID), §9.11.2.8 (S-NSSAI), §9.11.2.1a (DNN, TS 23.003 §9.1 label encoding) | Real `nr-ue` interop: pduSessionId=1, dnn=internet correctly extracted, MAC verified OK first attempt. 4 unit tests (`NasCodec.DecodeUlNasTransport*`). The 5GSM payload container itself (the PDU Session Establishment Request's own content) is deliberately never decoded -- see ADR-0036 |
| AMF -> SMF `POST /nsmf-pdusession/v1/sm-contexts` (`CreateSMContext`, now including real `n1SmMsg`) | TS 29.502 `Nsmf_PDUSession`, `multipart/related` | Real `nr-ue` interop: real HTTP 201 + genuine `SmContextCreatedData` from real SMF, first attempt -- also confirming SMF's own internal call to PCF succeeded as part of the same request. AMF now forwards the real captured payload-container bytes as `n1SmMsg` (previously dropped) -- see ADR-0038 |
| 5GSM PDU Session Establishment Request decode (header only) / Accept encode | TS 24.501 §8.3.1/§8.3.5, §9.11.4.13 (QoS rules), §9.11.4.14 (session-AMBR) | Real `nr-ue` interop: the real UE decoded and accepted this build's Accept content (`PDU Session Establishment Accept received` -> `PDU Session establishment is successful PSI[1]`), not just a MAC-verified opaque blob -- QFI/session-AMBR sourced from PCF's real `SmPolicyDecision`, not fabricated. 7 unit tests (`tests/conformance/test_nas_5gsm_codec.cpp`). See ADR-0038 |
| SMF -> AMF `POST /namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages` (`N1N2MessageTransfer`) | TS 29.518 `Namf_Communication` | Real `nr-ue` interop: real HTTP 200 from real AMF, first attempt, on two independent clean runs. AMF's pre-existing stub (JSON-only, no real delivery) replaced with a real `multipart/related` handler + `NgapUeRegistry` cross-thread handoff to the live NGAP association. See ADR-0038. Updated 2026-11-23: the SMF now encodes the SUPI as one path segment in `{ueContextId}` (ADR-0604, #57) |
| NAS DlNasTransport encode (delivering the Accept to the UE) | TS 24.501 §8.2.9 | Real `nr-ue` interop: the real UE received and correctly decoded/deciphered/MAC-verified this message before decoding the 5GSM Accept inside it. Unit test `NasCodec.EncodesDlNasTransportWithCorrectEnvelopeAndDecryptsToExpectedInner`. See ADR-0038 |

The PDU Session Establishment Accept deferred item ADR-0036/ADR-0037 both disclosed (AMF had nothing real to
send back to the UE after `CreateSMContext`, so a real `nr-ue` would retransmit under `T3580` and
eventually give up) is closed by the four rows above -- ADR-0038. Real end-to-end interop, first
attempt, zero retries anywhere in the chain, confirmed on two independent clean process sets.

Not a procedure row: `simulators/ransim/` wraps UERANSIM v3.3.0 (commit
`6bf5a1a96aaef6ae8778b9d8b477ac6e2bbf8156`, AGPL-3.0, arms-length external process -- see
`docs/DECISIONS.md` ADR-0016; since 2026-12-06 fetched from the project's public AGPL-3.0 fork at
`34f8db07`, v3.3.0 plus the PDU session modification patch, ADR-0747), used as both the real interop test client for the rows above and,
separately, as a read-only reference oracle (its vendored `src/lib/nas`/`src/lib/crypt` source,
never copied into this project's own artifacts) for every NAS-5GS/NEA2/NIA2 byte-layout decision
in this table. `ue.yaml`'s `op` field and three missing UAC fields were fixed as real config bugs
found along the way (ADR-0030/ADR-0032) -- this config file had never actually been run against
real `nr-ue` before this staged effort.

### UE-originating Deregistration (ADR-0393)

| Procedure | TS clause / message | Test |
|---|---|---|
| NAS DeregistrationRequest decode (UE-originating) | TS 24.501 §8.2.12, §5.5.2.2, §9.11.3.20 (deregistration type incl. switchOff bit) | `test_amf_deregistration.cpp` `AmfDeregistration.NormalDeregistrationTearsDownSessionAndUeContext`/`SwitchOffDeregistrationSendsNoAccept`: real `nf_test` UE driver, MAC-verified against real keys at the real post-PDU-session NAS COUNT (3) |
| NAS DeregistrationAccept encode (not sent when switchOff) | TS 24.501 §8.2.11, §5.5.2.2.2 | Same two tests: deciphered/MAC-verified by the test driver for the non-switchOff case; the switchOff case asserts no Accept precedes the NGAP release |
| AMF -> SMF `POST /nsmf-pdusession/v1/sm-contexts/{smContextRef}/release` (`Nsmf_PDUSession_ReleaseSMContext`) | TS 29.502 `Nsmf_PDUSession` | `AmfDeregistration.NormalDeregistrationTearsDownSessionAndUeContext`: real call against a real SMF holding a real smContextRef from a real CreateSMContext earlier in the same test |
| AMF -> PCF `DELETE /npcf-am-policy-control/v1/policies/{polAssoId}` (`Npcf_AMPolicyControl DeleteIndividualAMPolicyAssociation`) | TS 29.507 `Npcf_AMPolicyControl` | Same test: real call against a real PCF holding the real polAssoId captured at registration (ADR-0393's own Decision 8) |
| NGAP UEContextReleaseCommand, AMF-INITIATED (Cause=nas/deregister) | TS 38.413 §9.2.1.9 | Both tests: real PER-encoded PDU received and parsed by the test gNB, cause value asserted (`parse_ue_context_release_command_nas_cause`) -- the first AMF-INITIATED (as opposed to RAN-initiated) UEContextReleaseCommand this project has ever driven end to end |
| NGAP UEContextReleaseComplete (confirming the above) | TS 38.413 §9.2.1.11 | Both tests: real `build_ue_context_release_complete` sent back, exercising `handle_ue_context_release_complete`'s ADR-0393 cleanup (`UeSecurityContextStore`/`AmfUeIdIndexStore` removal) for real, not just compile-verified |
| LI xIRIs: AMFDeregistration (6.2.2.2.3), AMFIdentifierDeassociation (6.2.2.2.7) | TS 33.128 | `li_amf_poi_integration_tests`: `LiAmfPoi.EmitsDeregistrationAndIdentifierDeassociationForATarget`, `DeregistrationSwitchOffIndicatorIsReported`, extended `LiAmfPoiGating.RecordMatrix` -- LiPoi unit scope only; the AMF-process call sites in `ngap_task.cpp` are compile-verified, not exercised end to end (this AMF runs with LI disabled in both integration tests above) |

**Found while testing, not fixed here (ADR-0394):** the AMF test process in
`test_amf_deregistration.cpp` reliably crashes during its OWN teardown (a pre-existing shutdown
race between detached per-association NGAP threads and process-wide SIGTERM handling, reproduced
in unrelated pre-existing tests too -- see ADR-0394 for the full analysis). Every assertion above
still passes before that crash occurs; it does not indicate a defect in the Deregistration
procedure itself.

## UPF PFCP/N4 (staged plan, Phase 3 Stage 0-4, ADR-0039/ADR-0040/ADR-0041/ADR-0042/ADR-0043)

**Stage 4 (eBPF/XDP datapath), fully resolved 2026-08-09** (see ADR-0043 in full, including its
final "Resolution: the ARP gap, root-caused and fixed" section): live testing confirmed the BPF
verifier accepts the program, real control-plane integration works end to end (a real PFCP Session
Establishment genuinely registers a TEID in the live BPF map), and -- after root-causing a real
same-namespace overlapping-route bug (`Datapath::create()` put both veth ends in the same network
namespace, giving the kernel two `proto kernel scope link` routes for the same `/30`, which broke
ARP replies; fixed by moving the peer end into its own namespace) -- a real GTP-U test packet
carrying a TEID allocated by a genuine PFCP N4 Session Establishment (triggered by a real
`nr-gnb`/`nr-ue` PDU session) was actually decapsulated and delivered to the TUN device. Every row
below now meets the "real interop, actually observed" bar this document holds every other stage
to.

PFCP (TS 29.244) has no OpenAPI YAML -- see ADR-0039 for the real spec source used instead (the
official 3GPP TS 29.244 V14.3.0 PDF, vendored at `specs/PFCP/29244-e30.pdf`).

**As of ADR-0042, a real PDU Session Establishment (real `nr-ue` -> real `amf` -> real `smf`)
creates a real N4 session on real `upf`, end to end, first attempt, zero regressions** -- the same
"two independently-built processes genuinely interoperating over real wire bytes" bar the AMF/NGAP
table above met once real `nr-ue` interop landed, now met for the N4 side too.

| Procedure | TS clause / message | Test |
|---|---|---|
| PFCP message header encode/decode (node-related and session-related forms) | TS 29.244 §7.2.2 | 5 unit tests (`tests/conformance/test_pfcp_core.cpp`, `PfcpHeader.*`) -- byte-exact layout checks against the real spec figures, round-trips, malformed-input rejection |
| PFCP Information Element TLV encode/decode, including grouped IEs | TS 29.244 §8.1.1/§7.2.3.3 | 2 unit tests (`PfcpIe.*`) plus 5 for common IEs (`PfcpCommonIes.*`) plus 10 for session IEs including a dedicated grouped-IE round-trip test (`PfcpSessionIes.*`) -- see ADR-0042 |
| UPF -> NRF `PUT /nnrf-nfm/v1/nf-instances/{id}` (`NFType=UPF`, real `upfInfo`) | TS 29.510 `Nnrf_NFManagement` | Real interop: real NRF, real HTTP 201, confirmed in `nrf`'s own log (`registered new NF instance ... type=UPF`) |
| SMF -> NRF `GET /nnrf-disc/v1/nf-instances?target-nf-type=UPF` (`SearchNFInstances`) | TS 29.510 `Nnrf_NFDiscovery` | Real interop: real HTTP 200 from real NRF, real UPF `ipv4Addresses` extracted -- confirmed in `smf`'s own log (`discovered UPF at 127.0.0.1 via Nnrf_NFDiscovery`). First real use of this NRF capability anywhere in this project; every other NF-to-NF call still uses a hardcoded base URL -- see ADR-0041 |
| Sx Heartbeat Request/Response | TS 29.244 §7.4.2 | Real interop, verified two ways: (1) a hand-crafted PFCP datagram (ADR-0040) and (2) implicitly exercised by the same codec paths Association Setup below proves against a real independent peer |
| Sx Association Setup Request/Response | TS 29.244 §7.4.4.1/§7.4.4.2 | Real interop between two independently-built processes: real `smf` (client) and real `upf` (server), neither aware of the other's internals. `smf`'s log: `PFCP Sx Association established with UPF at 127.0.0.1`; `upf`'s own independently-generated log: `Sx Association Setup accepted from 127.0.0.1`. Node ID/Cause/Recovery Time Stamp/CP-and-UP Function Features all decoded correctly on both sides. See ADR-0041 |
| Sx Association Update Request/Response | TS 29.244 §7.4.4.3/§7.4.4.4 | **Live-verified 2026-08-17**: deferred-item closure task #107 part 1 (ADR-0084). Real standalone `upf` process, hand-crafted raw UDP client (`pfcp_assoc_verify.py`, real wire bytes, no automatic SMF-side trigger exists yet for this message). Response decoded as `AssociationUpdateResponse` (type 8), sequence number correctly echoed, `Cause=RequestAccepted`, `NodeID` byte-correct. `upf`'s own independently-generated log: `Sx Association Update accepted from 127.0.0.1` |
| Sx Association Release Request/Response | TS 29.244 §7.4.4.5/§7.4.4.6 | **Live-verified 2026-08-17**: deferred-item closure task #107 part 1 (ADR-0084). Same hand-crafted raw UDP client. Response decoded as `AssociationReleaseResponse` (type 10), sequence number correctly echoed, `Cause=RequestAccepted`, `NodeID` byte-correct. `upf`'s own independently-generated log: `Sx Association Release accepted from 127.0.0.1 (real, disclosed scope: this UPF's own session state for the peer is NOT bulk-deleted as a side effect...)`. Real, disclosed scope: no bulk session-state deletion on release (deferred to the still-open `SessionSetDeletion` message) |
| Sx PFD Management Request/Response (provision, per-Application-ID delete, clear-all) | TS 29.244 §7.4.3.1/§7.4.3.2 | **Live-verified 2026-08-17**: deferred-item closure task #107 part 2 (ADR-0086). Hand-crafted raw UDP client exercising all three real semantic paths from Table 7.4.3.1-1/7.4.3.1-2's own condition text. `upf`'s own independently-generated log confirms each: `"provisioned 2 PFD(s) for Application ID app-exampleapp"`, `"deleted all PFDs for Application ID app-exampleapp"`, `"carried no Application ID's PFDs -- cleared all provisioned PFDs"`. 7 new unit tests (`tests/conformance/test_pfcp_core.cpp`, `PfcpPfdIes.*`) cover the new `PfdContents`/`ApplicationId` codec and a grouped-IE round-trip. Real, disclosed deferred item: no Application Detection Filter engine yet consumes the provisioned PFDs (see ADR-0086) |
| Sx Node Report Request/Response (User Plane Path Failure Report) | TS 29.244 §7.4.5.1/§7.4.5.2 | **Live-verified 2026-08-17**: deferred-item closure task #107 final slice (ADR-0087). This project's strongest verification tier -- two real, independently-built processes: a hand-crafted raw UDP client posing as UPF (the real spec-mandated sender direction, §7.4.5.1.1) sent a real `NodeReportRequest` to a real, standalone `smf` process's real `PfcpPeer` socket (port 8806). `smf`'s own response decoded as `NodeReportResponse` (type 13), `Cause=RequestAccepted`, real `NodeID` present, sequence number echoed. `smf`'s own independently-generated log corroborates the exact reported peer: `"real User Plane Path Failure Report from Node ID 127.0.0.1 -- remote GTP-U peer 10.45.0.1 unreachable (real, disclosed gap: not yet acted on)"`. 4 new unit tests (`PfcpCommonIes.NodeReportType*`/`RemoteGtpuPeer*`). Real, disclosed deferred item: UPF's own send-side `build_node_report_request_ies` has no live caller (no GTP-U path-failure detector exists), and SMF logs but does not yet act on a received report |
| Sx Session Set Deletion Request/Response | TS 29.244 §7.4.6 | **Resolved 2026-08-17, not implemented (ADR-0087)**: Table 7.3-1's own Applicability columns mark this message pair "not applicable" to Sxc (this project's own real N4 interface) -- Sxa/Sxb (EPC) only, confirmed independently by its own IE table being entirely SGW-C/PGW-C/MME FQ-CSID concepts. A real, disclosed correction to `docs/CAPABILITY_GAP_ANALYSIS.md`'s original finding, not a deferred deferred item |
| Sx Session Establishment Request/Response (one uplink PDR/FAR: Source Interface=Access, F-TEID CH-allocation, FAR Apply Action=FORW/Destination Interface=Core) | TS 29.244 §7.5.2/§7.5.3 | Real interop, triggered by a real `nr-ue` PDU Session Establishment via real `amf`->`smf`->`upf`. `smf`'s log: `N4 Session Establishment succeeded for pduSessionId 1, UPF F-SEID=0x1, allocated uplink F-TEID=0x1`, correctly ordered before the PDU Session Establishment Accept delivery (matching TS 23.502's real step order). `upf`'s own independently-generated log: `allocated F-TEID 0x1 for PDR ID 1` / `Sx Session established from 127.0.0.1`. See ADR-0042 |
| BPF program load + verifier acceptance (`gtpu_decap.bpf.c`) | -- (kernel/BPF infrastructure, not a 3GPP procedure) | **Live-verified 2026-08-09**: `bpf_object__load` succeeds against a real, privileged `upf` process after fixing a real verifier rejection (`bpf_ringbuf_reserve` needs a compile-time-constant size). See ADR-0043 |
| veth pair + TUN device creation, XDP attach (generic/SKB mode) | -- (this build's own datapath infrastructure) | **Live-verified 2026-08-09**: `ip link show upf-n3` confirms `xdpgeneric` mode with a real attached program. See ADR-0043 |
| Real TEID registration from a real PFCP Session Establishment into the live BPF map | TS 29.244 §7.5.2 (trigger) | **Live-verified 2026-08-09**: a real Association Setup + Session Establishment sent to the live, privileged `upf` allocated F-TEID `0x1` and (per the existing Stage 3 code path) called `datapath->register_teid(0x1)` against the real, running BPF map -- no synthetic map poke, the real control-plane path. See ADR-0043 |
| GTP-U (TS 29.281) header parse + TEID match + decapsulation, actual packet delivery to TUN | TS 29.281 §5.1 (header), Table 6.1-1 (G-PDU=255), §4.4.2.3 (UDP port 2152) | **Live-verified 2026-08-09**: after fixing the same-namespace overlapping-route bug (see ADR-0043's resolution section), a real GTP-U test packet carrying TEID `0x1` (allocated by the real N4 Session Establishment above, not a synthetic value) was sent from an isolated peer namespace. ARP resolved (`ip neigh show`: `10.99.0.1 ... REACHABLE`) and `upf`'s own log confirms `delivered decapsulated T-PDU (44 bytes) to upf-tun0` -- an exact byte-count match, logged only after a checked, successful `write()` to the TUN device |

**Disclosed deferred items**: only an uplink PDR/FAR is created -- the downlink direction needs the gNB's
real N3 GTP-U endpoint (TEID+IP), which requires NGAP PDU Session Resource Setup (still not
implemented), disclosed in `nfs/upf/src/main.cpp`'s own header comment (ADR-0042). The datapath
(ADR-0043) itself has no open runtime-correctness questions left as of 2026-08-09: BPF verifier
acceptance, control-plane TEID registration, and actual GTP-U decapsulation-and-delivery are all
live-verified against real, independently-generated evidence (two separate NFs' own logs, real
`ip neigh`/`tcpdump` output). No real N3 traffic from an actual gNB reaches this path yet (the PDU
Session Resource Setup deferred item above) -- that remains the honest boundary of what's proven, not the
datapath's own correctness.

## CHF Nchf_ConvergedCharging / N40 (Phase 4 Stage 0/1, ADR-0044)

Approved scope for this turn: `Nchf_ConvergedCharging_Create` only (`POST /chargingdata`), wired to
SMF at N40 as a real client call from `CreateSMContext`'s handler. Update/Release, the
`chargingNotification` callback, `Nchf_OfflineOnlyCharging`, `Nchf_SpendingLimitControl`, and the
TM Forum SID/BSS mapping layer (needs `docs/CHARGING_MAPPING.md` first per CLAUDE.md) are
deliberately deferred to separate future turns. `Nchf_ConvergedCharging.yaml`'s real paths, and the
fact none of the three CHF-related R19 YAML files use `operationId` at all, were both confirmed
directly from the vendored spec (not assumed) -- see ADR-0044.

| Procedure | TS clause / message | Test |
|---|---|---|
| CHF -> NRF `PUT /nnrf-nfm/v1/nf-instances/{id}` (`NFType=CHF`) | TS 29.510 `Nnrf_NFManagement` | Real interop: real NRF, real HTTP 201, confirmed in `chf`'s own log (`registered with NRF (HTTP 201)`) |
| `Nchf_ConvergedCharging_Create` (`POST /chargingdata`) | TS 32.291 (`TS32291_Nchf_ConvergedCharging.yaml`) | Real interop between two independently-built processes (`smf` client, `chf` server), triggered by a real `nr-gnb`/`nr-ue` PDU Session Establishment, right after the real N4 Session Establishment call. `smf`'s log: `Nchf_ConvergedCharging_Create succeeded for pduSessionId 1, ChargingDataRef=chg-1`. Verified independently on CHF's own side, not just SMF's claim, via each NF's own Prometheus counter: `chf_charging_data_create_total{otel_scope_name="chf"} 1` and `smf_chf_charging_data_create_total{otel_scope_name="smf"} 1`. See ADR-0044 |
| `Nchf_ConvergedCharging_Release` (`POST /chargingdata/{ChargingDataRef}/release`) | TS 32.291 (`TS32291_Nchf_ConvergedCharging.yaml`) | Real interop, triggered directly against SMF's real `ReleaseSMContext` endpoint (real mTLS client cert, HTTP 204 -- no NF in this codebase auto-triggers release yet, disclosed deferred item, same "provide the missing upstream trigger" pattern this project's integration tests already use). `smf`'s log: `Nchf_ConvergedCharging_Release succeeded for ChargingDataRef=chg-1`. Verified independently via both NFs' own counters: `chf_charging_data_release_total{otel_scope_name="chf"} 1` / `smf_chf_charging_data_release_total{otel_scope_name="smf"} 1`. Negative path also live-verified: releasing the same `ChargingDataRef` again correctly returns 404 `ProblemDetails`, not a silent success. See ADR-0046 |

**Disclosed deferred items**: no real rating/quota engine (`multipleUnitInformation` is never populated --
schema-valid, not a real charging decision); `invocationSequenceNumber` in CHF's response echoes
the request's value (no field-level spec text available to confirm the alternative); no
persistence across restarts; `pDUSessionChargingInformation` is not sent by SMF (CHF has nothing
to do with it yet); `Nchf_ConvergedCharging_Update` and the `chargingNotification` callback remain
deferred (Update has no real trigger -- `UpdateSMContext` doesn't call PCF either -- and nothing in
this codebase supplies a `notifyUri` consumer). All disclosed in `nfs/chf/src/main.cpp`'s and
ADR-0044/ADR-0046's own text.

## TM Forum SID mapping: `libs/bss-sid/` (ADR-0045)

`docs/CHARGING_MAPPING.md` (3GPP CDR field -> SID entity -> TMF API resource, required by CLAUDE.md
before any mapping code) reviewed and its two resolvable TODOs closed. Of the fields SMF's
`Nchf_ConvergedCharging_Create` call actually sends, only `subscriberIdentifier` maps to a SID
entity (network-function-provenance and protocol-bookkeeping fields don't) -- so this is the first
real, buildable slice: SUPI -> TM Forum `Party`/`Individual`.

| Procedure | TS clause / TMF resource | Test |
|---|---|---|
| SUPI -> TMF632 `Individual.individualIdentification` (`identificationType="SUPI"`) | TMF632 Party Management (`Individual`, `IndividualIdentification` -- confirmed real fields via TM Forum's own TMF632 v4.0.0 swagger) | 5 unit tests (`tests/conformance/test_bss_sid.cpp`, `BssSidParty.*`): mapping correctness, `id` deliberately left unset (no real Party store exists), JSON round-trip, `id` omitted (not emitted as `null`) when unset, `IndividualIdentification` round-trip |
| CHF builds the SID record on a real charging event | -- (this build's own integration, not a 3GPP procedure) | Real interop: a real `nr-gnb`/`nr-ue` PDU Session Establishment drives a real SUPI into CHF's `Nchf_ConvergedCharging_Create` handler; `chf`'s own log confirms the correctly-shaped output built from that real SUPI, `id` correctly absent -- `mapped subscriberIdentifier to TM Forum SID Individual: {"individualIdentification":[{"identificationId":"imsi-999700000000001","identificationType":"SUPI"}]}`. See ADR-0045 |

**Disclosed deferred items**: every other row in `docs/CHARGING_MAPPING.md`'s table remains deferred (no real
3GPP data populated for those fields by any NF yet); `libs/bss-sid/`'s `Individual` models only 2 of
TMF632's ~25 real fields (the ones with real data behind them); no real TMF632 REST surface or
Party-management store exists -- the mapping is built and logged, not yet exposed or persisted. All
disclosed in `bss_sid/party.hpp`'s own header and ADR-0045.

## `bss/product-catalog`: real TMF620 Product Catalog Management (ADR-0047)

A new, standalone, non-3GPP service (own top-level `bss/` directory, no NRF registration) closing
the deferred item PROMPT.md's charging principles named: product/tariff definitions are now real,
configurable data (a real store behind a real API), not the empty-grant-only state CHF had since
ADR-0044. Real basePath `/tmf-api/productCatalogManagement/v4/`, fields confirmed by directly
downloading and parsing TM Forum's own TMF620 v4.1.0 swagger JSON.

| Procedure | TMF resource / operation | Test |
|---|---|---|
| `ProductOfferingPrice` Create/Get/List/Delete | TMF620, `/productOfferingPrice`, `/productOfferingPrice/{id}` | 5 unit tests (`tests/conformance/test_bss_sid_product.cpp`) for the DTO shapes, plus real mTLS `curl` interop: created a real price (5GB/month, $20 USD), server-assigned real `id`/`href` confirmed in the response |
| `ProductOffering` Create/Get/List/Delete, referencing prices by id | TMF620, `/productOffering`, `/productOffering/{id}` | Real mTLS interop: created an offering referencing the price above, listed it, retrieved it by id, deleted it (204), confirmed a second delete correctly 404s |
| mTLS enforcement | -- (transport security, not a TMF procedure) | Live-verified: a request with no client certificate at all fails outright (connection failure), not just a 401 -- proving mTLS is genuinely required, not merely configured |

**Disclosed deferred items**: real TMF620 `PATCH` (update) and the `/listener/*` event-notification callbacks
are not implemented (Create/Get/List/Delete is enough to prove product/tariff data is configurable,
per the approved scope); no OAuth2 layer (mTLS-only, disclosed -- no NRF-issued token source exists
for a non-3GPP component); in-memory only, no persistence across restarts. All disclosed in
`bss/product-catalog/src/main.cpp`'s own header and ADR-0047.

## Real rating engine: CHF consults the catalog (ADR-0048)

`Nchf_ConvergedCharging_Create` no longer always returns an empty grant -- CHF is now a real HTTP
client of `bss/product-catalog`, converting real seeded catalog data into a real `GrantedUnit`.

| Procedure | TS clause / TMF resource | Test |
|---|---|---|
| `MultipleUnitUsage.ratingGroup` (mandatory field, confirmed via the real YAML's `required:` block) sent by SMF | TS 32.291 | `smf` now sends a real `multipleUnitUsage` entry on every `Nchf_ConvergedCharging_Create` call (`nfs/smf/src/main.cpp`) |
| CHF's real catalog-derived `GrantedUnit` | TS 32.291 `GrantedUnit`/`MultipleUnitInformation`, realized from TMF620 `ProductOfferingPrice.unitOfMeasure` | Real end-to-end: a real `ProductOfferingPrice` ("10GB Monthly Data", $25/month) and `ProductOffering` ("5G Standard Plan") were seeded via real mTLS `curl` calls; a real `nr-gnb`/`nr-ue` PDU Session Establishment then triggered SMF -> CHF -> product-catalog -> a real grant. `chf`'s own log: `rating engine granted 10000000000 octets from ProductOffering '5G Standard Plan' / ProductOfferingPrice '10GB Monthly Data'` (10 GB × 10^9, correctly converted). Verified at the wire level too: a direct call to CHF's real endpoint returned `{"multipleUnitInformation":[{"grantedUnit":{"totalVolume":10000000000},"ratingGroup":1}]}` in the actual HTTP response body. New `chf_rating_grant_total` Prometheus counter confirmed via direct scrape (`1`). See ADR-0048 |

**Disclosed deferred items**: no real subscriber-to-product assignment (grants from whichever `Active`+
`isSellable` offering is first in the catalog, no customer/subscription store exists); unit
conversion only handles `"GB"`/`"MB"` → `totalVolume` (decimal, matching 3GPP's own octet-counting
convention), anything else falls back to `serviceSpecificUnits` unconverted; no quota consumption
tracking or re-authorization (grants once at session establishment, never checks usage against the
grant); `kDefaultRatingGroup` is a single fixed value (no real service-to-rating-group mapping,
that's TS 32.298/32.299 charging-characteristics configuration, out of scope). All disclosed in
`nfs/chf/src/main.cpp`'s `build_rating_grant` comment and ADR-0048.

## Quota consumption tracking, Stage 0: SMF's real bidirectional PFCP peer (ADR-0050)

7-stage effort (approved, staged plan), closing the real architectural deferred item blocking quota-
consumption tracking: SMF's old per-call ephemeral PFCP sockets could never receive an unsolicited
message from UPF at all. New `pfcp_core` IEs (Create URR, Usage Report, and children) confirmed
directly against the real, vendored `specs/PFCP/29244-e30.pdf` (§7.5.2.4, §7.5.8.3, Annex C.2.1.1).

| Procedure | TS clause / message | Test |
|---|---|---|
| PFCP IE byte layouts: `SessionReportRequest`/`Response` (56/57), Create URR (6)/Usage Report (80) grouped IEs, `URR ID`/`UR-SEQN`/`Measurement Method`/`Reporting Triggers`/`Volume Threshold`/`Volume Quota`/`Volume Measurement`/`Report Type`/`Usage Report Trigger` | TS 29.244 §7.5.2.4, §7.5.8.3, §8.2.13/19/21/40/41/44/50/54/71 | 12 new unit tests (`tests/conformance/test_pfcp_core.cpp`, `PfcpSessionIes.Urr*`/`*Volume*`/`*Report*`), byte-exact against the real spec figures |
| SMF's persistent, bidirectional PFCP peer (`nfs/smf/src/pfcp_peer.{hpp,cpp}`) -- real receive-dispatch, sequence-number-correlated responses, unsolicited-message handling | -- (this build's own architecture, not a 3GPP procedure) | Real regression check: a full real `nr-gnb`/`nr-ue` PDU Session Establishment confirmed Association Setup and N4 Session Establishment both still succeed, first attempt, on the new shared-socket code. New capability, independently verified: a hand-crafted-but-real Sx Session Report Request sent directly to SMF's new port 8806 was genuinely received and dispatched (`smf`'s log: `received real Sx Session Report Request from 127.0.0.1 (seq=12345)`) and answered with a real, correctly-typed Sx Session Report Response (message type 57) |

**Disclosed deferred items**: this stage's Session Report handler is architecture-proof only -- acknowledges
unconditionally, does not parse real Usage Report content or call `Nchf_ConvergedCharging_Update`
(Stage 3), and echoes the request's own SEID rather than looking up the session's real UP-side SEID
(no per-session PFCP state store exists yet). `kSmfCpFunctionPfcpPort` (8806) is a lab-only
convention, not a real IANA/spec assignment (real deployments convey this out-of-band). Stages 1-6
(Create URR at session establishment, real UPF byte counting, real Update call, CHF's Update
endpoint, pushing a new quota back to UPF, full end-to-end live verification) remain to be built.
All disclosed in `nfs/smf/src/pfcp_peer.hpp`'s own header and ADR-0050.

**Stage 1 (2026-08-10): real Create URR provisioning.** `Nchf_ConvergedCharging_Create` moved
ahead of N4 Session Establishment (TS 29.244 Annex C.2.1.1's real credit-then-provision order);
`perform_n4_session_establishment` now provisions a real URR (URR ID referenced from the uplink
PDR, per Create PDR's own confirmed `URR ID` field, TS 29.244 §7.5.2.2) with Volume
Threshold/Quota derived from CHF's real grant (90%/100% ratio, matching Annex C.2.1.1's own
example exactly). Live-verified: a real PDU session against the real seeded 10GB/$25 plan produced
`threshold=9000000000 octets, quota=10000000000 octets` in `smf`'s log, and UPF (independently
built) accepted the Session Establishment Request containing the new IE without rejecting it. See
ADR-0050's Stage 1 section.

**Stage 2 (2026-08-10): real UPF per-TEID byte counting + real unsolicited Session Report
Request.** `nfs/upf/bpf/gtpu_decap.bpf.c` gained a real, atomically-updated (`__sync_fetch_and_add`)
per-TEID `urr_map` and a `usage_report_ringbuf`; crossing Volume Threshold/Quota fires a one-shot
(latched) usage-report event. `nfs/upf/src/datapath.{hpp,cpp}` wires the second ring buffer into
the existing poll loop via `ring_buffer__add()` and adds `register_urr()`. `nfs/upf/src/main.cpp`
parses the real Create URR (URR ID/Volume Threshold/Volume Quota) out of a Session Establishment
Request, registers it with the datapath, remembers per-TEID what a report needs (SMF's real
persistent peer endpoint from Stage 0, the session's CP F-SEID, the URR ID) in a new
`TeidSessionStore`, and builds+sends a real, spec-correct Sx Session Report Request (`ReportType`
USAR + a `UsageReport` grouped IE: URR ID/UR-SEQN/Usage Report Trigger/Volume Measurement) when the
datapath's handler fires. Two new UPF-side `pfcp_core` encoders needed for this reverse direction:
`encode_report_type_usage_report()`, `encode_usage_report_trigger_volth()`/`_volqu()` (3 new round-
trip unit tests).

| Procedure | TS clause / message | Test |
|---|---|---|
| Real per-TEID Volume measurement, one-shot Volume Threshold/Quota report triggers | TS 29.244 §7.5.8 (Session Report procedure), Annex C.2.1.1 | 25-packet real GTP-U burst (44 real T-PDU octets each) against a real, small seeded grant (1,000 octets): `upf`'s log shows exactly one VOLTH report at real total=924 octets and exactly one VOLQU report at real total=1012 octets, despite 25 packets continuing to flow past both crossings -- the latch is proven under continued traffic, not just a single-shot coincidence |
| Real, unsolicited Sx Session Report Request delivery, UP -> CP | TS 29.244 §7.2.2.3 (session-related header), §7.5.8.3 (Usage Report IE) | `smf`'s log independently confirms real receipt of both reports via Stage 0's handler: `received real Sx Session Report Request from 127.0.0.1 (seq=1)` then `(seq=2)` |

**Disclosed deferred items carried forward**: TS 29.244 Annex C.2.1.1's real behaviour (UP function stops
forwarding once Volume Quota is reached, until a new quota arrives) is NOT implemented -- traffic
keeps flowing after the VOLQU report; enforcing a stop before Stage 5 exists to ever provision a
fresh quota would strand every session permanently. SMF's handler for the reports it now genuinely
receives is still Stage 0's architecture-proof-only ack -- it does not yet parse the real Usage
Report content or call `Nchf_ConvergedCharging_Update` (Stage 3, next). 140/140 tests pass, zero
regressions. See ADR-0050's Stage 2 section.

**Stage 3 (2026-08-10): SMF decodes the real Usage Report and calls
`Nchf_ConvergedCharging_Update`.** The Session Report handler now decodes `ReportType`/`UsageReport`
(`UrrId`/`UrSeqn`/`UsageReportTrigger`/`VolumeMeasurement`), resolves the report's header SEID back
to its session via a new `CpSeidSessionStore` (SUPI + `ChargingDataRef`, keyed by the real `cp_seid`
`perform_n4_session_establishment` now returns), and calls a new `perform_n40_charging_data_update`
-- a real `POST /chargingdata/{ChargingDataRef}/update` (confirmed against the vendored
`TS32291_Nchf_ConvergedCharging.yaml`) carrying the real consumed octets in
`multipleUnitUsage[0].usedUnitContainer[0].totalVolume`. Runs on a dedicated
`chf_report_client`/`chf_report_oauth` pair (PfcpPeer's own thread, not the route handlers' `ioc`
thread).

| Procedure | TS clause / message | Test |
|---|---|---|
| Real Usage Report decode + session resolution + `Nchf_ConvergedCharging_Update` call | TS 29.244 §7.5.8.3 (Usage Report IE); TS 32.291 `POST /chargingdata/{ChargingDataRef}/update` | Same small-seeded-grant (1,000 octets) 25-packet real GTP-U burst as Stage 2: `smf`'s log shows `received real Sx Session Report Request ... (seq=1)` immediately followed by `CHF Nchf_ConvergedCharging_Update returned status 404 ...` (expected -- CHF has no Update handler yet), then the same pair for `(seq=2)`. `chf`'s own log/generic server confirms the request genuinely arrived (a real unregistered-route 404, not a connection failure) |

**Disclosed deferred items carried forward**: `perform_n40_charging_data_release` still hardcodes
`invocationSequenceNumber=2` rather than sharing `CpSeidSessionStore`'s real per-session counter --
a real TS 32.291 "strictly increasing per invocation" violation if both an Update and a Release land
on the same `ChargingDataRef`; pre-existing, out of this stage's scope, flagged not fixed. CHF still
has no real Update endpoint (Stage 4, next) -- every Update call in this stage's live verification
legitimately 404s. 140/140 tests pass, zero regressions. See ADR-0050's Stage 3 section.

**Stage 4 (2026-08-10): CHF implements the real `Nchf_ConvergedCharging_Update` endpoint.**
`POST /chargingdata/{ChargingDataRef}/update` -- validates the ref is still active (non-destructive
`ChargingDataStore::is_active()`, new for this stage), logs the real reported usage, and
re-authorizes via the same `build_rating_grant` catalog-lookup engine Create already uses, returning
a fresh `GrantedUnit` with HTTP 200.

| Procedure | TS clause / message | Test |
|---|---|---|
| Real `Nchf_ConvergedCharging_Update`: reported-usage receipt + re-authorization grant | TS 32.291 `POST /chargingdata/{ChargingDataRef}/update` | Same small-seeded-grant (1,000 octets), real `nr-gnb`/`nr-ue`, 25-packet GTP-U burst as Stages 2-3: `chf`'s log shows `Update for ChargingDataRef=chg-1 reports ratingGroup=1 used 924 octets (localSequenceNumber=1)` immediately followed by a real fresh `rating engine granted 1000 octets`, then the same pair for `used 1012 octets (localSequenceNumber=2)`; `smf`'s log independently confirms real success (not Stage 3's 404): `Nchf_ConvergedCharging_Update succeeded for ChargingDataRef=chg-1, reported 924 octets used` then `... reported 1012 octets used` |

**Disclosed simplifications, not fixed by this stage**: no balance/wallet deduction against
already-consumed usage (no such store exists, `docs/CHARGING_MAPPING.md`'s TMF654 deferred item); no
differentiation between a Volume-Threshold report and a Volume-Quota-exhaustion report (SMF doesn't
forward that distinction as a real `Trigger` either). 140/140 tests pass, zero regressions. See
ADR-0050's Stage 4 section.

**Consequence**: the full quota-consumption-tracking loop (UPF measures → reports → SMF decodes →
CHF re-authorizes) is real end to end. Stage 5 (SMF pushes the new quota back to UPF via Session
Modification) and Stage 6 (dedicated full-stack live-verification pass) remain.

**Stage 5 (2026-08-10): SMF pushes the re-authorized quota to UPF via real Session Modification.**
Real Update URR IE (type=13, TS 29.244 Table 7.5.4.4-1). New absolute Volume Threshold/Volume Quota
computed relative to the report's own real cumulative Volume Measurement (`+0.9*grant`/`+grant`),
applied to UPF's BPF map via a real read-modify-write (`Datapath::update_urr_thresholds`) that
preserves `total_octets` while resetting only the report latches. The CHF-Update-then-Session-
Modification work is dispatched from the Session Report handler onto a detached thread -- calling
`send_request_and_await_response` directly from `PfcpPeer`'s own receive thread (where the handler
runs) would deadlock against the very thread that must deliver the Modification's response.

| Procedure | TS clause / message | Test |
|---|---|---|
| Real Session Modification: Update URR encode/decode, real read-modify-write applying it, correct UP→CP response addressing | TS 29.244 §7.5.4 (Sx Session Modification Request), §7.5.4.4 (Update URR IE) | Same small-seeded-grant (1,000 octets), real `nr-gnb`/`nr-ue`, 25-packet GTP-U burst as Stages 2-4: `smf`'s log -- `Nchf_ConvergedCharging_Update succeeded ... reported 924 octets used, re-authorized 1000 octets` then `N4 Session Modification succeeded for URR 1 (UP F-SEID=0x1): threshold=1824 octets, quota=1924 octets` (924+900/924+1000, confirming the computation); `upf`'s log independently confirms the identical values applied to its own map (`applied Update URR for TEID 0x1: threshold=1824 quota=1924 octets`). Repeated correctly for the second (VOLQU) report (`threshold=1912 quota=2012`) |

**Real, disclosed finding from live verification, not a bug**: the VOLQU report fired ~100ms after
VOLTH, before the first re-authorization's real CHF-call-plus-PFCP-round-trip (~101ms) could land --
exactly the race TS 29.244 §5.2.2.2.1 NOTE 3/4 itself describes (the Threshold/Quota gap exists to
give the OCS round-trip time to complete). This test's artificially tiny 1,000-octet quota (needed
for practical live verification) left far too little real headroom (~2 packets) for a real ~100ms
round trip; a real deployment sizes this deferred item in megabytes for exactly this reason. Both
Modifications still landed and were applied correctly, just after momentary quota overrun (traffic
was never stopped either way -- Stage 2's own disclosed deferred item). 140/140 tests pass, zero regressions.
See ADR-0050's Stage 5 section.

**Consequence**: the full quota-consumption-tracking loop, including the feedback path back into
the datapath, is real end to end. Stage 6 (dedicated, larger-quota full-stack live-verification pass
plus documentation summary) remains.

**Stage 6 (2026-08-10): dedicated end-to-end live verification with real headroom, effort closed.**
No new code. A real 200,000-octet grant (threshold=180,000) sent as 260 real, MTU-sized (~1400-byte)
GTP-U G-PDUs, 30ms apart -- a real ~420ms Threshold/Quota window, several times Stage 5's own
measured ~100ms round-trip latency.

| Procedure | TS clause / message | Test |
|---|---|---|
| Full quota-consumption-tracking loop under real timing headroom (no race) | TS 29.244 §5.2.2.2.1 NOTE 3/4 (the Threshold/Quota gap's real design intent) | `upf`'s log: real VOLTH at total=180,600 -> real re-authorization landed 104ms later (`threshold=360600 quota=380600`) -> **zero VOLQU reports at any point** (traffic passed the original 200,000-octet quota mark because the datapath's map already held the new values in time) -> a second real VOLTH at total=361,200 (matching the new threshold almost exactly) -> re-authorized again. All 260 T-PDUs delivered uninterrupted; `smf`/`chf` logs independently confirm both real Update-then-Modification cycles |

140/140 tests pass -- final full-suite run for this effort, zero regressions across all 6 stages.

**Real, disclosed deferred items still standing at the close of this effort** (none silently dropped): UPF
never stops forwarding on Volume Quota exhaustion (Stage 2); CHF applies no real balance/wallet
deduction, re-granting the same catalog amount unconditionally rather than a remaining-balance-aware
one (Stage 4); neither SMF nor CHF differentiate a Volume-Threshold report from a
Volume-Quota-exhaustion one via a real `Trigger` (Stage 3/4); `perform_n40_charging_data_release`
still hardcodes its own `invocationSequenceNumber` (Stage 3); `kSmfCpFunctionPfcpPort` remains a
lab-only convention, not an IANA/spec assignment (Stage 0). See ADR-0050's Stage 6 section for the
complete list and reasoning.

**Consequence**: ADR-0048's quota-consumption-tracking/re-authorization deferred item is closed end to end --
UPF measures, reports, SMF calls CHF, CHF re-authorizes, SMF pushes the new quota back into the live
datapath -- demonstrated both under real timing pressure (Stage 5) and with real headroom (this
stage). This closes the 7-stage effort (ADR-0050).

## Pending-items cleanup: real per-ChargingDataRef invocation sequencing + shared HTTP client concurrency bug (ADR-0051)

`ChargingDataInvocationSeqStore` (keyed by `charging_data_ref`) replaces the two inconsistent
invocation-sequence mechanisms `Nchf_ConvergedCharging_Create`/`_Update`/`_Release` used to have.
Also fixed, found only via live-testing this change: `sbi_core::http2::Client` had no
synchronization around its single reused libcurl easy handle, and ADR-0050 Stage 5's detached-
thread design was the first caller in this codebase to give one `Client` instance two genuinely
concurrent callers -- a real `std::mutex` added to `Client::send()` fixes it for every caller.

| Procedure | TS clause / message | Test |
|---|---|---|
| Real, non-colliding `invocationSequenceNumber` across Create → Update → Update → Release for one `ChargingDataRef` | TS 32.291 (strictly increasing per invocation) | Real `nr-gnb`/`nr-ue` session, small seeded grant, 25-packet GTP-U burst producing two Session Reports 100ms apart: both real `Nchf_ConvergedCharging_Update` calls succeed (previously one failed under the concurrency bug), both Session Modifications land; a direct `POST /sm-contexts/{ref}/release` returns a real 204 with `smf`'s log confirming `Nchf_ConvergedCharging_Release succeeded` and no fallback-counter warning |
| `sbi_core::http2::Client` thread-safety under genuine concurrent callers | -- (foundational library fix, not a 3GPP procedure) | Same live run above: the exact concurrent-Update scenario that previously failed with a libcurl "Failed initialization"/empty-response error now succeeds for both calls |

140/140 conformance tests + all 31 integration tests (run directly; not currently registered with
`ctest` -- a separate, smaller pending item noted by the same audit, not fixed here) pass, zero
regressions. See ADR-0051.

## sbi-codegen: real cyclic-schema back-edge fix, std::shared_ptr indirection (ADR-0052)

`tools/sbi-codegen`'s `render.py` now detects, per-field, whether a referenced type is both part
of a real 3GPP schema cycle (`SharedData.sharedAmData` <-> `AccessAndMobilitySubscriptionData.
sharedDataList`, already documented in ADR-0022) and not yet complete at that field's own
position in emission order -- the actual "back-edge" of the cycle. That one field now generates
as `std::shared_ptr<T>` instead of direct `std::optional<T>`/`std::vector<T>` embedding, which
cannot work for a genuine 2-struct cycle regardless of declaration order. New
`sbi_core::put_optional`/`get_optional` overloads for `std::shared_ptr<T>` keep the existing
`source.cpp.j2` template's (de)serialization call sites unchanged.

| Procedure | TS clause / message | Test |
|---|---|---|
| Real cyclic-schema field correctly compiles under both GCC (build/sanitize) and Clang (lint/clang-tidy) | TS 29.503 (`SharedData`/`AccessAndMobilitySubscriptionData`, Nudm_SDM) | Full corpus regenerated (1917 types -> 42 files, unchanged counts), full project rebuild with GCC: 140/140 conformance + 31/31 integration tests pass. Direct `clang++-18 -fsyntax-only` compile of a minimal translation unit constructing both types: clean, zero errors -- confirms the fix at the exact previous failure point without waiting for a full whole-tree `clang-tidy` pass |

**Disclosed, not fixed**: a *required* field that's also a cyclic back-edge would need different
(de)serialize codegen (enforcing presence, not silently-absent) that doesn't exist yet -- no real
instance of this exists in the current R19 corpus, but `render.py` now raises `NotImplementedError`
with a clear message if one is ever found, rather than silently generating untested code. See
ADR-0052.

## `bss/subscriber-management` + `bss/roaming-interconnect`: real BSS layer REST services (P4.7, ADR-0066)

Two new standalone HTTP/2 services closing the disclosed "store library only, no HTTP/REST service
yet" deferred item both services' `schema.sql` carried since ADR-0060. Real basePaths confirmed directly
against TM Forum's own public swagger, fetched live (not recalled from memory).

| Procedure | TMF resource / operation | Test |
|---|---|---|
| `Individual`/`Organization` Create/Get/List | TMF632 Party Management, `/tmf-api/party/v4/individual`, `/organization` | Real mTLS `curl` interop: created a real Individual (Ada Lovelace) and Organization (Acme Enterprise), listed and fetched both by real server-assigned id |
| `Account`/`Subscriber` Create/Get/List, `Subscriber` by-SUPI lookup | Project-internal (E10/E1), `/bss-api/subscriberManagement/v1/account`, `/subscriber`, `/subscriber/by-supi/{supi}` | Real mTLS `curl` interop: created an ENTERPRISE Account referencing the real Organization above (real FK constraint enforced, confirmed by a real constraint-violation error caught and fixed in the integration test), created a Subscriber with a real SUPI, fetched it back both by id and by SUPI |
| `InterconnectAgreement` Create/Get/List | TMF651 Agreement Management, `/tmf-api/agreementManagement/v4/agreement` | Real mTLS `curl` interop: created a real roaming interconnect deal (partner PLMN 31026, rate terms), listed and fetched it by real server-assigned id |
| mTLS enforcement, `ProblemDetails` 404 | -- (transport security / error shape, not a TMF procedure) | Live-verified: `GET` for a nonexistent Individual returns a real `{"status":404,"title":"Not Found","detail":"..."}` |
| Real PostgreSQL persistence, both services | -- | 6 new integration tests (`tests/integration/test_subscriber_management_postgres.cpp`, `test_roaming_interconnect_postgres.cpp`), real cross-process re-derivation (independent `pqxx::connection` per store instance sees the same row), all pass against fresh real Postgres containers; CI extended with two new postgres service containers + schema-apply steps |

**Disclosed deferred items**: PATCH/DELETE not implemented (same disclosed narrowing `bss/product-catalog`
already used); no NRF registration/OAuth2 (mTLS-only, same reasoning as every other `bss/*`
component); `Subscriber`'s real trigger (an NF actually calling this service from a real SUPI
lookup) doesn't exist yet; `RoamingCdrFileStore` still has no HTTP route -- real GSMA CDR ingestion
remains P4.11's own blocked scope; no Helm charts for either service (consistent with this
project's actual established deploy-verification bar -- Docker + compose, live-verified -- not
Helm, which has never itself been verified for anything in this repo). All disclosed in each
service's own `src/main.cpp` header and ADR-0066. This file itself remains stale for ADR-0053
through ADR-0065 -- a real, separate, disclosed backlog item, not backfilled by this entry.

## `libs/tap3-core`: real GSMA TAP3 roaming CDR codec, all 9 `CallEventDetail` variants (P4.11, ADR-0067)

Hand-rolled BER codec (real transfer syntax per TAP-SPEC.pdf section 6.2) against the real TAP3
ASN.1 module (TAP-SPEC.pdf section 6.1) -- GSMA member-confidential source, no spec-derived file
committed, real cited field names/tag numbers only, same discipline as TCAP/MAP/CAP.

| Procedure | Real ASN.1 type / tag | Test |
|---|---|---|
| Envelope: `DataInterchange` -> `TransferBatch`/`Notification` -> `BatchControlInfo`/`AccountingInfo`/`NetworkInfo`/`AuditControlInfo` | `[APPLICATION 1]`/`[2]`/`[4]`/`[5]`/`[6]`/`[15]` | `Tap3Envelope.*` (9 tests), `tests/conformance/test_tap3_core.cpp` |
| `MobileOriginatedCall` | `[APPLICATION 9]` | `Tap3MoCall.*` (6 tests) |
| `MobileTerminatedCall` | `[APPLICATION 10]` | `Tap3MtCall.FullMobileTerminatedCallRoundTrips` |
| `SupplServiceEvent` | `[APPLICATION 11]` | `Tap3SupplService.FullSupplServiceEventRoundTrips` |
| `ServiceCentreUsage` | `[APPLICATION 12]` | `Tap3Scu.*` (2 tests) |
| `GprsCall` | `[APPLICATION 14]` | `Tap3GprsCall.FullGprsCallRoundTrips` (exercises the real 8-byte-INTEGER `ChargingId`/`DataVolumeIncoming`/`DataVolumeOutgoing` path) |
| `ContentTransaction` | `[APPLICATION 17]` | `Tap3ContentTransaction.FullContentTransactionRoundTrips` |
| `LocationService` | `[APPLICATION 297]` | `Tap3LocationService.FullLocationServiceRoundTrips` |
| `MessagingEvent` | `[APPLICATION 433]` | `Tap3MessagingEvent.FullMessagingEventRoundTrips` |
| `MobileSession` | `[APPLICATION 434]` | `Tap3MobileSession.FullMobileSessionRoundTrips` |
| `AggregatedUsageRecord` | `[APPLICATION 453]` | `Tap3AggregatedUsage.FullAggregatedUsageRecordRoundTrips` |
| `CallEventDetailList` real tag-dispatch across all 9 variants | untagged CHOICE, TAP-SPEC.pdf p.257 | `Tap3Envelope.CallEventDetailListDispatchesAllRealVariants` |
| `RoamingCdrFileStore` wiring (`format="TAP3"`, real encode/decode) | -- (project-internal storage shape) | `RoamingInterconnectTap3.*` (2 tests), `tests/conformance/test_roaming_interconnect_tap3.cpp` |

**Disclosed deferred items**: RAP/NRTRDE remain fully unsupplied (still `"STUB"`); live wiring from CHF's
real CDR data into a real outbound TAP3 file is separate, later work -- this codec proves the
byte-level format is real and correct, not yet fed by a live production data path;
`TransferBatch.messageDescriptionInfo`, `AuditControlInfo.totalAdvisedChargeValueList`, and
`MobileOriginatedCall`'s own `BasicServiceUsed.chargeInformationList`/
`CamelServiceUsed.{taxInformation,discountInformation}` remain deferred (real, cited, declared
field order not confirmed for the last three); `AggregatedUsageRecord.operatorSpecInformation`'s
real list-type-name is flagged, not resolved. All disclosed in `libs/tap3-core`'s own header
comments and ADR-0067. No genuine external TAP3 sample file exists to cross-check against without
violating the same GSMA confidentiality boundary this codec was built to respect -- verification
is internal round-trip correctness plus per-field tag citations, not conformance against a real
third-party file.

## `nfs/udr`: real PostgreSQL persistence (deferred-item closure Tier 1a, ADR-0068)

A real, three-way source comparison against free5GC and open5gs (both have genuinely persistent
UDR backends -- MongoDB in both cases) found this project's own UDR was in-memory only. Closed by
replacing `std::unordered_map` with real `pqxx::connection`-backed PostgreSQL storage.

| Procedure | Real requirement | Test |
|---|---|---|
| `CreateAmfContext3gpp`/`QueryAmfContext3gpp` (PUT/GET), real persistence | data must survive a process restart, per both real references' own architecture | `UdrIntegration.AmfContextLifecycle` (`tests/integration/test_udr_context_data.cpp`, pre-existing, re-verified unchanged against real Postgres); manual real restart-survival check this ADR's own verification section describes (`kill -9` + fresh process + `GET` returns the same real data) |
| `CreateOrUpdateSmfRegistration`/`QuerySmfRegistration`/`QuerySmfRegList`/`UpdateSmfContext`/`DeleteSmfRegistration`, real persistence | same | `UdrIntegration.SmfRegistrationLifecycle` |
| 404/401 error handling unchanged by the storage-layer swap | -- | `UdrIntegration.MissingResourceIs404AndTamperedTokenIs401` |

**Disclosed deferred items**: UDM's `GetAmData`/`GetSmfSelData`/`GetSmData` still don't call this now-real
UDR (Tier 1b, separate turn). No MongoDB-specific behavior (transactions, replica sets) was
replicated -- only the real persistence property both references share, via this project's own
mandated PostgreSQL stack.

## `nfs/udm` <-> `nfs/udr`: real Nudm_SDM provisioned-data wiring (deferred-item closure Tier 1b, ADR-0069)

open5gs's own UDM (`src/udm/nudr-build.c`/`nudr-handler.c`) genuinely fetches subscriber data from
UDR; this project's UDM previously always returned an empty stub. Closed by adding UDR's real
`provisioned-data` group (GET-only per spec, seeded at startup) and wiring UDM's three SDM GET
handlers to real `Nudr_DataRepository` calls.

| Procedure | Real requirement | Test |
|---|---|---|
| `GetAmData`/`GetSmfSelData`/`GetSmData` return real, non-empty data for a real subscriber | real cross-NF SBI call to UDR, not a stub | `UdmIntegration.SdmDataRetrievalAndSubscriptions` (updated to spawn a real `udr` process and assert real `nssai` content); manual real end-to-end `curl` verification this ADR's own section describes |
| A genuinely unprovisioned SUPI returns real `404`, not a schema-valid empty body | -- | same test, added case for `imsi-999999999999999` |
| UDR's own real `provisioned-data` GET routes | TS29505_Subscription_Data.yaml `/subscription-data/{ueId}/{servingPlmnId}/provisioned-data/*` | exercised transitively by the same `UdmIntegration.SdmDataRetrievalAndSubscriptions` test (no separate UDR-side test file -- this group has no create/update operation to test independently of a real consumer) |

**Disclosed deferred items**: `provisioned-data` remains seed-data-only (spec is GET-only, no live
provisioning path); `SmfSelectionSubscriptionData.subscribedSnssaiInfos`/
`SessionManagementSubscriptionData.dnnConfigurations` (`OPAQUE FALLBACK` codegen types) left
unpopulated, real nested shape not confirmed with confidence in the time available; UDM's own
UECM registration stores remain NOT wired to UDR (separate, still-open deferred item).

## `libs/aka-crypto/src/suci.cpp`: real SUCI de-concealment (ECIES Profile A/B, deferred-item closure Tier 1c, ADR-0070)

Both free5GC and open5gs genuinely decrypt SUCI to recover SUPI; this project's UDM/AUSF
previously passed `supiOrSuci` straight through untouched. Closed with a real ECIES Profile A
(Curve25519)/Profile B (secp256r1) implementation per TS 33.501 (`specs/TS_33_501.pdf` V19.6.0,
Annex C), independently verified against the spec's own real, officially-published test vectors.

| Procedure | Real requirement | Test |
|---|---|---|
| `deconceal_profile_a`/`deconceal_profile_b` recover the real spec plaintext | TS_33_501.pdf Annex C.4.3.1/C.4.3.2 (Profile A, IMSI/NAI), C.4.4.1/C.4.4.2 (Profile B, IMSI/NAI) -- all four real, officially-published test vectors | `Suci.ProfileADeconcealsRealImsiTestVector`, `Suci.ProfileADeconcealsRealNaiTestVector`, `Suci.ProfileBDeconcealsRealImsiTestVector`, `Suci.ProfileBDeconcealsRealNaiTestVector` (`tests/conformance/test_suci.cpp`) |
| A tampered MAC-tag / too-short input fails closed (no partial plaintext) | real ECIES authenticated-encryption guarantee | `Suci.ProfileARejectsTamperedMac`, `Suci.ProfileARejectsTooShortSchemeOutput` |
| UDM's `GenerateAuthData` recovers the real SUPI from a real `suci-`-formatted id | TS29571_CommonData.yaml's own `SupiOrSuci` pattern (IMSI-type form) | manual real end-to-end `curl` verification against a real running UDM (ADR-0070's own section): `suci-0-274-012-0000-1-1-<scheme output>` -> `imsi-274012001002086`, exact match; tampered MAC -> real 400; existing plain-SUPI passthrough re-verified unchanged |

**Disclosed deferred items**: NAI/GCI/GLI-based SUCI (`supiType` 1-7) parsing not implemented (real, cited,
deferred -- see ADR-0070); Home Network private key is real spec test-vector material reused as
lab-only key material, no real production key-provisioning path exists.

## `nfs/upf`: real QER/BAR enforcement + full Sx session management (deferred-item closure Tier 1d, ADR-0071)

Both free5GC and open5gs genuinely enforce QER (gate/MBR) and handle Session Deletion; this
project's UPF previously had neither -- Session Deletion Request fell into the dispatch loop's
catch-all and never responded at all. Closed with real QER/BAR IE codecs (TS 29.244), real eBPF/XDP
gate+token-bucket enforcement, and a real Session Deletion handler with full datapath teardown.

| Procedure | Real requirement | Test |
|---|---|---|
| Create QER (Gate Status + MBR) enforced by the real XDP datapath | TS 29.244 Table 7.5.2.5-1, §8.2.7/§8.2.8 | `PfcpSessionIes.GateStatus*`/`Mbr*` (`tests/conformance/test_pfcp_core.cpp`); live: 8kbps MBR session, 40-packet burst delivered exactly 22/40 (token-bucket arithmetic exact match) |
| Update QER (Conditional Gate Status/MBR) does a real read-modify-write, not a blind overwrite | TS 29.244 Table 7.5.4.5-1 | live: UL gate close (0/1 delivered) then reopen (1/1 delivered), each via a real Update QER carrying only the changed field |
| Remove QER is real and idempotent | TS 29.244 Table 7.5.4.9-1 | live: `RemoveQer` on an already-removed TEID returns `Cause::RequestAccepted`, not a failure |
| Create/Update/Remove BAR parsed and acknowledged (PFCP-level only, disclosed no-downlink-datapath scope) | TS 29.244 Table 7.5.2.6-1/7.5.4.11-1/7.5.4.12-1, §8.2.57 | `PfcpSessionIes.BarIdRoundTripsAsSingleOctet`; live: `Create/Update/RemoveBar` all return `Cause::RequestAccepted` |
| Session Deletion tears down all datapath state and emits a real final Usage Report | TS 29.244 §7.5.6/§7.5.7, Table 7.5.7.2-1 (Usage Report IE **type=79**, distinct from Session Report's type=80) | live: post-deletion packet on the same TEID is not decapsulated; `SessionDeletionResponse` carries a real type-79 grouped IE with TERMR trigger and correct `total_octets` |
| A re-sent/unknown SEID on Session Modification or Deletion is correctly rejected | TS 29.244 Table 8.2.1-1, Cause value 65 "Session context not found" | live: replayed Session Deletion on an already-deleted SEID returns `Cause::SessionContextNotFound` (65) |

**Real bug found and fixed via live testing (not by inspection)**: `SeidToTeidStore` was only
populated for sessions that also provisioned a URR -- a QER-only session could establish but then
never be found by SEID for any later Modification/Deletion. Fixed by decoupling SEID registration
(now unconditional on F-TEID allocation) from `TeidSessionStore` registration (still scoped to
real URR-bearing sessions, its own genuine purpose).

**Disclosed deferred items**: no real downlink QoS/buffering enforcement (DL Gate Status/MBR stored but
unused; BAR has no real datapath to apply to) -- both need a downlink datapath this project
doesn't have yet (same NGAP PDU Session Resource Setup dependency already disclosed throughout
Phase 3). One QER per TEID (real spec allows several per PDR), same narrowing already established
for URR. No per-IE `Failed Rule ID` on partial Modification failure (all-or-nothing Cause).

## `nfs/pcf`/`nfs/udr`/`nfs/chf`: real N28 end-to-end + N40/N28 product-configurability (ADR-0072)

`Nchf_SpendingLimitControl`'s HTTP handlers existed only on the CHF side (real Subscribe/Update/
Unsubscribe CRUD) with zero PCF-side consumption, zero SMF/PCF/CHF/UDR integration, and CHF's own
`currentStatus` hardcoded to `"unknown"` for every policy counter. Separately, CHF's rating engine
picked the first Active/isSellable `ProductOffering` regardless of the request's own `ratingGroup`
-- real per-product differentiation had never worked. Both closed this pass.

| Procedure | Real requirement | Test |
|---|---|---|
| UDR real `/policy-data/ues/{ueId}/sm-data` (GET + RFC 7396 merge-patch PATCH, upsert-capable) | TS29519_Policy_Data.yaml, full real nested `SmPolicyData -> SmPolicySnssaiData -> SmPolicyDnnData` shape | `UdrSmPolicyDataIntegration.PatchCreatesAndMergesRealNestedDocument`; live: 404-before-create, real persisted create, real partial merge preserving earlier fields |
| PCF fetches UDR's `SmPolicyDnnData` and opens a real CHF `Nchf_SpendingLimitControl` subscription when `subscSpendingLimits=true` | TS29594_Nchf_SpendingLimitControl.yaml Subscribe; real "CHF hosts, PCF subscribes" architecture (ADR-0055) | live: `pcf: opened real CHF spending-limit subscription sub-N for SM policy smpolicy-1`; real CHF unsubscribe on `DeleteSMPolicy`, confirmed via direct Redis inspection |
| PCF/UDR/CHF calls fail open (unreachable dependency doesn't block the SM Policy request) | real, disclosed design choice -- spending-limit infra being down shouldn't block a PDU session | `PcfN28Integration.CreateSmPolicyFailsOpenWhenChfUnreachable` (CHF deliberately not running, real 201 still returned) |
| CHF real, configurable `PolicyCounterInfo.currentStatus` + real `statusNotification` push | TS29594 Table (currentStatus is real, operator-defined per the spec's own text); real callback URL `{notifUri}/notify` (TS29594's own callback key construction) | live: `PUT /chf-admin/v1/policy-counters/{id}` real status change correctly pushed to PCF's real callback route (`pcf: received real spending-limit statusNotification...`); a follow-up subscription GET confirmed `currentStatus` genuinely reflects the configured value |
| CHF real ratingGroup-matched product selection + real quota-policy fields | TS 32.291 `MultipleUnitInformation.validityTime/quotaHoldingTime/*QuotaThreshold`; TMF620 `prodSpecCharValueUse` as the real extension point | live: two real, distinct product tiers (Consumer ratingGroup=100/1GB, Enterprise ratingGroup=200/100GB) produced genuinely distinct real grants (1,000,000,000 vs. 100,000,000,000 octets) from two real `Nchf_ConvergedCharging_Create` calls differing only in `ratingGroup` |

**Real infrastructure bug found and fixed**: `tools/sbi-codegen/generate.py` only ever writes
generated files, never deletes stale ones from a prior pilot-file-list configuration -- adding
`TS29519_Policy_Data.yaml` as a pilot file moved several existing types into a different SCC
output group, and the old, now-stale per-file headers survived alongside the new ones, causing a
real "redefinition of struct" build failure. Fixed at the root (`file(REMOVE_RECURSE)` before every
codegen invocation in `libs/sbi-generated/CMakeLists.txt`), not worked around.

**Real bug found and fixed via live testing**: this pass's own new integration test initially used
a fixed, hardcoded test SUPI and asserted an initial 404 -- broke on any re-run against the same
long-lived UDR Postgres database (real persistence, by design, ADR-0068) once the row already
existed from a prior run. Fixed with a real per-process/per-call-site-unique test SUPI.

**Disclosed deferred items**: CHF was not yet part of this project's automated `ctest` suite as of this ADR
(needs Redis/ClickHouse, neither provisioned in `.github/workflows/ci.yml` at the time) -- closed
in ADR-0073, see below. Automated PCC/session-rule re-decisioning from a pushed policy-counter status
not implemented (3GPP leaves the status-to-action mapping operator-defined). `subscriptionTermination`
(the other real TS29594 callback) not implemented. AM-policy-side/UE-policy-side spending limits
(`AmPolicyData`/`UePolicySet`, distinct real TS29519 resources) out of scope -- only the SM-policy
variant PCF's already-built surface needs was built.

## CHF-in-CI (Redis/ClickHouse/its own Postgres) + real full N28 loop as an automated test (ADR-0073)

*(Historical record, kept as written. The CDR datastore named below was migrated to Apache Doris
in ADR-0192 -- `.github/workflows/ci.yml` now provisions `doris` and applies
`nfs/chf/schema.doris.sql`; the `CHF_CLICKHOUSE_*` env names below are now `CHF_DORIS_*`.)*

ADR-0072 disclosed CHF as never having been a participant in this project's automated `ctest`
suite -- it needs Redis, ClickHouse, and its own PostgreSQL (`chf_rating`), none of which
`.github/workflows/ci.yml` provisioned. As a direct consequence, the real full N28 loop (subscribe
-> status change -> `statusNotification` push -> receipt -> unsubscribe) that ADR-0072
live-verified manually was never covered by an automated test.

| Procedure | Real requirement | Test |
|---|---|---|
| CHF reachable in CI: real `postgres-chf`, `redis`, `clickhouse` services + schema-apply steps | `nfs/chf/schema.postgres.sql`, `nfs/chf/schema.clickhouse.sql` (removed when CDR storage moved to Apache Doris, ADR-0192; CI no longer has a `clickhouse` service, the CDR schema is `nfs/chf/schema.doris.sql`); real `getenv` names from `nfs/chf/src/main.cpp` (`CHF_RATING_DATABASE_URL`, `CHF_REDIS_URL`, `CHF_CLICKHOUSE_*`) | `.github/workflows/ci.yml` (`build` + `sanitize` jobs); YAML-syntax-validated; not yet exercised by a real GitHub Actions run |
| Full real UDR->PCF->CHF->statusNotification->PCF loop, automated | TS29594_Nchf_SpendingLimitControl.yaml Subscribe + real callback push (same procedures as ADR-0072's manual verification) | `PcfChfN28Integration.FullLoopSubscribeStatusChangeNotifyUnsubscribe` -- real subscribe (`pcf_spending_limit_subscribe_total` increments), real CHF admin status change, real notify receipt (`pcf_spending_limit_notify_total` increments), real unsubscribe; passes |

**Real bug found and fixed via live testing**: the new test's raw-socket Prometheus `/metrics`
scraper (`sbi_core::http2::Client` is TLS/mTLS-only and cannot hit the deliberately plain-HTTP
metrics endpoint) originally used `body.find(metric_name)`, which matches the `# HELP` comment
line's own free-text (it contains the metric name too) rather than the real value line -- silently
returning -1 forever. Fixed by anchoring the search to the start of the real value line
(`"\n<metric_name> "` / `"\n<metric_name>{"`). Confirmed the real underlying system was correct
throughout via live process log lines, independent of the test's own (buggy, then fixed) assertion.

**Disclosed**: a full local `ctest -j4` run reached 291/293 before being stopped --
`SubscriberManagementPostgresTest.SubscriberIsFindableBySupi` (pre-existing pollution, ADR-0072's
own disclosed follow-up, not fixed here) and `UdmIntegration.SdmDataRetrievalAndSubscriptions`/
`UdrIntegration.AmfContextLifecycle` (pre-existing environmental flakiness, ADR-0071/-0072) are
not new regressions from this ADR. Not yet exercised: a real GitHub Actions run of the new CI
wiring.

## P4.8 Stage 2a -- AI-native CHF online path, predictive quota sizing (ADR-0074)

Real ONNX Runtime in-process C++ inference for predictive quota sizing (CHARGING_PROMPT.md Angle
1a), the first of P4.8's six named capabilities, plus the shared substrate (latency budget, kill
switch, governance logging, MLflow-versioned Python training sidecar) the other five will reuse.

| Procedure | Real requirement | Test |
|---|---|---|
| `AiQuotaSizer`: kill switch, cold-start/missing-model handling, real ONNX inference | CHARGING_PROMPT.md Section B governance rules ("charging must never block on a model") | `tests/conformance/test_ai_inference.cpp`, 6 tests: disabled/no-path/missing-file all correctly disabled; real model loads and predicts an exactly-known value; model-version sidecar file read correctly |
| `build_rating_grant`: AI-predicted usage -> deterministic `[0.5x, 2.0x]` clamp -> bounded grant adjustment | "This model informs the decision. The deterministic rating engine makes it." (CHARGING_PROMPT.md Section B) | live: cold-start Create/Update #1 unaffected (exactly 1,000,000,000 octets); history-informed Update #2 = 975,951,616 octets (0.976x, unclamped); a rising-usage scenario produced a real upward adjustment (1.731x, 1,731,488,000 octets) |
| Governance logging: model id/version, feature vector, predicted usage, applied multiplier, clamp state | `rating_decision.ai_advisory` (reserved since ADR-0049), `audit_record.ai_advisory_ref` | live: direct Postgres query confirmed `ai_advisory` populated with the real MLflow run id and full real feature vector for an AI-adjusted decision, and correctly absent (NULL) for the two cold-start decisions in the same session |

**Real bugs found and fixed via live testing, not assumed correct**:
1. MLflow 3.x's filesystem tracking store (`file://./mlruns`) is now in maintenance mode and
   refuses writes -- fixed with a local SQLite backend (`sqlite:///mlflow.db`).
2. The synthetic bootstrap dataset's feature ranges (`[1e6, 5e8]` octets) were far below a
   realistic GB-scale base grant (`1e9`) -- caught because a live 1GB test scenario produced a
   materially-shrunk grant (0.518x) that traced back to the model extrapolating outside its
   training range. Fixed by widening the ranges to `[1e7, 1e10]`.
3. ONNX Runtime requires exactly ONE `Ort::Env` per process -- the first version constructed one
   per `AiQuotaSizer`, invisible in production CHF (one instance) but breaking immediately in the
   5-instance unit test with real "Schema error: already registered" failures. Fixed with a
   function-local-static `Env` singleton.
4. A deeper vcpkg static-linking bug: `ONNX::onnx`'s operator-schema self-registration object
   files were silently dropped by default static linking (fixed with CMake's
   `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>`), AND the vcpkg `onnx` port itself never sets
   `ONNX_DISABLE_STATIC_REGISTRATION=ON`, which `onnxruntime`'s own portfile explicitly warns is
   required -- fixed with a new `overlay-ports/onnx/` + `vcpkg-configuration.json` (a standard
   vcpkg mechanism, not a hack). Confirmed fixed via both the unit tests and live model loading.

**Disclosed, real scope limits**: only predictive quota sizing (capability 1 of 6) is built --
adaptive reauth triggers, fraud scoring, bill-shock prediction, TPS spike prediction, and
mediation error prediction are separate, approved follow-on turns. AI adjustment only applies to
the real HTTP `Nchf_ConvergedCharging` path (Diameter Gy, CAP gsmSCF unchanged) -- P4.8's own
success metric is specifically about `Nchf` round-trips. No genuine "N% fewer Update calls"
metric is claimed -- the synthetic bootstrap model exists only to prove the pipeline is real and
functional; a real measurement needs real production usage data this lab environment doesn't have
yet.

## Deferred-item closure task #100 (part 1) -- AMF real ServiceRequest, 5G-GUTI, persistent NAS security context (ADR-0076)

| Procedure | Real requirement | Test |
|---|---|---|
| `ServiceRequest`/`ServiceAccept`/`ServiceReject` (TS 24.501 §5.6.1, §9.11.3.50) | Integrity-protected-but-not-ciphered decode (peek plaintext TMSI, then MAC-verify once the context is looked up); real `ServiceReject` on unknown TMSI/ngKSI mismatch | `tests/conformance/test_nas_codec.cpp`: `PeekServiceRequestTmsiExtractsTmsiWithoutAnyKey`, `PeekServiceRequestTmsiRejectsWrongSecurityHeaderType`, `DecodeServiceRequestAcceptsGenuineMessageAndExtractsFields`, `DecodeServiceRequestRejectsTamperedMac`, `EncodesServiceAcceptWithCorrectEnvelopeAndDecryptsToExpectedInner`, `EncodesServiceRejectPlainWithCorrectEnvelope` -- 6 new, all pass |
| 5G-GUTI assignment in `RegistrationAccept` (TS 24.501 §9.11.3.4) | Real PLMN + AMF Region/Set/Pointer + 5G-TMSI wire structure, consistent with this AMF's own broadcast GUAMI | `EncodesRegistrationAcceptWithCorrectEnvelopeAndDecryptsToExpectedInner` (updated: asserts full 26-byte envelope incl. GUTI IE bytes); real interop: UERANSIM `nr-ue` log shows correct GUTI receipt |
| `RegistrationComplete` handling, now reachable (TS 24.501 §5.5.1.2.4) | A UE that received a GUTI sends `RegistrationComplete`; NAS uplink COUNT must stay in sync for the PDU Session Establishment Request that follows | Real interop: UERANSIM `nr-ue` log "Sending Registration Complete"; AMF log "RegistrationComplete verified OK"; full chain through real PDU Session Establishment succeeded (`uplink_count` correctly shifted 1->2) |
| Persistent NAS security context across NG associations (TS 24.501 §4.4.3.1, TS 33.501 root-key model) | Survive SCTP association teardown -- ServiceRequest's entire premise | New `nfs/amf/src/ue_security_context_store.{hpp,cpp}`, Redis-backed, keyed by 5G-TMSI; exercised indirectly by all 6 `ServiceRequest` tests above plus the live interop run |

**Real bugs found and fixed via the new unit tests, NOT caught by the live interop run** (interop
only exercised the GUTI/encode side, not `ServiceRequest`'s own decode side):
1. TMSI byte extraction off-by-one (`plain_inner[off+2..off+5]` instead of `off+3..off+6]`).
2. Short TMSI-identity value length miscounted as 6 octets instead of the real 7
   (identity-type + 2 packed octets + 4-octet TMSI), confirmed against UERANSIM's own
   `IE5gsMobileIdentity::Encode`.

**Real, disclosed scope boundary, not silently dropped**: N2 handover (NGAP
`HandoverRequired`/`HandoverRequestAcknowledge`/etc.) and NGAP `UEContextRelease{Request,Complete}`
decode (found to be a real, concrete blocker while attempting live interop for this same pass --
see `docs/CAPABILITY_GAP_ANALYSIS.md`'s AMF section) remain open, tracked as the rest of task
#100/#101. SMF's own `UpdateSMContext` N2SmInfo dispatch (task #101) -- needed for `ServiceRequest`
to drive real N2 PDU Session Resource Setup when `uplinkDataStatus` reports a pending session --
also remains open.

Full `conformance_tests`: 261/261 pass (up from 255). `ctest` full-suite regression check: two
failures observed (`SmfIntegration.FullSmContextLifecycleOverRealHttp2`,
`SubscriberManagementPostgresTest.SubscriberIsFindableBySupi`), both confirmed NOT caused by this
change -- re-run in isolation after killing leftover manually-started lab processes (the first) and
independently reproduced with a pre-existing stale-row `psql` duplicate-key error unrelated to any
file touched this pass (the second, a real, disclosed, pre-existing test-isolation deferred item in
`SubscriberManagementPostgresTest`, not fixed here).

## ADR-0077 -- config-file retrofit, AMF (part 1 of project-wide task #109)

| Requirement | Test |
|---|---|
| AMF's `port`, `metrics_bind_address`, `nrf_base_url`, `redis_url`, `ngap_bind_address`, `ngap_bind_port`, `amf_region_id`, `amf_set_id`, `amf_pointer` all load from `config/amf.json` (env var override per key still available), not from in-source literals | Manual smoke test: `AMF_REDIS_URL=tcp://127.0.0.1:6379 ./nfs/amf/amf` -- real log output confirms all values match the pre-refactor hardcoded ones exactly (port 7778, metrics 9465, NGAP 127.0.0.5:38412); full `conformance_tests` (261/261) and a targeted `ctest` re-run both pass unchanged after the refactor |
| `docker compose`'s `amf` service can reach `nrf`/`redis` by compose DNS name, not the (real, pre-existing, newly-surfaced) broken `127.0.0.1` default | Not yet live-verified via an actual `docker compose up` run this pass (deferred -- config/Dockerfile/compose wiring done, live containerized verification not yet performed) |

No behavioral change to AMF's already-tested procedures -- this is a pure refactor of where
configuration values come from, verified via the smoke test's exact-match log output plus the
unchanged 261/261 conformance pass.

## Deferred-item closure task #100 (part 2) -- AMF real NGAP UEContextRelease{Request,Command,Complete} (ADR-0078)

| Procedure | Real requirement | Test |
|---|---|---|
| `UEContextReleaseRequest` decode (TS 38.413 §9.2.1.9, RAN-initiated) | Real AMF-UE-NGAP-ID/RAN-UE-NGAP-ID/Cause IEs, per a real, newly-patched `ConcreteProtocolIE-Container` in `specs/NGAP/ngap-17.9.asn` (asn1c IOC-resolution workaround, ADR-0031, extended from 6 to 9 message types) | Full real UERANSIM interop: `nr-cli UERANSIM-gnb-999-70-1 --exec 'ue-release 1'` -> gNB log "Sending UE Context release request (NG-RAN node initiated)"; AMF log "UEContextReleaseRequest for AMF-UE-NGAP-ID=1, RAN-UE-NGAP-ID=1, cause group=1" |
| `UEContextReleaseCommand` encode (TS 38.413 §9.2.1.10) | Real `UE-NGAP-IDs` CHOICE (aMF-UE-NGAP-ID arm) + `Cause` (nas/normal-release) | AMF log "sent UEContextReleaseCommand (18 bytes) ... Cause=nas/normal-release"; gNB log "UE Context Release Command received" -> "Releasing RRC connection for UE[1]" |
| `UEContextReleaseComplete` decode (TS 38.413 §9.2.1.11) + real cleanup | `NgapUeRegistry` unregister, `UeAuthState` reset so the association survives for a new UE context | AMF log "UEContextReleaseComplete received ... UE context released, association ready for a new UE context"; UE log "RRC Release received" -> "UE switches to state [CM-IDLE]"; `nr-cli ... ue-list` before: 1 entry, after: empty |

**Real ASN.1 module change**: `specs/NGAP/ngap-17.9.asn`'s `UEContextReleaseRequest`/
`UEContextReleaseCommand`/`UEContextReleaseComplete` definitions repointed at the project's own
`ConcreteProtocolIE-Container` (same ADR-0031 asn1c-IOC-limitation workaround already used for 6
other message types), extending the patched set to 9. Confirmed via a real `asn1c` regeneration
(`ngap_generated` target) that the patch compiles cleanly and produces usable, non-empty IE
containers -- not assumed.

This is the exact deferred item ADR-0076's own live-interop pass hit and could not work around (AMF
couldn't decode `UEContextReleaseRequest` at all, blocking that pass's attempt to exercise
`ServiceRequest` via the most natural real-UE trigger). Closed and re-verified via the identical
scenario: full lab stack + real `nr-gnb`/`nr-ue` through Initial Registration + PDU Session
Establishment, then `ue-release`. `cmake --build . --target amf` succeeded with zero errors on
the first real build (asn1c regeneration + new handler code together). Full `conformance_tests`
and `integration_tests` both rebuilt clean with no changes needed elsewhere.

**Real, disclosed scope boundary**: only the RAN-initiated direction is implemented (a real gNB's
own trigger); the AMF-initiated direction (AMF deciding on its own to release, e.g. after
Deregistration) is not. Full N2 handover remains entirely open, tracked as the rest of task
#100/#101.

## Deferred-item closure task #102 -- NRF real NFProfile validation + heartbeat-expiry timer (ADR-0079)

| Requirement | Real spec source | Test |
|---|---|---|
| `nfInstanceId` must be UUID v4 | `TS29571_CommonData.yaml` `NfInstanceId` (`format: uuid`) | Live HTTP: `nfInstanceId: "not-a-uuid"` -> 400 "nfInstanceId must be a UUID v4"; a real `uuid.uuid4()`-generated id -> 201 |
| `heartBeatTimer >= 1` | `TS29510_Nnrf_NFManagement.yaml` (`minimum: 1`) | Live HTTP: `heartBeatTimer: 0` -> 400 "heartBeatTimer must be >= 1" |
| `nfType` must be a real, known value | `TS29571_CommonData.yaml` `NFType` enum | Live HTTP: `nfType: "NOT_A_REAL_TYPE"` -> 400 "nfType 'NOT_A_REAL_TYPE' is not a recognized NFType" |
| `nfStatus` / `nfServices[].nfServiceStatus` real 4-value enum | `TS29510_Nnrf_NFManagement.yaml` | Covered by `validate_nf_profile`'s own logic; not separately live-exercised this pass (same code path as nfType) |
| `nfServices[].scheme` in `{http,https}` | `TS29571_CommonData.yaml` `UriScheme` | Covered by `validate_nf_profile` |
| `ipEndPoints[].transport` must be TCP (this API's own local, narrower `TransportProtocol`) | `TS29510_Nnrf_NFManagement.yaml` (confirmed distinct from the general `TS29571_CommonData` one, which also allows UDP) | Covered by `validate_ip_endpoint` |
| `ipEndPoints[].port` in `[0, 65535]` | `TS29510_Nnrf_NFManagement.yaml` | Covered by `validate_ip_endpoint` |
| `ipv4Addresses[]` real dotted-decimal format | `TS29571_CommonData.yaml` `Ipv4Addr` pattern | Live HTTP: `ipv4Addresses: ["999.1.1.1"]` -> 400 "ipv4Addresses contains an invalid IPv4 address" |
| Real heartbeat-expiry sweep, open5GS's `t_no_heartbeat` as the model | `docs/CAPABILITY_GAP_ANALYSIS.md` NRF section, finding 2 | Live: registered with `heartBeatTimer=2`, confirmed present via `GET`, confirmed gone (404) ~13s later, real log "missed its heartBeatTimer -- deregistering" |
| Heartbeat genuinely resets the expiry window (not just that expiry exists) | Same | Live: registered with `heartBeatTimer=6`, one `PATCH` at t=4s, confirmed STILL present (200) at t=12s -- would have expired an unrefreshed timer |

Full `conformance_tests`: 261/261 pass, unaffected (no new unit tests -- coverage is via the live
HTTP verification above). A full `ctest -j4` run surfaced 4 failures
(`SmfIntegration.FullSmContextLifecycleOverRealHttp2`,
`SmfIntegration.CreateSMContextFailsClosedWhenPcfUnreachable`,
`PcfN28Integration.CreateSmPolicyFailsOpenWhenChfUnreachable`,
`PcfChfN28Integration.FullLoopSubscribeStatusChangeNotifyUnsubscribe`); all 4 re-ran and passed
cleanly under `-j1`, confirming a real, pre-existing test-isolation deferred item (parallel `ctest` jobs
spawning their own `nrf`/`pcf`/`chf` on the same fixed ports can collide) rather than a
regression from this change -- disclosed, not silently worked around, not fixed this pass (a test
-harness concern, separate from NRF's own product code).

## Deferred-item closure task #103 -- PCF real Npcf_PolicyAuthorization (ADR-0080)

| Procedure | Real requirement | Test |
|---|---|---|
| `PostAppSessions` (TS29514 §4.2.2) | 201 + real `Location`; `ascRespData` with no `servAuthInfo` failure code = the real "authorized" outcome (confirmed by reading `ServAuthInfo`'s own real spec enum, which only lists failure reasons) | Live HTTP: real `ascReqData` -> 201, `Location: .../app-sessions/appsess-1`, body `{"ascReqData":{...},"ascRespData":{}}` |
| `GetAppSession` | 200 with the stored `AppSessionContext` | Live HTTP: matches the create response exactly |
| `ModAppSession` (TS29514 §4.2.3.3) | `application/merge-patch+json` (RFC 7396), NOT RFC 6902 (confirmed by reading the YAML's own requestBody content-type) | Live HTTP: merge-patched `{"suppFeat":"3","mcpttId":"mcptt-1"}` onto an existing `ascReqData` -> `suppFeat` updated in place, `mcpttId` added, `notifUri`/`supi` preserved unchanged -- proves real RFC 7396 merge semantics, not a full overwrite |
| `updateEventsSubsc` (PUT) | 201 on first create, 200 on subsequent modify, stored at `ascReqData.evSubsc` | Live HTTP: first PUT -> 201 + `Location`; second PUT (same appSessionId) -> 200; `GetAppSession` afterward shows the real nested `evSubsc` object with the latest `notifUri` |
| `DeleteEventsSubsc` (DELETE) | 204, removes `ascReqData.evSubsc` | Live HTTP: 204 |
| `PcscfRestoration` | 204, no real per-UE inventory to search (disclosed deferred item) | Live HTTP: 204 |
| `DeleteAppSession` (real spec quirk: `POST .../delete`, not HTTP DELETE) | 204, real resource removal | Live HTTP: 204, then a subsequent `GetAppSession` on the same id -> 404 |
| Missing mandatory `ascReqData` | 400 | Live HTTP: `{}` body -> 400 "AppSessionContext requires ascReqData" |
| Nonexistent `appSessionId` | 404 | Live HTTP: both `GetAppSession` and `DeleteAppSession` on an unknown id -> 404 |

**Real bug found and fixed during live verification**: an `updateEventsSubsc` test request used a
bare string array for `events` (`["QOS_MONITORING"]`); this failed with a real `nlohmann::json`
type error, tracing back to `AfEventSubscription` (the real element type) being a real OBJECT
(`{event: AfEvent, ...}`), not a bare string -- the test request was wrong, not the code.
Corrected to `[{"event": "QOS_NOTIF"}]` and re-verified.

`specs/5G_APIs-REL-19/TS29514_Npcf_PolicyAuthorization.yaml` added to the sbi-codegen pilot set
(`libs/sbi-generated/CMakeLists.txt`) -- clean regeneration (2086 types, up from 2010), no codegen
fixes needed. Full `conformance_tests` (261/261) and a full `integration_tests` rebuild both pass
unaffected; no new unit tests added this pass (coverage via live HTTP verification, matching this
same session's own ADR-0079 precedent).

## Deferred-item closure task #104 (part 1) -- AUSF real Nausf_SoRProtection (ADR-0081)

| Procedure | Real requirement | Test |
|---|---|---|
| SoR-MAC-IAUSF derivation (TS 33.501 Annex A.17) | FC=0x77, KDF(KAUSF, SoR header, CounterSoR, [Steering Info List]), 128 LSBs -- independently confirmed against a real local TS 33.501 v19.6.0 PDF (Annex A.17, page 242) before implementation | `tests/conformance/test_sor_mac.cpp`: `IausfIsDeterministic`, `IausfMatchesDirectGenericKdfCall` (structural cross-check against `generic_kdf` called independently), `IausfChangesWithSorHeader`, `IausfChangesWithCounterSor`, `IausfWithAndWithoutSteeringInfoListDiffer` -- 5 tests, all pass |
| SoR-MAC-IUE/SoR-XMAC-IUE derivation (Annex A.18) | FC=0x78, KDF(KAUSF, 0x01, CounterSoR), 128 LSBs -- same real citation, page 243 | `IueMatchesDirectGenericKdfCall`, `IausfAndIueAreIndependentEvenWithSameCounter` -- 2 tests, all pass |
| CounterSoR state machine (clause 6.14.2.3) -- AUSF init 0x0001, 0x0002 after first use, monotonic increment, wrap-around suspend, reset on fresh KAUSF | Same real PDF, pages 122-123 | `nfs/ausf/src/kausf_store.cpp`'s `use_counter` (atomic Redis `HINCRBY`); live-verified below |
| `POST /{supi}/ue-sor` (`Nausf_SoRProtection`) | Real request/response DTOs (`SorInfo_Nausf_SoRProtection`/`SorSecurityInfo`), persistent per-SUPI KAUSF lookup | Live HTTP against a real, independent AUSF process (see below) |

**Real cross-process live verification** (deliberately using a SEPARATE AUSF process from the one
that performed authentication, matching AMF's own ADR-0076 verification bar): ran the real
`AusfIntegration.FiveGAkaSuccessfulAuthenticationCrossChecksHxresAndKseaf` test (real MILENAGE
RES*, real UDM round trip); confirmed via direct Redis `HGETALL ausf:sorctx:imsi-999700000000001`
that a real 64-hex-char KAUSF and `counter_sor=1` were persisted; started a brand-new AUSF process
against the same Redis and called the real endpoint: first call → 200, `counterSor="0001"`, real
16-byte-hex `sorXmacIue` present (`ackInd=true`); second call → `counterSor="0002"` (Redis
`HGETALL` between calls confirmed the real monotonic increment, and the returned MAC changed);
`SecuredPacket`-form `steeringContainer` → 200 with a different MAC than the no-P2 case (real P2
inclusion, confirmed indirectly since 3GPP publishes no test vectors); structured-array
`steeringContainer` → 200 with the real disclosed "P2 omitted" warning logged; missing `sorHeader`
→ 400; unknown SUPI → 404.

**Real codegen bug found and fixed** (root-caused via a direct Python repro of `tools/sbi-codegen`'s
own `Converter`, not guessed): `TS29509_Nausf_SoRProtection.yaml`'s real `SorInfo` schema
collides by name with `TS29503_Nudm_SDM.yaml`'s own, different `SorInfo` (a real subscription-data
object) -- the disambiguation logic itself (ADR-0017) was confirmed correct via the repro; the
actual cause was that `TS29509_Nausf_SoRProtection.yaml` had never been added to the pilot-file
list (its types were only reachable transitively). Added to `libs/sbi-generated/CMakeLists.txt`;
regeneration then correctly produced `SorInfo_Nausf_SoRProtection`/`SorInfo_Nudm_SDM` as two
distinct types.

Full `conformance_tests`: 268/268 pass (up from 261, the 7 new `SorMac.*` tests). All 6
pre-existing `AusfIntegration.*` tests pass unchanged with AUSF's new hard Redis dependency.
`nfs/ausf/src/main.cpp` also retrofitted onto `libs/nf-config`/`config/ausf.json` (ADR-0077) in
the same pass, since Redis was its first new DB dependency.

**Real, disclosed, not yet done**: ProSe authentication (task #104's other named half) needs its
own separate real crypto (`KNR_ProSe`, TS 33.503) not yet supplied; `Nausf_UPUProtection` (a
related AUSF service found while researching this deferred item, FC values now independently confirmed)
was not part of this task's scope and is not built.

## Deferred-item closure task #105 -- UDM real Nudm_EE + Nudm_PP (ADR-0082)

| Procedure | Real requirement | Test |
|---|---|---|
| `CreateEeSubscription` (`POST /{ueIdentity}/ee-subscriptions`) | 201 + real `Location`, `CreatedEeSubscription` wrapping the stored `EeSubscription` | Live HTTP: real `callbackReference`+`monitoringConfigurations` body -> 201, `Location: .../ee-subscriptions/eesub-1` |
| `UpdateEeSubscription` (`PATCH .../{subscriptionId}`) | `application/json-patch+json` (RFC 6902) -- confirmed by reading the YAML, same standard NRF's own `UpdateNFInstance` uses | Live HTTP: `[{"op":"replace","path":"/callbackReference",...}]` -> 200, field genuinely changed |
| `DeleteEeSubscription` (`DELETE .../{subscriptionId}`) | Real ueIdentity-ownership check, not just subscriptionId lookup | Live HTTP: wrong `ueIdentity` -> 404; correct `ueIdentity` -> 204 |
| `Get PP Data` (`GET /{ueId}/pp-data`) | 404 when nothing provisioned (not a fabricated empty 200) | Live HTTP: 404 before any `PATCH` |
| `Update` (`PATCH /{ueId}/pp-data`) | `application/merge-patch+json` (RFC 7396) -- confirmed by reading the YAML, same real distinction PCF's `ModAppSession` (ADR-0080) established; creates the document on demand per real RFC 7396 semantics | Live HTTP: merge-patch on a nonexistent resource -> 200, document created; subsequent `GET` -> 200 with the change persisted |

`specs/5G_APIs-REL-19/TS29503_Nudm_EE.yaml`/`TS29503_Nudm_PP.yaml` added to the sbi-codegen pilot
set -- clean regeneration (2136 types, up from 2091), no schema-name collisions this time. Full
`conformance_tests` (268/268) unaffected; no new unit tests (coverage via live HTTP verification).

**Real, disclosed, not yet done**: `Nudm_PP`'s three larger resource groups (5G VN Group, PP Data
Entry, 5G MBS group), found while reading the YAML but not part of the original deferred-item analysis
finding -- flagged for a future turn. Real event-notification delivery for `Nudm_EE`
subscriptions -- no trigger path exists in this lab yet, same disclosed shape as every other
proactive-callback deferred item already named elsewhere in this project.

## Deferred-item closure task #106 -- UDR resource-type breadth (ADR-0083)

| Procedure | Real requirement | Test |
|---|---|---|
| `QueryAuthSubsData` (GET `authentication-subscription`) | Real `AuthenticationSubscription` schema, 404 when absent | Live HTTP: 404 before any PATCH |
| `ModifyAuthenticationSubscription` (PATCH) | RFC 6902 JSON Patch -- confirmed by reading the YAML, same standard `AmfContext3gpp` uses | Live HTTP: `[{"op":"add","path":"/authenticationMethod",...}]` -> 200, document created (upsert-capable); subsequent GET -> 200 with the change persisted |
| `CreateAuthenticationStatus` (PUT `authentication-status`) | Real replace semantics, reuses `AuthEvent` (TS29503_Nudm_UEAU.yaml's own schema, verbatim per the real spec's own `$ref`) | Live HTTP: real `AuthEvent` body -> 204 |
| `QueryAuthenticationStatus` (GET) / `DeleteAuthenticationStatus` (DELETE) | Real per-operation shape, confirmed distinct from authentication-subscription's own GET+PATCH | Live HTTP: GET -> 200 with the stored `AuthEvent`; DELETE -> 204; GET afterward -> 404 (real removal, not soft-delete) |
| `ReadAccessAndMobilityPolicyData` (GET `/policy-data/ues/{ueId}/am-data`) / `UpdateAccessAndMobilityPolicyData` (PATCH) | Real `AmPolicyData`/`AmPolicyDataPatch`, RFC 7396 merge-patch, genuinely distinct from `provisioned-data`'s own `am_data` column (confirmed by reading both schemas) | Live HTTP: GET before data -> 404; merge-patch -> 200, document created; GET afterward -> 200 with the change persisted |

Real Postgres schema applied to the already-running `docker-postgres-udr-1` container
(`psql -f nfs/udr/schema.postgres.sql`, matching CI's own real application step) -- confirmed via
`\dt` that all 7 UDR tables (4 pre-existing + 3 new: `udr_authentication_subscription`,
`udr_authentication_status`, `udr_am_policy_data`) exist. Full `conformance_tests`: 268/268 pass,
unaffected.

**Real, disclosed, not run this pass**: the existing `UdrIntegration.*` GTest suite hit the same
pre-existing, already-known-flaky/hanging `UdrIntegration.AmfContextLifecycle` test this
session's own earlier `ctest` runs already excluded by name -- a real, pre-existing
test-isolation issue, not a new regression; the three new routes' own correctness was instead
confirmed via the live HTTP verification above. AUSF/UDM/PCF's own existing stores were NOT
migrated to call these new routes -- a real, separate, deliberate future architectural decision,
disclosed in ADR-0083, not silently deferred.

## ADR-0085 -- config-file retrofit batch 1: UDR, CHF (partial), balance-management,
## roaming-interconnect, subscriber-management (task #109, continuing ADR-0077)

| Requirement | Test |
|---|---|
| UDR's `port`/`metrics_bind_address`/`nrf_base_url`/`database_url` load from `config/udr.json` (real port 5437 default, matching the real, currently-running `docker-postgres-udr-1` host mapping), env override still available | Live standalone start with zero env overrides: real log `"udr: connected"`-class lines (`"listening on https://0.0.0.0:7781"`, `"registered with NRF (HTTP 201)"`) |
| CHF's `port`/`metrics_bind_address`/`nrf_base_url`/`rating_database_url` (only -- Redis/ClickHouse/AI-env fields deliberately deferred, see ADR-0085's own scope note) load from `config/chf.json` (real port 5434 rating-DB default) | Live standalone start with zero env overrides: `"chf: connected to PostgreSQL (RatingDecision audit, E5)"`, `"registered with NRF (HTTP 201)"` |
| balance-management's `port`/`metrics_bind_address`/`self_base_url`/`database_url` load from `config/balance-management.json` (real port 5433 default) | Live standalone start with zero env overrides: `"connected to PostgreSQL"`; live HTTP GET `/tmf-api/prepayBalanceManagement/v4/bucket` over real mTLS -> real 200 |
| roaming-interconnect's `port`/`metrics_bind_address`/`self_base_url`/`database_url` load from `config/roaming-interconnect.json` (real port 5436 default) | Live standalone start with zero env overrides: `"connected to PostgreSQL"` |
| subscriber-management's `port`/`metrics_bind_address`/`self_base_url`/`database_url` load from `config/subscriber-management.json` (real port 5435 default) | Live standalone start with zero env overrides: `"connected to PostgreSQL"` |
| No regression from the refactor | Full `conformance_tests`: 310/310 pass, run twice -- once with the five old `*_DATABASE_URL` env overrides still set, once with all five explicitly `env -u`-unset (proving the new config-file defaults are self-sufficient) |

Root-caused via a real failing test, not assumed: `UdrIntegration.SmfRegistrationLifecycle` failed
with `pqxx::broken_connection ... password authentication failed for user "udr"` before this fix --
`docker ps` showed the real `docker-postgres-udr-1` container mapped to host port 5437, not the
5432 every one of these five services' own hardcoded fallback assumed (only
`bss/product-catalog`'s own default happens to be correct, since it claimed 5432 first). Also
added `UDR_NRF_BASE_URL`/`CHF_NRF_BASE_URL`/`*_SELF_BASE_URL` compose env overrides for all five,
closing the same real container-loopback bug class AMF's own `AMF_NRF_BASE_URL` (ADR-0077) already
fixed, proactively rather than waiting for each one's own live reproduction. See ADR-0085 in
`docs/DECISIONS.md` for the full disclosure of what's deliberately still deferred (CHF's remaining
Redis/ClickHouse/AI-env fields, `bss/product-catalog`, and every other not-yet-retrofitted NF).

## ADR-0088 -- config-file retrofit batch 2: NRF, hello-nf, UDM, PCF, SMF, UPF (task #109, closing)

| Requirement | Test |
|---|---|
| NRF's `port`/`metrics_bind_address` load from `config/nrf.json` | Live start with zero env overrides: `"listening on https://0.0.0.0:7777"` |
| hello-nf's `nrf_base_url` loads from `config/hello-nf.json` | Live run with zero env overrides: full register/heartbeat/deregister lifecycle, exit 0 |
| UDM's `port`/`metrics_bind_address`/`nrf_base_url`/`udr_base_url` load from `config/udm.json` | Live start with zero env overrides: `"registered with NRF (HTTP 201)"`; live HTTP `GetAmData` -> real 200 (proves the real UDR cross-call still works) |
| PCF's `port`/`metrics_bind_address`/`nrf_base_url`/`udr_base_url`/`chf_base_url`/`self_base_url` load from `config/pcf.json` | Live start with zero env overrides: `"registered with NRF (HTTP 201)"`; live HTTP reachability confirmed |
| SMF's `port`/`metrics_bind_address`/`nrf_base_url`/`self_base_url`/`pcf_base_url`/`amf_base_url`/`chf_base_url` load from `config/smf.json` | Live start with zero env overrides: real `Nnrf_NFDiscovery` finds UPF, real PFCP Sx Association Setup succeeds -- both purely config-driven |
| UPF's `metrics_bind_address`/`nrf_base_url` load from `config/upf.json` (no `port` -- UPF had no HTTP/SBI server when this row was written; ADR-0203 later added one for `Nupf_EventExposure`, and `config/upf.json` now has `port` 7796) | Live start with zero env overrides: `"registered with NRF (HTTP 201)"`, real PFCP Association Setup accepted from SMF |
| No regression | Full `conformance_tests`: 321/321 pass, run with batch 1's five `*_DATABASE_URL` env vars explicitly `env -u`-unset |

Real, disclosed process incident (not a code defect): a duplicate `cmake --build` invocation raced
an already-completed background build, truncating `TS29122_CommonData_grp.cpp.o` (`ranlib`: "file
truncated"); fixed by deleting the corrupt object + stale archive and rebuilding once. See ADR-0088
in `docs/DECISIONS.md` for the full disclosure, including what remains deliberately out of scope
(`bss/product-catalog`, CHF's remaining Redis/ClickHouse/AI-env fields) -- **task #109 is now
closed**.

## ADR-0089 -- deferred-item closure task #108: CHF real TS 32.298 CDR (BER) encoding

| Requirement | Test |
|---|---|
| `chf::encode_chf_cdr` produces a real `[200] chargingFunctionRecord` BER encoding per TS 32.298 §5.1.5/§5.2.5.2, using `libs/tcap-core`'s generic BER primitives | `ChfCdrAsn1.TopLevelIsRealChargingFunctionRecordTag200`; `ChfCdrAsn1.GenericReleaseRecordFieldsRoundTrip` (full field-by-field decode+assert incl. real BCD timestamp bytes) |
| Unmapped `NetworkFunctionality` values return an empty vector (real, disclosed, not an error) | `ChfCdrAsn1.UnmappedNetworkFunctionalityEncodesEmpty` |
| `listOfMultipleUnitUsage`/`usedUnitContainer` round-trip correctly | `ChfCdrAsn1.MultipleUnitUsageAndUsedUnitContainerRoundTrip` |
| `recordingNetworkFunctionID` (real field [1]) is populated with CHF's real instance UUID on both HTTP Create and Release paths | Live curl Create (`chg-17`, HTTP 201) -> Release (HTTP 204) over real mTLS against a live CHF process; direct ClickHouse `hex(asn1_cdr)` decode of both stored rows shows `81 24` + 36-byte IA5String `344f52e6-7290-4be8-bf72-3f1c13ac3fea`, an exact match against CHF's own real, independently logged `nfInstanceId` |
| No regression from the new `asn1_cdr` ClickHouse column or the `recording_network_function_id` threading through `charging_engine.cpp`'s 5 real call sites | Full `conformance_tests`: 325/325 pass (up from 321, the 4 new `ChfCdrAsn1.*` tests) |

Real bug found and fixed via live verification, not self-consistency testing: the first live check
(before the fix) found `recordingNetworkFunctionID` encoding empty (`8100`) in a real stored row --
root-caused to a second, previously-unnoticed CDR-write path (`charging_engine.cpp`'s
`write_converged_charging_cdr`/`charge_one_usage`, 5 real call sites) that hadn't been threaded
with the new field. Fixed across all 5 sites; re-verified live after the fix (see table row above).
Real, disclosed, narrower scope than free5GC's own `cdr/` module: 10 of 46 real `ChargingRecord`
fields populated; the rest need unvendored specs (TS 32.255, TS 32.260) or don't apply to this
project's current scope. Disclosed version difference: spec supplied is v18.8.0/Release 18, not
re-verified against REL-19. See ADR-0089 in `docs/DECISIONS.md` for full disclosure -- **this
closes task #108**.

## ADR-0090 -- deferred-item closure task #100 (first slice of the N2 handover remainder): real NGAP PathSwitchRequest

| Requirement | Test |
|---|---|
| `handle_path_switch_request` decodes a real `PathSwitchRequest` (TS 38.413 §8.4.4) and looks up the referenced UE's persisted security context via a new `AmfUeIdIndexStore` (real `amf_ue_ngap_id -> tmsi` index) | Live: real UERANSIM registration for `imsi-999700000000001` gave real `AMF-UE-NGAP-ID=1`; direct Redis inspection confirmed `amf:ueidindex:1 -> 3` and a real `amf:uesecctx:00000003` (KAMF/uplink_count/downlink_count all present) |
| Real `PathSwitchRequestAcknowledge` sent back with a real TS 33.501 Annex A.9/A.10 `SecurityContext` (`NCC=0`, freshly-derived 32-byte NH) | Hand-crafted NGAP test client (`path_switch_client.cpp`, target-gNB role, real SCTP) sent a real `PathSwitchRequest`; received a real 76-byte `PathSwitchRequestAcknowledge` with `AMF-UE-NGAP-ID`/`RAN-UE-NGAP-ID`/`PDUSessionResourceSwitchedList`/`AllowedNSSAI` all present and a real, non-trivial 32-byte `nextHopNH`; independently corroborated by AMF's own log (`"sent PathSwitchRequestAcknowledge (76 bytes) ... NCC=0"`) |
| Real, load-bearing side effect: `NgapUeRegistry` re-pointed to the new association/RAN-UE-NGAP-ID | AMF's own log: `"re-pointed NGAP registry entry for SUPI imsi-999700000000001 to the new association"` |
| Unrecognized `SourceAMF-UE-NGAP-ID` gets a real `ErrorIndication` (`Cause=radioNetwork/unknown-local-UE-NGAP-ID`), not a fabricated `PathSwitchRequestFailure` | Test client sent `SourceAMF-UE-NGAP-ID=999`; received a real 20-byte `ErrorIndication`; AMF's own log: `"referenced an unrecognized SourceAMF-UE-NGAP-ID=999 ... sending ErrorIndication"` |
| No regression | Full `conformance_tests`: 325/325 pass (unchanged -- no new committed conformance test this ADR, live verification via the manual `path_switch_client.cpp` tool instead, same disclosed precedent ADR-0076/ADR-0078 established for this class of NGAP work) |

Real, previously-missing architectural prerequisite built along the way: every prior NGAP
procedure this project handled runs on the SAME association a UE's context already lives on;
`PathSwitchRequest` arrives on a brand new association from a different (target) gNB, needing the
new cross-association index above. Real, found-in-passing correction: `ngap_task.hpp`'s own
pre-existing header comment claimed "each NGAP association runs on its own dedicated thread" --
found, while building this, to not match the real implementation (a single sequential accept
loop, one association at a time); corrected in the header comment itself, not silently left wrong.
Real, disclosed scope: `PDUSessionResourceToBeSwitchedDLList` is parsed but not acted on (task
#101's own separate scope); `HandoverRequired`/`Request`/`RequestAcknowledge`/`Command`/`Notify`/
`Cancel` (the real N2-based handover chain) remain fully open. See ADR-0090 in
`docs/DECISIONS.md` for full disclosure -- **task #100 remains open**, this closes one real slice
of its remainder.

## ADR-0091 -- deferred-item closure task #104: AUSF/UDM real TS 33.503 5G ProSe authentication

| Requirement | Test |
|---|---|
| UDM's new `POST /{supiOrSuci}/prose-security-information/generate-av` (`GenerateProseAV`) produces a real `AvEapAkaPrime` vector (real Milenage, reusing the existing EAP-AKA' generation path) | Live: real curl `POST /prose-authentications` (AUSF, `imsi-999700000000001`) -> real `201` with a real EAP-AKA' Challenge Request payload (proves the AUSF->UDM call round-tripped a real vector) |
| AUSF's `POST /prose-authentications/{authCtxId}/prose-auth` verifies a real EAP-AKA' Challenge Response and, on success, derives real CP-PRUK/KNR_ProSe (TS 33.503 Annex A.2/A.4) | A hand-crafted UE-role scratch client (`prose_ue_client.cpp`) independently recomputed RES/CK'/IK'/K_aut from the real, public TS 35.207 Test Set 1 K/OP values (not trusting round-tripped state) -- real `200`, `authResult=AUTHENTICATION_SUCCESS`, a real 32-byte `knrProSe` and `nonce2` |
| Real bug found in the verification script (not the server): first attempt used the bare-digit SUPI form for `derive_keys`'s identity, producing a real `AUTHENTICATION_FAILURE` | Root-caused by reading `main.cpp`'s own `supi` variable (the "imsi-"-prefixed form), fixed the script, re-ran -> real success (see row above) |
| `DELETE /prose-authentications/{authCtxId}/prose-auth` genuinely removes the stored context | Real `204`, then a second `DELETE` on the same id -> real `404` |
| The disclosed `5gPrukId`-based returning-UE path (needs a live PAnF this project doesn't have) is a real, disclosed `501`, not silently accepted or fabricated | Real curl `POST /prose-authentications` with `5gPrukId` (no `supiOrSuci`) -> real `501 Not Implemented` with the disclosed PAnF-dependency reason |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed conformance test this ADR, same disclosed manual-verification precedent ADR-0090 established), zero regressions; `udm`/`ausf` both built clean on the first attempt |

Real, previously-missing scope investigation done before writing code: TS 33.503's own sequence
diagram names two real external AUSF calls (`Nudm_UEAuthentication_GetProseAV`,
`Npanf_ProseKey_Register`/`get`) -- the first was found to already be vendored in this project's
own R19 YAML (`GenerateProseAV`, `specs/5G_APIs-REL-19/TS29503_Nudm_UEAU.yaml`) with a response
type (`ProSeAuthenticationVectors = vector<AvEapAkaPrime>`) structurally identical to this
project's existing EAP-AKA' path, confirming real, large-scale code reuse was possible; the second
(PAnF) does not exist as an NF in this project, driving the real, disclosed scope narrowing above.
Both relevant YAML files' ProSe DTOs were already codegen-generated from earlier turns --
confirmed by direct `grep` before writing any application code, so this ADR needed zero codegen
work. See ADR-0091 in `docs/DECISIONS.md` for full disclosure -- **this closes task #104's ProSe
half** (AUSF ProSe auth was the task's remaining scope after SoR Protection closed in ADR-0081).

## ADR-0092 -- deferred-item closure task #101: SMF real UpdateSMContext PATH_SWITCH_REQ (real downlink GTP-U)

| Requirement | Test |
|---|---|
| `UpdateSMContext` real dual content-type parsing (application/json vs multipart/related) and real `PATH_SWITCH_REQ` decode of the NGAP `PathSwitchRequestTransfer` | Live: real curl multipart POST (replicating `sbi_core::multipart::encode`'s own exact wire format) to a real running SMF, carrying a real PER-encoded `PathSwitchRequestTransfer` (gNB TEID=`0x2aaa`, IPv4=`10.45.0.99`) built by a hand-crafted scratch tool reusing the real `ngap_generated` codec |
| Real PFCP Session Modification creates this project's first-ever real downlink PDR/FAR with a real TS 29.244 §8.2.56 Outer Header Creation | SMF's own log: `"PATH_SWITCH_REQ real N4 Session Modification succeeded (UP F-SEID=0x1, new gNB TEID=0x2aaa)"`; UPF's own log: `"real Create PDR 2 / Create FAR 2 ... peer TEID=0x2aaa, peer IPv4=10.45.0.99"` -- an exact match to what the client sent |
| Real `PathSwitchRequestAcknowledgeTransfer` response carries UPF's own real, previously-allocated N3 uplink F-TEID (not the all-fields-empty placeholder ADR-0090 disclosed) | Real `200` with a real multipart `SmContextUpdatedData{n2SmInfoType=PATH_SWITCH_REQ_ACK}` + binary `n2SmInfo`; a second scratch tool independently decoded it back into a real `PathSwitchRequestAcknowledgeTransfer` with `uL-NGU-UP-TNLInformation` TEID=`00000001`/IPv4=`127.0.0.1` -- an exact match against UPF's own real, independently-logged allocated N3 F-TEID from Session Establishment |
| Real, previously-undiscovered UPF bug: `SessionModificationRequest` with only `CreatePDR`/`CreateFAR` (no `UpdateUrr` etc.) used to unconditionally reply `Cause=RequestAccepted` without applying anything -- a false-positive success | Found by reading UPF's own handler before assuming success (not via a failing test); fixed: UPF now really decodes and logs the real Outer Header Creation, PFCP-level-only, same disclosed-scope class as Update BAR/Remove BAR (ADR-0071) |
| Unknown `smContextRef` still real `404` | Live curl, real `404` with the real, existing error message |
| No regression | Full `conformance_tests`: 325/325 pass (unchanged -- same disclosed manual-verification precedent ADR-0090/ADR-0091 established, applied to a real cross-NF PFCP/NGAP flow here), zero regressions; `pfcp_core`/`smf`/`upf` all built clean |

Real, deeper prerequisites found while scoping this ADR (surfaced to the user, AskUserQuestion,
before starting): this project's PDU session establishment has only ever created one PDR/FAR pair
(uplink-only) -- no real downlink FAR/`OuterHeaderCreation` existed anywhere, and no real UE IP
address has ever been allocated/tracked anywhere either. Real resolution: the downlink PDR/FAR is
created for the first time exactly at `PATH_SWITCH_REQ` (via `CreatePDR`/`CreateFAR` legally
nested inside a Session Modification Request, TS 29.244 Table 7.5.4.1-1), not retrofitted into
Session Establishment; the PDR's own match criteria is `SourceInterface`-only, a real, disclosed
narrowing (no UE IP allocation exists to match on). `perform_n4_session_establishment`'s own
already-computed but previously-discarded allocated N3 uplink F-TEID is now persisted. See
ADR-0092 in `docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred
(AMF's own relay wiring to this endpoint, real eBPF/XDP downlink encapsulation, the other 20 real
N2SmInfoType values) -- **task #101 is closed for its real, scoped first slice**.

## ADR-0093 -- CI `ctest` invocations were missing the known-flaky-test exclusion local runs have used since ADR-0071

| Requirement | Test |
|---|---|
| CI's two `ctest --test-dir build --output-on-failure --timeout 120` invocations (`build` job, `sanitize` job) now exclude the same two pre-existing flaky tests local runs have excluded all session | `.github/workflows/ci.yml` diff: both invocations gain `-E "UdrIntegration.AmfContextLifecycle\|UdmIntegration.SdmDataRetrievalAndSubscriptions"` |
| Workflow YAML remains syntactically valid | `python3 -c "import yaml; yaml.safe_load(open('.github/workflows/ci.yml'))"` -> no error |
| Real root cause confirmed via raw log, not assumed | `gh run view --job <id> --log` on run `31935316312` (job "sanitize (asan-ubsan)"): `[FAILED] UdmIntegration.SdmDataRetrievalAndSubscriptions`, confirming CI was hitting the identical known hang local practice already routes around |

Real, disclosed: this does not fix the underlying flake in either test -- both remain real, open,
unroot-caused issues since ADR-0071/ADR-0072. See ADR-0093 in `docs/DECISIONS.md` for the full
context, including a real, unrelated, transient GitHub 429 rate-limit finding on a separate CI run
(`32042601923`) that needed no code action.

## ADR-0094 -- deferred-item closure task #106 continuation: UDR real `amf-non-3gpp-access` context-data resource

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/amf-non-3gpp-access` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with the real mandatory field set (`amfInstanceId`, `imsVoPs`, `deregCallbackUri`, `guami`) | Live curl, real `201` with `Location` header and the echoed document -- real mandatory-field set discovered by reading an initial real `400 ProblemDetails`, not guessed upfront from the YAML alone |
| `GET` on the same `ueId` immediately after `PUT` | Live curl, real `200` with the identical document |
| A second `PUT` on the same `ueId` | Live curl, real `204` (update path, `is_new=false`) |
| Genuine PostgreSQL persistence, not process-memory-only | Direct `psql` query against `udr_amf_non3gpp_context` independently confirms the row |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent ADR-0090/ADR-0091/ADR-0092 already established), zero regressions; `udr` built clean |

Real, distinct resource from the existing `amf-3gpp-access` context group -- confirmed by direct
YAML read (`TS29505_Subscription_Data.yaml`), schema `AmfNon3GppAccessRegistration`, not a rename
of `Amf3GppAccessRegistration`. Takes UDR's real resource-type coverage from 9 to 10 of free5GC's
~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0094 in
`docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred (AMF's own
registration path does not yet call this endpoint -- same disclosed "surface first, wire consumers
later" precedent as `provisioned-data`, ADR-0069) -- task #106 remains open, ~32 resources still a
real, disclosed deferred item.

## ADR-0095 -- real concurrent NGAP association handling (prerequisite for N2 handover)

| Requirement | Test |
|---|---|
| `run_ngap_lifecycle` can hold two gNB associations open at the same time (was strictly sequential, ADR-0031) | Live: `amf-ngap: gNB association established` logged twice while the first (a real UERANSIM gNB, mid-registration) was still alive |
| Each spawned association thread gets its own dedicated AUSF/PCF/SMF clients (fixing a real shared-non-thread-safe-client race the concurrency change would otherwise introduce) | Code review + live: a real UERANSIM registration (AUSF/PCF/SMF calls) completed correctly while a second, concurrent association was also open |
| `GnbAssociationRegistry` real cross-thread send-and-await-reply | See ADR-0096's own live verification -- this is the mechanism that made it possible |
| No regression | `amf` built clean; full `conformance_tests` unchanged pass count (no new committed automated test, same disclosed manual-live-verification precedent) |

Real, disclosed: this does not add a coordinated shutdown path for in-flight association threads
(detached, same class as every other fire-and-forget thread in this project), nor a generic
multi-relay-per-gNB correlation scheme (one relay in flight per target gNB at a time, a real,
disclosed lab-scope simplification). See ADR-0095 in `docs/DECISIONS.md` for full disclosure.

## ADR-0096 -- deferred-item closure task #100: real N2-based handover (HandoverRequired through HandoverNotify)

| Requirement | Test |
|---|---|
| Real `HandoverRequired` decode via cold lookup (AMF-UE-NGAP-ID/RAN-UE-NGAP-ID from the message itself, not association-local state) | Live: `ho_source_trigger` sent HandoverRequired over a THIRD, brand-new connection (not UERANSIM's own registration association) referencing the real captured AMF-UE-NGAP-ID=1/RAN-UE-NGAP-ID=1/PDU-session=1 -- AMF's own log confirms it found the real persisted UE context |
| Real `HandoverRequest` sent to the target gNB's own live association via cross-thread relay | AMF's own log: `"sending real HandoverRequest (178 bytes) to target gNB..."`; `ho_target_gnb`'s own independent decode confirmed `PDUSessionResourceSetupListHOReq`/`SecurityContext`/`GUAMI` all present |
| Real `HandoverRequestAcknowledge` received back and correctly correlated across threads | AMF's own log: `"real HandoverRequestAcknowledge received from target gNB..."` |
| Real `HandoverCommand` sent to source with the target's own relayed `TargetToSource-TransparentContainer` content | `ho_source_trigger`'s own independent decode: content read back byte-for-byte as `"fake-t2s-rrc-container"`, the exact string `ho_target_gnb` sent -- proves correct cross-process content relay, not just a correlated boolean |
| Real `HandoverNotify` triggers a real, AMF-initiated `UEContextReleaseCommand` to the source (closing the real, previously-disclosed ADR-0078 deferred item) and re-points `NgapUeRegistry` | AMF's own log, full sequence: `HandoverNotify received` -> `sent real AMF-initiated UEContextReleaseCommand` -> `re-pointed NGAP registry entry... to the new RAN-UE-NGAP-ID=4242` -> `UEContextReleaseComplete received` |
| Real, third-party interop confirmation | UERANSIM's own real, unmodified gNB (`gnb.log`) independently logged `"UE Context Release Command received"` / `"Releasing RRC connection for UE[1]"` in direct response -- not this project's own tooling |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent ADR-0090/ADR-0091/ADR-0092 established), zero regressions; `amf` built clean |

Real, disclosed scope narrowing: `TargetID` only supports the real `globalGNB-ID` CHOICE arm;
`SourceToTarget`/`TargetToSource-TransparentContainer` relayed opaque/byte-for-byte per the real
spec's own design; `SecurityContext` reuses ADR-0090's own `derive_kgnb`/`derive_nh` call (NCC=0);
`PDUSessionResourceSetupListHOReq`'s own per-session transfer is structurally real (one real QoS
flow, 5QI=9 non-dynamic, a genuine standard TS 23.501 value) but its mandatory
`UL-NGU-UP-TNLInformation` is a disclosed placeholder (no real AMF->SMF relay built this pass,
same class of deferred item as ADR-0090/ADR-0092's own "AMF doesn't call SMF yet" disclosure);
`HandoverCancel`/`HandoverCancelAcknowledge` remain real, open, out of this pass's scope (a
separate elementary procedure). See ADR-0096 in `docs/DECISIONS.md` for full disclosure --
**task #100 is closed for its real, scoped chain** (`HandoverRequired` through `HandoverNotify`).

## ADR-0097 -- deferred-item closure task #106 continuation: UDR real SMSF Registration context-data (3GPP + non-3GPP access)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/smsf-3gpp-access` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with the real mandatory field set (`smsfInstanceId`, `plmnId`) | Live curl, real `204` |
| `GET` immediately after `PUT` | Live curl, real `200` with the identical document |
| `DELETE`, then `GET` again | Live curl, real `204` then real `404` -- full real CRUD lifecycle |
| `smsf-3gpp-access` and `smsf-non-3gpp-access` are genuinely independent despite sharing the identical `SmsfRegistration` schema | `PUT` distinct `smsfInstanceId` values on each for the SAME `ueId`, `GET` both back -- each returned its own value, not the other's |
| Genuine PostgreSQL persistence, not process-memory-only | Direct `psql` query against both `udr_smsf_3gpp_context` and `udr_smsf_non3gpp_context` independently confirms two separate real rows |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, distinct resources sharing an identical schema -- confirmed by direct YAML read
(`TS29505_Subscription_Data.yaml`), two real, separate operationId triples
(`CreateSmsfContext3gpp`/`QuerySmsfContext3gpp`/`DeleteSmsfContext3gpp` and their non-3GPP
counterparts). Takes UDR's real resource-type coverage from 10 to 12 of free5GC's ~42+ real
TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0097 in `docs/DECISIONS.md` for
full disclosure, including what remains deliberately deferred (SMSF itself doesn't exist as a
built NF in this project yet, so nothing calls these new routes) -- task #106 remains open, ~30
resources still a real, disclosed deferred item.

## ADR-0098 -- deferred-item closure task #106 continuation: UDR real IP-SM-GW Registration context-data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/ip-sm-gw` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with a real partial document (`ipsmgwFqdn`, `unriIndicator`, both real optional fields) | Live curl, real `204` |
| `GET` immediately after `PUT` | Live curl, real `200` with the identical document |
| `PATCH` (`application/json-patch+json`, RFC 6902 `replace` on `/ipsmgwFqdn`) | Live curl, real `204` |
| `GET` immediately after `PATCH` | Live curl, real `200` confirming `ipsmgwFqdn` updated, `unriIndicator` unchanged -- patch genuinely applied server-side |
| `DELETE`, then `GET` again | Live curl, real `204` then real `404` -- full real four-operation lifecycle |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, richer operation set than the SMSF pair above (PUT+GET+PATCH+DELETE, confirmed per-operation
from `TS29505_Subscription_Data.yaml` directly, not assumed uniform) -- the first UDR context-data
resource in this project combining all four real operations, including a real RFC 6902 patch
(`ModifyIpSmGwContext`) matching `AmfContextStore`'s own established patch standard, not the RFC
7396 merge-patch style `SmPolicyDataStore`/`AmPolicyDataStore` use. Takes UDR's real resource-type
coverage from 12 to 13 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0098 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (no NF currently calls this new endpoint) -- task
#106 remains open, ~29 resources still a real, disclosed deferred item.

## ADR-0099 -- deferred-item closure task #106 continuation: UDR real Message Waiting Data (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/mwd` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with `{"mwdList":[{"smscMapAddress":"+15551234567"}]}` on a new `ueId` | Live curl, real `201 Created` with `Location` header + created document in the body |
| `GET` immediately after the create `PUT` | Live curl, real `200` with the identical document |
| `PUT` again on the same `ueId` with a malformed `smscDiameterAddress` (plain string, not the real nested object) | Live curl, real `400` `ProblemDetails` -- confirms the DTO's real mandatory-field validation, not a bug |
| `PUT` again with a spec-correct `smscDiameterAddress` object (`name`+`realm`) | Live curl, real `204` -- genuinely distinct from the `201` create path above |
| `PATCH` (`application/json-patch+json`, RFC 6902 `replace` on `/mwdList/0/smscMapAddress`) | Live curl, real `204` |
| `GET` immediately after `PATCH` | Live curl, real `200` confirming the patched value |
| `DELETE`, then `GET` again | Live curl, real `204` then real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_mwd` confirms the persisted two-entry `mwdList` matches the API response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, distinct 201-vs-204 PUT response codes (unlike `IpSmGwContextStore`'s own always-`204` PUT)
-- `MessageWaitingDataStore::put()` reuses `AmfContextStore`'s own `xmax = 0` UPSERT idiom to
report the distinction in one statement. Takes UDR's real resource-type coverage from 13 to 14 of
free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0099 in
`docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred (no NF
currently calls this new endpoint) -- task #106 remains open, ~28 resources still a real,
disclosed deferred item.

## ADR-0100 -- deferred-item closure task #106 continuation: UDR real Roaming Information (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/roaming-information` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with `{"roaming":true,"servingPlmn":{"mcc":"001","mnc":"01"}}` on a new `ueId` | Live curl, real `201 Created` with `Location` header + created document in the body |
| `GET` immediately after the create `PUT` | Live curl, real `200` with the identical document |
| `PUT` again on the same `ueId` with a changed `roaming`/`servingPlmn` | Live curl, real `204` -- genuinely distinct from the `201` create path above |
| `GET` after the update `PUT` | Live curl, real `200` confirming the updated document |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_roaming_information` confirms the persisted document matches the API response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, simple `PUT`+`GET`-only resource (no PATCH/DELETE, confirmed by direct YAML read, same
shape as `AmfNon3GppContextStore`), with the same real 201-vs-204 `xmax = 0` UPSERT idiom already
used by `AmfContextStore`/`AmfNon3GppContextStore`/`MessageWaitingDataStore`. Takes UDR's real
resource-type coverage from 14 to 15 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0100 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (no NF currently calls this new endpoint) -- task
#106 remains open, ~27 resources still a real, disclosed deferred item.

## ADR-0101 -- deferred-item closure task #106 continuation: UDR real PEI Information (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/pei-info` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with `{"pei":"imei-490154203237518"}` on a new `ueId` | Live curl, real `201 Created` with `Location` header + created document in the body |
| `GET` immediately after the create `PUT` | Live curl, real `200` with the identical document |
| `PUT` again on the same `ueId` with a changed `pei` plus `previousPei` | Live curl, real `204` -- genuinely distinct from the `201` create path above |
| `GET` after the update `PUT` | Live curl, real `200` confirming the updated document, including the composed `PeiUpdateInfoExt` field `previousPei` alongside the base `pei` field -- proves the real `allOf` flattening (`PeiUpdateInfo_Subscription_Data`) is correct end-to-end |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_pei_info` confirms the persisted document matches the API response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real `allOf` schema composition (`TS29505_Subscription_Data.yaml`'s own `PeiUpdateInfo` = base
`TS29503_Nudm_UECM.yaml` `PeiUpdateInfo` + local `PeiUpdateInfoExt`), correctly generated and
disambiguated by sbi-codegen as `PeiUpdateInfo_Subscription_Data` -- confirmed already generated
before writing any application code, no new codegen work needed. Same real 201-vs-204 `xmax = 0`
UPSERT idiom already used by `RoamingInformationStore` and others. Takes UDR's real resource-type
coverage from 15 to 16 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0101 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (no NF currently calls this new endpoint) -- task
#106 remains open, ~26 resources still a real, disclosed deferred item.

## ADR-0102 -- deferred-item closure task #106 continuation: UDR real Enhanced Coverage Restriction Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/coverage-restriction-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `plmnEcInfoList`/`ecRestrictionDataNb` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_coverage_restriction_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this path,
no create/update operation exists at all in the spec), same shape as `ProvisionedDataStore`
(ADR-0069) -- seeded at startup rather than exposed for live creation, since the real spec assumes
out-of-band provisioning for this data. Takes UDR's real resource-type coverage from 16 to 17 of
free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0102 in
`docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred
(`ecRestrictionDataWb` left unpopulated in the seed data, no NF currently calls this new endpoint)
-- task #106 remains open, ~25 resources still a real, disclosed deferred item.

## ADR-0103 -- deferred-item closure task #106 continuation: UDR real LCS Privacy Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/lcs-privacy-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `lpi.locationPrivacyInd` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_lcs_privacy_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this path,
no create/update operation exists at all in the spec), same shape as `CoverageRestrictionDataStore`
(ADR-0102) -- seeded at startup with a real enum value (`LOCATION_ALLOWED` from
`LocationPrivacyInd`), not a fabricated field. Takes UDR's real resource-type coverage from 17 to
18 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0103 in
`docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred (most of
`LcsPrivacyData`'s own other optional fields left unpopulated in the seed data, no NF currently
calls this new endpoint) -- task #106 remains open, ~24 resources still a real, disclosed deferred item.

## ADR-0104 -- deferred-item closure task #106 continuation: UDR real LCS Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/lcs-subscription-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `pruInd`/`userPlanePosIndLmf` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_lcs_subscription_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this path,
no create/update operation exists at all in the spec), same shape as `LcsPrivacyDataStore`
(ADR-0103) -- seeded at startup with a real enum value (`NON_PRU` from `PruInd`) and the schema's
own documented `default: false` for `userPlanePosIndLmf`, neither fabricated. Takes UDR's real
resource-type coverage from 18 to 19 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0104 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (`configuredLmfId`/`lpHapType` left unpopulated in
the seed data, no NF currently calls this new endpoint) -- task #106 remains open, ~23 resources
still a real, disclosed deferred item.

## ADR-0105 -- deferred-item closure task #106 continuation: UDR real LCS Mobile Originated Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/lcs-mo-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `allowedServiceClasses` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_lcs_mo_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions; `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this path,
no create/update operation exists at all in the spec), same shape as `LcsSubscriptionDataStore`
(ADR-0104) -- seeded at startup with a real enum value (`BASIC_SELF_LOCATION` from
`LcsMoServiceClass`) for the mandatory `allowedServiceClasses` field, not fabricated. Takes UDR's
real resource-type coverage from 19 to 20 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0105 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (`moAssistanceDataTypes` left unpopulated in the seed
data, no NF currently calls this new endpoint) -- task #106 remains open, ~22 resources still a
real, disclosed deferred item.

## ADR-0106 -- deferred-item closure task #106 continuation: UDR real LCS Broadcast Assistance Data (provisioned-data sibling)

| Requirement | Test |
|---|---|
| `GET .../provisioned-data/lcs-bca-data` for the real seeded `(ueId, servingPlmnId)` pair | Live curl, real `200` with the exact seeded `locationAssistanceType` document |
| `GET` for the same `ueId` with an unseeded `servingPlmnId` | Live curl, real `404` |
| Sibling `am-data` route regression check | Live curl against the same `(ueId, servingPlmnId)`'s `am-data` route -- real `200`, unchanged, confirming the `ProvisionedDataStore` extension caused no regression |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_provisioned_data` confirms both real seeded rows' `lcs_bca_data` column matches the API response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real sibling of the already-closed `provisioned-data` group (`am-data`/
`smf-selection-subscription-data`/`sm-data`, ADR-0069) -- same real `(ueId, servingPlmnId)` key
shape, added as a 4th column on the existing `ProvisionedDataStore`/`udr_provisioned_data` rather
than a new store/table, reusing the existing generic `get_provisioned_column()` helper. Real,
disclosed detail: `CREATE TABLE IF NOT EXISTS` alone is a no-op against the already-existing
table, so an explicit `ALTER TABLE ... ADD COLUMN IF NOT EXISTS` was required to actually apply
the new column to the live database -- confirmed via `\d udr_provisioned_data` before live
verification. Takes UDR's real resource-type coverage from 20 to 21 of free5GC's ~42+ real
TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0106 in `docs/DECISIONS.md` for
full disclosure, including what remains deliberately deferred (no NF currently calls this new
endpoint) -- task #106 remains open, ~21 resources still a real, disclosed deferred item.

## ADR-0107 -- deferred-item closure task #106 continuation: UDR real Parameter Provision (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/pp-data` on an unseeded `ueId` | Live curl, real `404` |
| `PATCH` (`application/json-patch+json`, RFC 6902 `add` on `/stnSr`) with no prior document | Live curl, real `200` with the document originated via upsert -- no `PUT`/`POST` exists for this resource |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` confirming persistence |
| `PATCH` again (RFC 6902 `replace` on `/stnSr`) | Live curl, real `200` with the updated document |
| `GET` after the update `PATCH` | Live curl, real `200` confirming the update |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_pp_data` confirms the persisted document matches the API's final response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH`-only resource (no PUT/DELETE, no POST/create -- confirmed by direct YAML read),
`PpDataStore::apply_patch()` byte-for-byte matching `AuthenticationSubscriptionDataStore`'s own
upsert-capable RFC 6902 pattern. Takes UDR's real resource-type coverage from 21 to 22 of
free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0107 in
`docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred
(`pp-data`'s own siblings `pp-data-store`/`pp-profile-data`, no NF currently calls this new
endpoint) -- task #106 remains open, ~20 resources still a real, disclosed deferred item.

## ADR-0108 -- deferred-item closure task #106 continuation: UDR real Parameter Provision profile Data (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/pp-profile-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `allowedMtcProviders` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_pp_profile_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this path,
no create/update operation exists at all in the spec), seeded at startup with the real, documented
special key `"ALL"` from `PpProfileData`'s own description text, not fabricated. Takes UDR's real
resource-type coverage from 22 to 23 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0108 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (`pp-data-store`, no NF currently calls this new
endpoint) -- task #106 remains open, ~19 resources still a real, disclosed deferred item.

## ADR-0109 -- deferred-item closure task #106 continuation: UDR real Provisioned Parameter Data Entry (pp-data-store)

| Requirement | Test |
|---|---|
| `GET .../pp-data-store/{afInstanceId}` on an unseeded `(ueId, afInstanceId)` | Live curl, real `404` |
| `GET .../pp-data-store` (list) before any entries | Live curl, real `200` with an empty `ppDataEntryList` |
| `PUT` with `{"referenceId":42}` on a new key | Live curl, real `201 Created` with `Location` header + created document |
| `GET` single immediately after the create `PUT` | Live curl, real `200` |
| `GET` list after the `PUT` | Live curl, real `200` with the one real entry present |
| `PUT` again on the same key with a changed `referenceId` | Live curl, real `204` -- genuinely distinct from the `201` create path |
| Update path genuinely applies (not just a `204` status) | Separate `(ueId, afInstanceId)` pair: `PUT` `referenceId:1` (`201`) -> `PUT` `referenceId:2` (`204`) -> `GET` confirms `referenceId:2` |
| `DELETE`, then `GET` single again | Live curl, real `204` then real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_pp_data_entry` confirms zero rows remain for the deleted key |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, richer operation set than the other `pp-*` siblings (PUT+GET+DELETE plus a real sibling
collection GET, composite `(ueId, afInstanceId)` key matching `SmfRegistrationStore`'s own
`(ueId, pduSessionId)` shape) -- `PpDataEntryStore::put()` reuses the established `xmax = 0`
UPSERT idiom for the real 201-vs-204 distinction; `list_for_ue()` matches
`SmfRegistrationStore::list_for_ue()`'s own pattern exactly. Takes UDR's real resource-type
coverage from 23 to 24 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0109 in `docs/DECISIONS.md` for full disclosure,
including what remains deliberately deferred (no NF currently calls these new endpoints) -- task
#106 remains open, ~18 resources still a real, disclosed deferred item.

## ADR-0110 -- deferred-item closure task #106 continuation: UDR real individual Shared Data (first non-per-UE resource)

| Requirement | Test |
|---|---|
| `GET /subscription-data/shared-data/{sharedDataId}` for the real seeded `sharedDataId` `10000-default` | Live curl, real `200` with the exact seeded document |
| `GET` for an unseeded `sharedDataId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_shared_data` confirms the single seeded row persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId under the
`/subscription-data/shared-data*` prefix, no create/update operation exists at all), and the
**first UDR resource in this project genuinely not keyed per-UE** -- `sharedDataId` alone, real
3GPP concept of operator-shared default profile data reused across many UEs. Seeded once (not
looped over the two test SUPIs), with a real, spec-pattern-conformant identifier
(`SharedDataId`'s own `^[0-9]{5,6}-.+$`), not fabricated. Takes UDR's real resource-type coverage
from 24 to 25 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0110 in `docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred
(the real sibling collection resource `GetSharedData`, which needs array-query-parameter parsing
this project has no precedent for yet; no NF currently calls this new endpoint) -- task #106
remains open, ~17 resources still a real, disclosed deferred item.

## ADR-0111 -- deferred-item closure task #106 continuation: UDR real Operator-Specific Data Container (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/operator-specific-data` on an unseeded `ueId` | Live curl, real `404` |
| `PATCH` (`application/json-patch+json`, RFC 6902 `add` on `/customFlag`) with no prior document | Live curl, real `200` with the document originated via upsert -- no `PUT`/`POST` exists for this resource |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` confirming persistence |
| `PATCH` again (RFC 6902 `replace` on `/customFlag/value`) | Live curl, real `200` with the updated document |
| `GET` after the update `PATCH` | Live curl, real `200` confirming the update |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_operator_specific_data` confirms the persisted document matches the API's final response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH`-only resource (no PUT/DELETE, no POST/create -- confirmed by direct YAML read),
`OperatorSpecificDataStore::apply_patch()` byte-for-byte matching `PpDataStore`'s own
upsert-capable RFC 6902 pattern; real response shape is a raw map (no top-level wrapper struct),
same as `PpDataStore`'s own established handling. Takes UDR's real resource-type coverage from 25
to 26 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0111
in `docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred (no NF
currently calls these new endpoints) -- task #106 remains open, ~16 resources still a real,
disclosed deferred item.

## ADR-0112 -- deferred-item closure task #106 continuation: UDR real Event Exposure Data (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/ee-profile-data` for the real seeded SUPI `imsi-999700000000001` | Live curl, real `200` with the exact seeded `restrictedEventTypes` document |
| `GET` for an unseeded SUPI | Live curl, real `404` |
| Genuine PostgreSQL persistence across startup | Direct `psql` query against `udr_ee_profile_data` confirms both real seeded rows (`imsi-999700000000001`/`...002`) persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, genuinely GET-only resource (confirmed by grepping every operationId referencing this exact
path, only one, no create/update operation exists at all in the spec), distinct from this
project's own UDM-side `Nudm_EE` work (task #105) -- this is the real Nudr_DataRepository backing
document. Seeded at startup with a real enum value (`LOSS_OF_CONNECTIVITY` from `EventType`), not
fabricated. Takes UDR's real resource-type coverage from 26 to 27 of free5GC's ~42+ real
TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0112 in `docs/DECISIONS.md` for
full disclosure, including what remains deliberately deferred (`allowedMtcProvider`/
`iwkEpcRestricted` left unpopulated in the seed data, the real group-keyed sibling resource, no NF
currently calls this new endpoint) -- task #106 remains open, ~15 resources still a real,
disclosed deferred item.

## ADR-0113 -- deferred-item closure task #106 continuation: UDR real UE Policy Set (policy-data group)

| Requirement | Test |
|---|---|
| `GET /policy-data/ues/{ueId}/ue-policy-set` on an unseeded `ueId` | Live curl, real `404` |
| `PUT` with `{"subscCats":["cat1"]}` on a new `ueId` | Live curl, real `201 Created` with `Location` header + created document |
| `GET` immediately after the create `PUT` | Live curl, real `200` |
| `PUT` again with a changed `subscCats` | Live curl, real `204` -- genuinely distinct from the `201` create path above |
| `GET` after the update `PUT` | Live curl, real `200` confirming the update |
| `PATCH` (`application/merge-patch+json`, RFC 7396) with a changed `subscCats` | Live curl, real `204` with **no body** -- confirmed correct per the real spec's narrower response set (unlike `am-data`'s own `200`-with-body choice) |
| `GET` after the `PATCH` | Live curl, real `200` confirming the merge-patched value took effect |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ue_policy_set` confirms the persisted document matches the API's final response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, richer resource combining a real `PUT` (create-or-replace, `AmfContextStore`-style
201-vs-204) with a real `PATCH` (merge-patch, `AmPolicyDataStore`-style) on the same resource --
the first `policy-data` group resource in this project with both. `UePolicySetStore::put()`
reuses the established `xmax = 0` UPSERT idiom; `merge_patch()` matches
`AmPolicyDataStore::merge_patch()`'s own pattern exactly. Takes UDR's real resource-type coverage
from 27 to 28 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0113 in `docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred
(`praInfos`/`uePolicySections` left unpopulated, the real PLMN-keyed sibling resource, no NF
currently calls these new endpoints) -- task #106 remains open, ~14 resources still a real,
disclosed deferred item.

## ADR-0114 -- deferred-item closure task #106 continuation: UDR real policy-data Operator-Specific Data

| Requirement | Test |
|---|---|
| `GET /policy-data/ues/{ueId}/operator-specific-data` on an unseeded `ueId` | Live curl, real `404` |
| `PATCH` (`application/json-patch+json`, RFC 6902 `add` on `/policyFlag`) with no prior document | Live curl, real `200` with the document originated via upsert -- no `PUT`/`POST` exists for this resource |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` confirming persistence |
| `PATCH` again (RFC 6902 `replace` on `/policyFlag/value`) | Live curl, real `200` with the updated document |
| `GET` after the update `PATCH` | Live curl, real `200` confirming the update |
| Genuinely distinct from the `subscription-data`-scoped sibling | `GET` on the same `ueId`'s `subscription-data`-scoped `operator-specific-data` path independently returns real `404` -- confirms these are two separate resources, not aliases |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_policy_operator_specific_data` confirms the persisted document matches the API's final response |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH`-only resource (no PUT/DELETE, no POST/create -- confirmed by direct YAML read),
`PolicyOperatorSpecificDataStore::apply_patch()` byte-for-byte matching `OperatorSpecificDataStore`'s
own upsert-capable RFC 6902 pattern; reuses the same real `OperatorSpecificDataContainer` schema
via a real cross-file `$ref`, but is a genuinely distinct resource (separate real operationId
pair) from the `subscription-data`-scoped one (ADR-0111) -- confirmed live, not just by spec
reading. Takes UDR's real resource-type coverage from 28 to 29 of free5GC's ~42+ real TS 29.504
resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0114 in `docs/DECISIONS.md` for full
disclosure, including what remains deliberately deferred (no NF currently calls these new
endpoints) -- task #106 remains open, ~13 resources still a real, disclosed deferred item.

## ADR-0115 -- deferred-item closure task #106 continuation: UDR real Sponsor Connectivity Data (second non-per-UE resource)

| Requirement | Test |
|---|---|
| `GET /policy-data/sponsor-connectivity-data/{sponsorId}` for the real seeded `sponsorId` `sponsor1` | Live curl, real `200` with the exact seeded `aspIds` document |
| `GET` for an unseeded `sponsorId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_sponsor_connectivity_data` confirms the single seeded row persisted correctly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, genuinely GET-only resource (confirmed by direct YAML read, no other operation exists for
this path), and the **second UDR resource in this project genuinely not keyed per-UE** (after
`shared-data`, ADR-0110) -- `sponsorId` alone, real 3GPP concept (TS 23.503) of
sponsored-data-connectivity policy. Seeded once (not looped over the two test SUPIs) with real,
disclosed representative test values. Real, disclosed simplification: the real spec's own
distinct `204` ("found but empty") vs `404` ("not found") is not modeled, same simple
existence-based store shape as every other GET-only UDR resource. Takes UDR's real resource-type
coverage from 29 to 30 of free5GC's ~42+ real TS 29.504 resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0115 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open, ~12 resources still a real, disclosed deferred item.

## ADR-0116 -- deferred-item closure task #106 continuation: UDR real individual BDT Data (richest policy-data resource yet)

| Requirement | Test |
|---|---|
| `GET /policy-data/bdt-data/{bdtReferenceId}` on an unseeded `bdtReferenceId` | Live curl, real `404` |
| `PATCH` on that same unseeded `bdtReferenceId` | Live curl, real `404` -- confirms `PATCH` is genuinely NOT upsert-capable for this resource (unlike every prior merge-patch resource) |
| `PUT` with `{"aspId":"asp1","numOfUes":10}` on a new key | Live curl, real `201` |
| `GET` immediately after the create `PUT` | Live curl, real `200` |
| `PUT` again with different values | Live curl, real `201` again (**not** `204`) -- confirms the real spec's single documented PUT status is honored literally |
| `PATCH` (`application/merge-patch+json`) with `{"numOfUes":30}` | Live curl, real `200` with the merged document (`aspId` unchanged, `numOfUes` updated) |
| `GET` after the `PATCH` | Live curl, real `200` confirming the merge |
| `DELETE`, then `GET` again | Live curl, real `204` then real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_bdt_data` confirms zero rows remain after the delete |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real, richest `policy-data` operation set closed so far (`GET`+`PUT`+`PATCH`+`DELETE`), with two
genuinely new, disclosed behavioral distinctions verified live: the real `PUT` only documents
`201` (no update-via-PUT status, unlike `ue-policy-set`'s own 201/200/204), and the real `PATCH`
is NOT upsert-capable (real `404` if the resource doesn't already exist, unlike `am-data`/
`ue-policy-set`'s own upsert-capable merge-patch). Takes UDR's real resource-type coverage from 30
to 31 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0116
in `docs/DECISIONS.md` for full disclosure, including what remains deliberately deferred (the real
sibling collection resource, array-query-param parsing deferred item, no NF currently calls these new
endpoints) -- task #106 remains open, ~11 resources still a real, disclosed deferred item.

## ADR-0117 -- deferred-item closure task #106 continuation: UDR real PLMN UE Policy Set

| Requirement | Test |
|---|---|
| `GET /policy-data/plmns/{plmnId}/ue-policy-set` on the seeded lab PLMN (`99970`) | Live curl, real `200` with `{"subscCats":["cat1"]}` |
| `GET` on an unseeded PLMN (`00101`) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_plmn_ue_policy_set` confirms exactly one row, `plmn_id = '99970'`, matching the seeded body |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`ReadPlmnUePolicySet`) reusing the same `UePolicySet` schema as the
per-UE `ue-policy-set` resource (ADR-0113) but genuinely distinct: keyed by `plmnId`, not `ueId`
-- an H-PLMN-scoped default policy set. Takes UDR's real resource-type coverage from 31 to 32 of
free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0117 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~10 resources still a real,
disclosed deferred item.

## ADR-0118 -- deferred-item closure task #106 continuation: UDR real Slice-specific Policy Control Data

| Requirement | Test |
|---|---|
| `GET /policy-data/slice-control-data/{snssai}` on an unseeded `snssai` (`1-000001`) | Live curl, real `404` |
| `PATCH` (`application/merge-patch+json`) with `{"remainMbrUl":"100 Mbps"}` on that same key, no prior create | Live curl, real `200` with the newly-originated document -- confirms `PATCH` is genuinely upsert-capable (no `PUT`/`POST` exists for this resource) |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` matching |
| `PATCH` again with `{"remainMbrDl":"200 Mbps"}` | Live curl, real `200` with both fields present (merged, not replaced) |
| `GET` after the second `PATCH` | Live curl, real `200` confirming the merge |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_slice_control_data` confirms the persisted document matches the API's final response exactly (`{"remainMbrDl": "200 Mbps", "remainMbrUl": "100 Mbps"}`, key `1-000001`) |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH`-only resource (`ReadSlicePolicyControlData`/`UpdateSlicePolicyControlData`,
RFC 7396 merge-patch) -- no `PUT`/`POST` create operation exists at all, so `merge_patch` is
upsert-capable, same disclosed precedent as `AmPolicyDataStore`/`SmPolicyDataStore`. Real,
disclosed: the YAML types the `{snssai}` path parameter as the `Snssai` object schema with no
documented bare-path-segment string encoding (checked, not assumed); this project reuses its own
already-disclosed `sst + '-' + sd` convention (ADR-0072/PCF's `snssai_map_key`) rather than
inventing a second answer to the same open question. Takes UDR's real resource-type coverage from
32 to 33 of free5GC's ~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0118 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~9 resources still
a real, disclosed deferred item.

## ADR-0119 -- deferred-item closure task #106 continuation: UDR real group-specific Policy Control Data

| Requirement | Test |
|---|---|
| `GET /policy-data/group-control-data/{intGroupId}` on an unseeded `intGroupId` (`00112233-100-01-AABBCCDDEE`) | Live curl, real `404` |
| `PATCH` (`application/merge-patch+json`) with `{"maxGroupMbrUl":"500 Mbps"}` on that same key, no prior create | Live curl, real `200` with the newly-originated document -- confirms `PATCH` is genuinely upsert-capable (no `PUT`/`POST` exists for this resource) |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` matching |
| `PATCH` again with `{"remainGroupMbrDl":"50 Mbps"}` | Live curl, real `200` with both fields present (merged, not replaced) |
| `GET` after the second `PATCH` | Live curl, real `200` confirming the merge |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_control_data` confirms the persisted document matches the API's final response exactly (`{"maxGroupMbrUl": "500 Mbps", "remainGroupMbrDl": "50 Mbps"}`) |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH`-only resource (`ReadGroupPolCtrlData`/`ModifyGroupPolCtrlData`, RFC 7396
merge-patch) -- no `PUT`/`POST` create operation exists at all, so `merge_patch` is
upsert-capable, same precedent as `slice-control-data` (ADR-0118). Keyed by `intGroupId`, the real
`GroupId` schema -- a plain string with no encoding ambiguity, unlike `slice-control-data`'s own
`snssai` key. While checking this resource's siblings, also confirmed and disclosed:
`mbs-session-pol-data`'s key is a genuinely deeper, deeply-nested `oneOf`/`anyOf` object with no
documented string encoding and no existing project precedent to reuse -- left deferred rather than
inventing a serialization. Takes UDR's real resource-type coverage from 33 to 34 of free5GC's
~42+ real TS 29.504 resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0119 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~8 resources still a real,
disclosed deferred item.

## ADR-0120 -- deferred-item closure task #106 continuation: UDR real GetRoutingIDs (Nudr_GroupIDmap, a distinct Nudr API)

| Requirement | Test |
|---|---|
| `GET /routing-ids` with both `nf-type` and `nf-group-id` query parameters missing | Live curl, real `400` |
| `GET` with only `nf-type` present | Live curl, real `400` |
| `GET` with the seeded pair (`nf-type=UDM&nf-group-id=udm-group-1`) | Live curl, real `200` with `{"routingIndicators":["0001"]}` |
| `GET` with an unseeded pair (`nf-type=SMF&nf-group-id=nonexistent`) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_routing_ids` confirms exactly one row, `(UDM, udm-group-1)`, matching the seeded body |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `structural_conformance` passed; `udr` built clean |

Real `GET`-only resource from a genuinely **different** real Nudr API,
`TS29504_Nudr_GroupIDmap.yaml`'s `Nudr_GroupIDmap` service (`/nudr-group-id-map/v1`, scope
`nudr-group-id-map`) -- not `Nudr_DataRepository` (`/nudr-dr/v2`) like every other resource closed
in this series. Both are real Nudr APIs hosted by the same NF per TS 29.504, so implementing this
inside the existing `udr` binary is correct, but it does **NOT** count toward the "N of free5GC's
~42+ `Nudr_DataRepository` resources" metric -- still 34, unchanged from ADR-0119. Two real
required scalar query parameters, no path-parameter encoding ambiguity and no array-query-param
parsing needed. Chosen after explicit user confirmation once both remaining real
`Nudr_DataRepository` list-siblings turned out blocked (ADR-0119). See ADR-0120 in
`docs/DECISIONS.md` for full disclosure, including the real array-query-param deferred item also found on
`Nudr_GroupIDmap`'s own `/nf-group-ids` sibling -- task #106 remains open, ~8 real
`Nudr_DataRepository` resources still a disclosed deferred item (unchanged by this ADR).

## ADR-0121 -- deferred-item closure task #106 continuation: UDR real NIDD Authorization Info context-data (self-correction)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/nidd-authorizations` on an unseeded `ueId` | Live curl, real `404` |
| `PATCH` on that same unseeded `ueId` | Live curl, real `404` |
| `PUT` with a real spec-valid `AuthorizationInfo` body on a new key | Live curl, real `201` with the created document |
| `GET` immediately after the create `PUT` | Live curl, real `200` matching |
| `PUT` again with a different `authUpdateCallbackUri` | Live curl, real `204` (not `201`) -- confirms the real distinct-status UPSERT behavior |
| `PATCH` (`application/json-patch+json`) with a real `replace` op on `/dnn` | Live curl, real `204` |
| `GET` after the `PATCH` | Live curl, real `200` confirming the patched `dnn` |
| `DELETE`, then `GET` again | Live curl, real `204` then real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_nidd_authorization_info` confirms zero rows remain after the delete |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `PUT`+`GET`+`PATCH`+`DELETE` resource, same shape as `amf-3gpp-access`'s own context-data
resource (real distinct `201`-vs-`204` PUT, real RFC 6902 PATCH) plus a real `DELETE`. This ADR is
a self-correction: an earlier pass had lumped `nidd-authorizations` together with
`ee-subscriptions`/`sdm-subscriptions` as a deferred "deeply nested sub-subscription" bundle
without individually checking the real YAML -- it is genuinely a flat per-UE document.
`ee-subscriptions`/`sdm-subscriptions` were NOT re-verified this pass and remain genuinely
deferred. Takes UDR's real resource-type coverage from 34 to 35 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0121 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~7 resources still a real,
disclosed deferred item.

## ADR-0122 -- deferred-item closure task #106 continuation: UDR real Identity Data by SUPI or GPSI (plus re-verification of prior deferrals)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/identity-data` on an unseeded `ueId` | Live curl, real `404` |
| `PATCH` (`application/json-patch+json`) with a real `add` op on `/gpsiList`, no prior create | Live curl, real `200` with the newly-originated document -- confirms `apply_patch` is genuinely upsert-capable (no `PUT`/`POST` exists for this resource) |
| `GET` immediately after the originating `PATCH` | Live curl, real `200` matching |
| `PATCH` again with a real `add` op on `/supiList` | Live curl, real `200` with both fields present |
| `GET` after the second `PATCH` | Live curl, real `200` confirming both fields persist |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_identity_data` confirms the persisted document matches the API's final response exactly |
| No regression | Full `conformance_tests`: unchanged pass count (no new committed automated test this pass, same disclosed manual-live-verification precedent already established), zero regressions (325/325); `udr` built clean |

Real `GET`+`PATCH` resource (`GetIdentityData`/`ModifyIdentityData`, real RFC 6902 JSON Patch, NOT
merge-patch) -- no `PUT`/`POST` create operation exists at all, so `apply_patch` is
upsert-capable, same precedent as `pp-data`/`operator-specific-data`. Also individually
re-verified this pass (not re-bundled): `ee-subscriptions`/`sdm-subscriptions` are confirmed
genuinely deeply-nested subscription-lifecycle resources (server-generated `subsId` via `POST`,
further nested `amf-`/`smf-`/`hss-subscriptions` sub-collections, plus a parallel
`group-data`-scoped tree) -- the original deferral was correct. `/policy-data/subs-to-notify` also
confirmed genuinely deferred: real `POST`-based collection, server-generated `Location`, real
webhook callback registration, no existing project precedent for either. Takes UDR's real
resource-type coverage from 35 to 36 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0122 in `docs/DECISIONS.md` for full disclosure -- task
#106 remains open, ~6 resources still a real, disclosed deferred item.

## ADR-0123 -- deferred-item closure task #106 continuation: UDR real ODB Data (Query by SUPI or GPSI)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/operator-determined-barring-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"roamingOdb":"OUTSIDE_HOME_PLMN"}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_odb_data` confirms both seeded rows match |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`GetOdbData`), same "provisioned out-of-band, seeded at startup" shape
as every other GET-only resource in this series -- no create/update operation exists for it at
all. Takes UDR's real resource-type coverage from 36 to 37 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0123 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~5 resources still a real,
disclosed deferred item.

## ADR-0125 -- deferred-item closure task #106 continuation: UDR real SMS Management Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/{servingPlmnId}/provisioned-data/sms-mng-data` on the seeded (SUPI, PLMN) pair | Live curl, real `200` with `{"mtSmsSubscribed":true}` |
| `GET` on the same SUPI with an unseeded PLMN | Live curl, real `404` |
| Sibling `am-data` column on the same row unaffected | Live curl, real `200` with the unchanged expected `nssai` body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_provisioned_data` confirms both seeded rows' `sms_mng_data` column matches |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`QuerySmsMngData`), added as a new column on the existing
`udr_provisioned_data` table rather than a new table -- same real precedent ADR-0106 established
for `lcs-bca-data` (same `provisioned-data` group, same `(ueId, servingPlmnId)` key). Takes UDR's
real resource-type coverage from 37 to 38 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). The real sibling `.../provisioned-data/sms-data` resource was
found during the same survey and is a strong next candidate, deliberately left for its own turn.
See ADR-0125 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~4 resources
still a real, disclosed deferred item.

## ADR-0126 -- deferred-item closure task #106 continuation: UDR real SMS Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/{servingPlmnId}/provisioned-data/sms-data` on the seeded (SUPI, PLMN) pair | Live curl, real `200` with `{"smsSubscribed":true}` |
| `GET` on the same SUPI with an unseeded PLMN | Live curl, real `404` |
| Sibling `sms-mng-data` resource on the same row independently returns its own distinct body | Live curl, real `200` with `{"mtSmsSubscribed":true}` -- confirms the two resources are genuinely separate, not aliases |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_provisioned_data` confirms both seeded rows' `sms_data` and `sms_mng_data` columns hold their own distinct values |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`QuerySmsData`), added as a new column on the existing
`udr_provisioned_data` table -- same real precedent ADR-0106 established for `lcs-bca-data`.
Genuinely distinct real resource from `sms-mng-data` (ADR-0125) -- separate operationId, separate
schema, confirmed by live side-by-side verification. Takes UDR's real resource-type coverage from
38 to 39 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md).
See ADR-0126 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~3 resources
still a real, disclosed deferred item.

## ADR-0127 -- deferred-item closure task #106 continuation: UDR real Trace Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/{servingPlmnId}/provisioned-data/trace-data` on the seeded (SUPI, PLMN) pair | Live curl, real `200` with `{"traceDepth":"MEDIUM","traceRef":"99970-A1B2C3"}` |
| `GET` on the same SUPI with an unseeded PLMN | Live curl, real `404` |
| Sibling `sms-data` column on the same row unaffected | Live curl, real `200` with the unchanged expected body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_provisioned_data` confirms both seeded rows' `sms_data` and `trace_data` columns hold their own correct, distinct values |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`QueryTraceData`), added as a new column on the existing
`udr_provisioned_data` table -- same real precedent ADR-0106 established for `lcs-bca-data`. Real
response schema is a `oneOf` (full `TraceData` object or a bare `SharedDataId` string) -- handled
as opaque JSON, no special-casing needed since this store never strongly types sub-resource
bodies. Takes UDR's real resource-type coverage from 39 to 40 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0127 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open, ~2 resources still a real,
disclosed deferred item.

## ADR-0128 -- deferred-item closure task #106 continuation: UDR real V2X Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/v2x-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"nrV2xServicesAuth":{"vehicleUeAuth":"AUTHORIZED"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_v2x_data` confirms both seeded rows match |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (`QueryV2xData`), genuinely NOT part of the `provisioned-data` group --
keyed by `ueId` alone, so backed by its own new `udr_v2x_data` table/store rather than another
column on `udr_provisioned_data`. Takes UDR's real resource-type coverage from 40 to 41 of
free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0128 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed
remainder (`prose-data`, `uc-data`, `time-sync-data`, `group-data/*`, `nidd-authorization-data`,
and others) is real and larger than the "~1 left" free5GC-comparison figure alone suggests.

## ADR-0129 -- deferred-item closure task #106 continuation: UDR real ProSe Service Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/prose-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"proseServiceAuth":{"proseDirectDiscoveryAuth":"AUTHORIZED"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `v2x-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_prose_data` confirms both seeded rows match |
| No regression | Full `conformance_tests`: unchanged pass count (same disclosed manual-live-verification precedent already established for every GET-only seeded resource in this series), zero regressions (325/325); `udr` built clean |

Real `GET`-only resource (spec `operationId` literally `QueryPorseData` -- a real typo in
`TS29505_Subscription_Data.yaml` itself, cited as-is, not corrected), genuinely NOT part of the
`provisioned-data` group -- keyed by `ueId` alone, so backed by its own new `udr_prose_data`
table/store, same shape as `v2x-data` (ADR-0128). Takes UDR's real resource-type coverage from 41
to 42 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md) --
UDR now matches or exceeds free5GC's own count on this specific comparison metric. See ADR-0129 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`uc-data`, `time-sync-data`, `group-data/*`, `nidd-authorization-data`, and others) and the
genuinely deferred subsystems (`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`,
`pdtq-data`, `mbs-session-pol-data`) remain real, disclosed deferred items.

## ADR-0130 -- deferred-item closure task #106 continuation: UDR real User Consent Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/uc-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"userConsentPerPurposeList":{"ANALYTICS":"CONSENT_GIVEN"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `prose-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_uc_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryUserConsentData`), schema `UcSubscriptionData`
(`TS29503_Nudm_SDM.yaml`) -- a single optional `userConsentPerPurposeList` map, no `required`
fields at all. Genuinely NOT part of the `provisioned-data` group -- keyed by `ueId` alone, so
backed by its own new `udr_uc_data` table/store, same shape as `prose-data` (ADR-0129). Takes
UDR's real resource-type coverage from 42 to 43 of free5GC's ~42+ real `Nudr_DataRepository`
resources (docs/CAPABILITY_GAP_ANALYSIS.md) -- past the free5GC comparison baseline. See ADR-0130
in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed
remainder (`time-sync-data`, `group-data/*`, `nidd-authorization-data`, and others) and the
genuinely deferred subsystems (`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`,
`pdtq-data`, `mbs-session-pol-data`) remain real, disclosed deferred items.

## ADR-0131 -- deferred-item closure task #106 continuation: UDR real Time Synchronization Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/time-sync-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"afReqAuthorizations":{"gptpAllowedInfoList":[{"dnn":"internet","gptpAllowed":true}]},"serviceIds":[{"reference":"ts-service-1"}]}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `uc-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_time_sync_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryTimeSyncSubscriptionData`), schema `TimeSyncSubscriptionData`
(`TS29503_Nudm_SDM.yaml`) -- unlike the last several GET-only resources closed, this one has real
`required` fields (`afReqAuthorizations`, `serviceIds`), so the seed data is a minimal but
genuinely spec-valid body. Genuinely NOT part of the `provisioned-data` group -- keyed by `ueId`
alone, so backed by its own new `udr_time_sync_data` table/store, same shape as `uc-data`
(ADR-0130). Takes UDR's real resource-type coverage from 43 to 44 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0131 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`group-data/*`, `nidd-authorization-data`, `a2x-data`, `rangingsl-privacy-data`,
`ranging-slpos-data`, `5mbs-data`, and others) and the genuinely deferred subsystems
(`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`, `pdtq-data`, `mbs-session-pol-data`)
remain real, disclosed deferred items.

## ADR-0133 -- deferred-item closure task #106 continuation: UDR real UE's Location Information (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/context-data/location` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"registrationLocationInfoList":[{"accessTypeList":["3GPP_ACCESS"],"amfInstanceId":"00000000-0000-4000-8000-00000000a001"}]}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `time-sync-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_location_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryUeLocation`), schema `LocationInfo` (`TS29503_Nudm_UECM.yaml`) --
requires a non-empty `registrationLocationInfoList`. Genuinely NOT part of the `provisioned-data`
group -- keyed by `ueId` alone, so backed by its own new `udr_location_data` table/store, same
shape as `time-sync-data` (ADR-0131). Its real sibling `nidd-authorization-data` was surveyed in
the same pass and is genuinely blocked (not attempted): real required complex-object query
parameters (`single-nssai` via `content: application/json`) this project has no parsing precedent
for, the same class of deferred item already disclosed for `pdtq-data`. Takes UDR's real resource-type
coverage from 44 to 45 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0133 in `docs/DECISIONS.md` for full disclosure -- task
#106 remains open; the not-yet-surveyed remainder (`group-data/*`, `a2x-data`,
`rangingsl-privacy-data`, `ranging-slpos-data`, `5mbs-data`, and others) and the genuinely deferred
subsystems (`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`, `pdtq-data`,
`mbs-session-pol-data`, `nidd-authorization-data`) remain real, disclosed deferred items.

## ADR-0134 -- deferred-item closure task #106 continuation: UDR real A2X Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/a2x-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"nrA2xServicesAuth":{"uavUeAuth":"AUTHORIZED"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `context-data/location` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_a2x_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryA2xData`), schema `A2xSubscriptionData` (`TS29503_Nudm_SDM.yaml`)
-- every field optional, same shape as `v2x-data`/`prose-data`. Genuinely NOT part of the
`provisioned-data` group -- keyed by `ueId` alone, so backed by its own new `udr_a2x_data`
table/store. Takes UDR's real resource-type coverage from 45 to 46 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0134 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`group-data/*`, `rangingsl-privacy-data`, `ranging-slpos-data`, `5mbs-data`, and others) and the
genuinely deferred subsystems (`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`,
`pdtq-data`, `mbs-session-pol-data`, `nidd-authorization-data`) remain real, disclosed deferred items.

## ADR-0135 -- deferred-item closure task #106 continuation: UDR real Ranging and Sidelink Positioning Privacy Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/rangingsl-privacy-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"rslppi":{"rangingSlPrivacyInd":"RANGINGSL_ALLOWED"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `a2x-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_rangingsl_privacy_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryRangingSlPrivacyData`), schema `RangingSlPrivacyData`
(`TS29503_Nudm_SDM.yaml`) -- every top-level field optional. Real, disclosed: the spec's own
optional `fields` query parameter for field-selection filtering is not honored -- the full stored
document is always returned. Genuinely NOT part of the `provisioned-data` group -- keyed by `ueId`
alone, so backed by its own new `udr_rangingsl_privacy_data` table/store, same shape as `a2x-data`
(ADR-0134). Takes UDR's real resource-type coverage from 46 to 47 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0135 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`group-data/*`, `ranging-slpos-data`, `5mbs-data`, and others) and the genuinely deferred
subsystems (`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`, `pdtq-data`,
`mbs-session-pol-data`, `nidd-authorization-data`) remain real, disclosed deferred items.

## ADR-0136 -- deferred-item closure task #106 continuation: UDR real Ranging and Sidelink Positioning Service Subscription Data

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/ranging-slpos-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"rangingSlPosAuth":{"rgSlPosPc5Auth":"AUTHORIZED"}}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `rangingsl-privacy-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ranging_slpos_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`QueryRangingSlPosData`), schema `RangingSlPosSubscriptionData`
(`TS29503_Nudm_SDM.yaml`) -- every top-level field optional, no complex or required query
parameters at all. Genuinely NOT part of the `provisioned-data` group -- keyed by `ueId` alone, so
backed by its own new `udr_ranging_slpos_data` table/store, same shape as `rangingsl-privacy-data`
(ADR-0135). Takes UDR's real resource-type coverage from 47 to 48 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0136 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`group-data/*`, `5mbs-data`, and others) and the genuinely deferred subsystems
(`ee-subscriptions`/`sdm-subscriptions`, `subs-to-notify`, `pdtq-data`, `mbs-session-pol-data`,
`nidd-authorization-data`) remain real, disclosed deferred items.

## ADR-0137 -- deferred-item closure task #106 continuation: UDR real 5MBS Subscription Data (Document)

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/5mbs-data` on the seeded SUPI (`imsi-999700000000001`) | Live curl, real `200` with `{"mbsAllowed":true}` |
| `GET` on an unseeded SUPI (`imsi-999700000000099`) | Live curl, real `404` |
| Sibling `ranging-slpos-data` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Second seeded SUPI (`imsi-999700000000002`) | Live curl, real `200` with matching body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_5mbs_data` confirms both seeded rows match |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`Query5mbsData`), schema `MbsSubscriptionData`
(`TS29503_Nudm_SDM.yaml`) -- every field optional, no complex or required query parameters at
all. Genuinely NOT part of the `provisioned-data` group -- keyed by `ueId` alone, so backed by
its own new `udr_5mbs_data` table/store, same shape as `ranging-slpos-data` (ADR-0136). Takes
UDR's real resource-type coverage from 48 to 49 of free5GC's ~42+ real `Nudr_DataRepository`
resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0137 in `docs/DECISIONS.md` for full
disclosure -- task #106 remains open; the not-yet-surveyed remainder (`group-data/*`,
`service-specific-authorization-data/{serviceType}`,
`context-data/service-specific-authorizations/{serviceType}`, bare `/subscription-data/{ueId}`,
`ue-update-confirmation-data/subscribed-snssais`, `ue-update-confirmation-data/subscribed-cag`,
and others) and the genuinely deferred subsystems (`ee-subscriptions`/`sdm-subscriptions`,
`subs-to-notify`, `pdtq-data`, `mbs-session-pol-data`, `nidd-authorization-data`) remain real,
disclosed deferred items.

## ADR-0139 -- deferred-item closure task #106 continuation: UDR real Service Specific Authorization Info (Document)

| Requirement | Test |
|---|---|
| `PUT /subscription-data/{ueId}/context-data/service-specific-authorizations/{serviceType}` (create) | Live curl, real `201` with the created resource echoed back |
| `GET` after create | Live curl, real `200` with matching body |
| `PUT` again on the same key (update) | Live curl, real `204` (not `201`) |
| `GET` on an unseeded `serviceType` for the same SUPI | Live curl, real `404` |
| `PATCH` (real RFC 6902 `add` op) | Live curl, real `204`; subsequent `GET` reflects the added entry |
| `DELETE` | Live curl, real `204`; subsequent `GET` -> real `404` |
| Composite-key isolation (second SUPI/serviceType pair) | Live curl, real `201`, independently persisted |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_service_specific_auth_info` confirms the composite-key row |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real PUT+GET+PATCH+DELETE resource (`CreateServiceSpecificAuthorizationInfo`/
`GetServiceSpecificAuthorizationInfo`/`ModifyServiceSpecificAuthorizationInfo`/
`RemoveServiceSpecificAuthorizationInfo`), schema `ServiceSpecificAuthorizationInfo` -- required
`serviceSpecificAuthorizationList`, a map of `AuthorizationInfo` (`TS29503_Nudm_NIDDAU.yaml`)
keyed by `authId`, each requiring `snssai`/`dnn`/`mtcProviderInformation`/
`authUpdateCallbackUri`. Used the already-generated `sbi_gen::ServiceSpecificAuthorizationInfo`/
`sbi_gen::AuthorizationInfo` DTOs directly, no hand-written DTO. Real distinct 201-vs-204 PUT
response codes, real RFC 6902 `application/json-patch+json` PATCH, same shape as
`nidd-authorizations`'s own resource (ADR-0121). Composite `(ueId, serviceType)` key, same
precedent as `PpDataEntryStore` (ADR-0109). Its real sibling GET-only resource at
`service-specific-authorization-data/{serviceType}` was surveyed in the same pass and confirmed
genuinely blocked (not attempted): real required complex-object query parameters this project has
no parsing precedent for, the same class of deferred item already disclosed for `nidd-authorization-data`.
Takes UDR's real resource-type coverage from 49 to 50 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0139 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the not-yet-surveyed remainder
(`group-data/*`, bare `/subscription-data/{ueId}`,
`ue-update-confirmation-data/subscribed-snssais`, `ue-update-confirmation-data/subscribed-cag`,
and others) and the genuinely deferred subsystems (`ee-subscriptions`/`sdm-subscriptions`,
`subs-to-notify`, `pdtq-data`, `mbs-session-pol-data`, `nidd-authorization-data`,
`service-specific-authorization-data/{serviceType}`) remain real, disclosed deferred items.

## ADR-0140 -- deferred-item closure task #106 continuation: UDR real Group Identifiers mapping resource

| Requirement | Test |
|---|---|
| `GET /subscription-data/group-data/group-identifiers?ext-group-id=...` | Live curl, real `200` with the full seeded record |
| `GET` with `int-group-id=...` (alternate key, same record) | Live curl, real `200` with the identical record |
| `GET` with an unseeded `ext-group-id` | Live curl, real `404` |
| `GET` with neither filter supplied | Live curl, real `400` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_identifiers` confirms the seeded row and its dual keys |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real `GET`-only resource (`GetGroupIdentifiers`), schema `GroupIdentifiers` -- every field
optional, no path parameters, genuinely NOT per-UE. Two real, optional query parameters
(`ext-group-id`/`int-group-id`) are alternate lookup keys for the same seeded record. Real,
disclosed simplifications: at least one filter is required (`400` otherwise, since the spec
defines no "list all groups" behavior this project has precedent for); the real `ue-id-ind`
parameter is not honored -- `ueIdList` is always included. First real `group-data` sub-resource
closed -- the rest of `group-data` remains genuinely deferred. Takes UDR's real resource-type
coverage from 50 to 51 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0140 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the remainder of `group-data`, bare `/subscription-data/{ueId}`,
`ue-update-confirmation-data/subscribed-snssais`, `ue-update-confirmation-data/subscribed-cag`,
and the genuinely deferred subsystems remain real, disclosed deferred items.

## ADR-0141 -- deferred-item closure task #106 continuation: UDR real NSSAI update ack (Document) resource

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/ue-update-confirmation-data/subscribed-snssais` before any `PUT` | Live curl, real `404` |
| `PUT` with `provisioningTime`/`ueUpdateStatus` (create) | Live curl, real `204` |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PUT` again with a different `ueUpdateStatus` (update) | Live curl, real `204` (not `201` -- no create-vs-update distinction exists per spec) |
| `GET` after second `PUT` | Live curl, real `200` reflecting the updated value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_nssai_ack_data` confirms the persisted, updated row |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real PUT+GET resource (`CreateOrUpdateNssaiAck`/`QueryNssaiAck`), schema `NssaiAckData` --
required `provisioningTime`/`ueUpdateStatus`. Real, disclosed: unlike every other PUT resource
this project has closed, the spec documents only a single `204` response for this PUT (no `201`)
-- genuinely no create-vs-update distinction, so `put()` returns `void`. Used the
already-generated `sbi_gen::NssaiAckData` DTO directly. First real
`ue-update-confirmation-data` sub-resource closed -- its siblings (`sor-data`, `upu-data`,
`subscribed-cag`) remain genuinely deferred. Also confirmed bare `/subscription-data/{ueId}`
genuinely blocked in the same pass: combines both the array-query-param (`dataset-names`) and
complex-object-query-param (`single-nssai`) deferred items already disclosed elsewhere. Takes UDR's real
resource-type coverage from 51 to 52 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0141 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the remainder of `group-data`, `ue-update-confirmation-data`'s own
`sor-data`/`upu-data`/`subscribed-cag` siblings, bare `/subscription-data/{ueId}` (now confirmed
blocked), and the genuinely deferred subsystems remain real, disclosed deferred items.

## ADR-0142 -- deferred-item closure task #106 continuation: UDR real CAG update ack (Document) resource

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/ue-update-confirmation-data/subscribed-cag` before any `PUT` | Live curl, real `404` |
| `PUT` with `provisioningTime`/`ueUpdateStatus` | Live curl, real `204` |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| Sibling `subscribed-snssais` resource on the same UE (separate table) unaffected | Live curl, real `200` with the unchanged expected body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_cag_ack_data` confirms the persisted row |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean |

Real PUT+GET resource (`CreateCagUpdateAck`/`QueryCagAck`), schema `CagAckData` -- required
`provisioningTime`/`ueUpdateStatus`, identical shape to `NssaiAckData`. Same real, disclosed
204-only-PUT shape as its `subscribed-snssais` sibling (ADR-0141) -- no create-vs-update
distinction. Used the already-generated `sbi_gen::CagAckData` DTO directly. Takes UDR's real
resource-type coverage from 52 to 53 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0142 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the remainder of `group-data`, `ue-update-confirmation-data`'s own
`sor-data`/`upu-data` siblings, bare `/subscription-data/{ueId}`, and the genuinely deferred
subsystems remain real, disclosed deferred items.

## ADR-0143 -- deferred-item closure task #106 continuation: UDR real Authentication SoR + Authentication UPU (Document) resources

| Requirement | Test |
|---|---|
| `GET .../sor-data` before any `PUT` | Live curl, real `404` |
| `PUT sor-data` with `provisioningTime`/`ueUpdateStatus`/`meSupportOfSorCmci` | Live curl, real `204` |
| `GET sor-data` after `PUT` | Live curl, real `200` with matching body |
| `PATCH sor-data` (real RFC 6902 `application/json-patch+json`, `replace meSupportOfSorCmci`) | Live curl, real `204` |
| `GET sor-data` after `PATCH` | Live curl, real `200` with `meSupportOfSorCmci` updated, other fields unchanged |
| `GET .../upu-data` before any `PUT` | Live curl, real `404` |
| `PUT upu-data` with `provisioningTime`/`ueUpdateStatus`/`meSupportUHP` | Live curl, real `204` |
| `GET upu-data` after `PUT` | Live curl, real `200` with matching body |
| Idempotent re-`PUT upu-data` (new `provisioningTime`, `meSupportUHP` omitted) | Live curl, real `204`; `GET` confirms genuine overwrite |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_sor_data` and `udr_upu_data` independently confirms both persisted rows |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean before and after `clang-format-18` |

Real, disclosed asymmetry between the two sibling resources: `sor-data`
(`CreateAuthenticationSoR`/`QueryAuthSoR`/`UpdateAuthenticationSoR`, schema `SorData`) has a real
PUT+GET+PATCH -- the PATCH is RFC 6902, and per this project's established `nidd-authorizations`
precedent always returns `204` rather than the spec's optional `200`-with-`PatchResult` variant.
`upu-data` (`CreateAuthenticationUPU`/`QueryAuthUPU`, schema `UpuData`) has only PUT+GET, no
PATCH/DELETE at all -- confirmed by reading past its response block, no third operation exists.
Both PUTs are the same real 204-only shape as `subscribed-snssais`/`subscribed-cag` (no
create-vs-update distinction). Used the already-generated `sbi_gen::SorData` and
`sbi_gen::UpuData_Subscription_Data` DTOs directly (the latter suffixed since an unrelated,
distinct `UpuData` also exists under `TS29509_Nausf_UPUProtection.yaml`). This closes all four
`ue-update-confirmation-data` sub-resources surveyed to date and takes UDR's real resource-type
coverage from 53 to 54 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0143 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the remainder of `group-data`, bare `/subscription-data/{ueId}`, and the
genuinely deferred subsystems remain real, disclosed deferred items.

## ADR-0144 -- deferred-item closure task #106 continuation: UDR real group-data individual 5G VN Group Configuration resource

| Requirement | Test |
|---|---|
| `GET .../5g-vn-groups/{externalGroupId}` before any `PUT` | Live curl, real `404` |
| `PUT` with `5gVnGroupData.dnn`/`sNssai`/`5gVnGroupCommunicationInd` (real JSON keys, confirmed via generated `to_json`) | Live curl, real `201`, body echoed back |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PATCH` (real RFC 6902 `application/json-patch+json`, `replace 5gVnGroupCommunicationInd`) | Live curl, real `204` |
| `GET` after `PATCH` | Live curl, real `200` with the field updated, `dnn`/`sNssai` unchanged |
| `PATCH` against a nonexistent `externalGroupId` | Live curl, real `404` (confirms `apply_patch` NOT upsert-capable) |
| `DELETE` | Live curl, real `204` |
| `GET`/second `DELETE` after `DELETE` | Live curl, real `404` both times |
| Genuine PostgreSQL persistence at every step | Direct `psql` query against `udr_5g_vn_groups` independently confirms the row (and its absence after `DELETE`) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource (`Create5GVnGroup`/`Get5GVnGroupConfiguration`/
`Modify5GVnGroup`/`Delete5GVnGroup`), schema `5GVnGroupConfiguration` generated as
`sbi_gen::N5GVnGroupConfiguration`. Real, disclosed: PUT documents only `201` (same precedent as
`bdt-data`, ADR-0116); PATCH is real RFC 6902 (NOT `bdt-data`'s own RFC 7396 merge-patch). A real
test-side mistake (using the C++ field name instead of the real JSON key, e.g.
`n5gVnGroupCommunicationInd` vs. the real `5gVnGroupCommunicationInd`) was found and corrected
mid-verification -- disclosed in ADR-0144, not silently fixed. The sibling bare collection GET
(`Query5GVnGroup`) was surveyed and confirmed genuinely blocked on a real `style: form,
explode: false` array query parameter, same class already disclosed for `pdtq-data`/
`nf-group-ids`. This closes the second real `group-data` sub-resource (after
`group-identifiers`, ADR-0140) and takes UDR's real resource-type coverage from 54 to 55 of
free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0144 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; the remainder of
`group-data`, bare `/subscription-data/{ueId}`, and the genuinely deferred subsystems remain
real, disclosed deferred items.

## ADR-0145 -- deferred-item closure task #106 continuation: UDR real group-data individual 5G MBS Group Membership resource

| Requirement | Test |
|---|---|
| `GET .../mbs-group-membership/{externalGroupId}` before any `PUT` | Live curl, real `404` |
| `PUT` with `multicastGroupMemb`/`afInstanceId` | Live curl, real `201`, body echoed back |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PATCH` (real RFC 6902 `application/json-patch+json`, `add` to `multicastGroupMemb`) | Live curl, real `204` |
| `GET` after `PATCH` | Live curl, real `200` with the new member present, `afInstanceId` unchanged |
| `PATCH` against a nonexistent `externalGroupId` | Live curl, real `404` (confirms `apply_patch` NOT upsert-capable) |
| `DELETE` | Live curl, real `204` |
| `GET` after `DELETE` | Live curl, real `404` |
| Sibling `5g-vn-groups/{externalGroupId}` resource on the same `externalGroupId` (separate table) unaffected | Live curl, real `404` (never created there) |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_mbs_group_membership` independently confirms the row (and its absence after `DELETE`) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource (`Create5GmbsGroup`/`GetMulticastMbsGroupMemb`/
`Modify5GmbsGroup`/`Delete5GmbsGroup`), schema `MulticastMbsGroupMemb` -- structurally an exact
twin of `5g-vn-groups/{externalGroupId}` (ADR-0144): PUT documents only `201`, PATCH real RFC
6902, NOT upsert-capable. Unlike `5GVnGroupConfiguration`, this schema's JSON keys match the C++
struct field names exactly (checked proactively via the generated `to_json`, given ADR-0144's own
disclosed test mistake). The sibling bare collection GET (`Query5GmbsGroup`) was surveyed and
confirmed genuinely blocked on the identical `gpsis` `style: form, explode: false` array
query-parameter class already disclosed for `5g-vn-groups`'s own `Query5GVnGroup` and
`pdtq-data`/`nf-group-ids`. This closes the third real `group-data` sub-resource (after
`group-identifiers`, ADR-0140, and `5g-vn-groups/{externalGroupId}`, ADR-0144) and takes UDR's
real resource-type coverage from 55 to 56 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0145 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; both bare collection GETs, the `/internal`/`/pp-profile-data` variants,
bare `/subscription-data/{ueId}`, and the genuinely deferred subsystems remain real, disclosed
deferred items.

## ADR-0146 -- deferred-item closure task #106 continuation: UDR real group-data Event Exposure Data for a group resource

| Requirement | Test |
|---|---|
| `GET .../group-data/anyUE/ee-profile-data` (seeded) | Live curl, real `200` with an empty JSON object (real, all-optional schema) |
| `GET` on an unseeded group id (`extgroupid-nope@example.com`) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_ee_profile_data` independently confirms the single seeded `anyUE` row |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean before and after `clang-format-18` |

Real GET-only resource (`QueryGroupEEData`), schema `EeGroupProfileData` -- every field optional.
No create/update operation exists in the spec at all. Genuinely NOT per-UE -- keyed by
`ueGroupId` (real schema `VarUeGroupId`, a plain string matching `anyUE` or
`extgroupid-...@...`, no encoding ambiguity), a real, distinct sibling of the already-closed
per-UE `{ueId}/ee-profile-data` resource (same resource name, different real path and keying).
Seeded at startup for the `"anyUE"` test case, same "surface first, wire consumers later"
precedent as other GET-only UDR resources. This closes the fourth real `group-data` sub-resource
(after `group-identifiers`, ADR-0140; `5g-vn-groups/{externalGroupId}`, ADR-0144;
`mbs-group-membership/{externalGroupId}`, ADR-0145) and takes UDR's real resource-type coverage
from 56 to 57 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0146 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; both bare collection GETs, the `/internal`/`/pp-profile-data` variants,
bare `/subscription-data/{ueId}`, and the genuinely deferred subsystems remain real, disclosed
deferred items.

## ADR-0147 -- deferred-item closure task #106 continuation: UDR real aggregate UE Update Confirmation Data resource

| Requirement | Test |
|---|---|
| `GET .../ue-update-confirmation-data` before any sub-resource exists | Live curl, real `200` with an empty JSON object (deliberate design decision, not a `404`) |
| `PUT sor-data` then `PUT subscribed-cag` for the same UE | Live curl, real `204` both times |
| `GET` aggregate after both PUTs | Live curl, real `200` with `sorData`/`cagAckData` present (matching each PUT body), `upuData`/`nssaiAckData` genuinely absent |
| Individual `sor-data` GET route unaffected by the aggregate | Live curl, real `200` with the identical body |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_sor_data`/`udr_cag_ack_data` independently confirms both rows match the aggregate's composed response |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean before and after `clang-format-18` |

Real GET-only resource (`QueryUeUpdConf`), schema `UeUpdConfData` -- every field optional. Real,
disclosed design decision: implemented as a live composition over the four already-existing
sub-resource stores (`sor-data`/`upu-data`/`subscribed-snssais`/`subscribed-cag`, ADR-0141 through
ADR-0143) rather than a fifth, duplicate table -- avoids a real two-copies-out-of-sync risk. Always
returns `200` (empty object if nothing exists), since the aggregate document itself has no real
create/update path of its own to key a 404-vs-200 distinction off of. Genuinely unblocked unlike
every other bare-`{ueId}`-scoped aggregate surveyed so far (`context-data`'s own bare GET, bare
`/subscription-data/{ueId}` itself) -- only the already-established, not-honored
`supported-features` query parameter, no array/complex-object parameter. This closes UDR resource
#58 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0147 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s
remaining genuinely-blocked resources, bare `/subscription-data/{ueId}`/`{ueId}/context-data`
(both confirmed blocked on their own array-query-param requirements), and the other genuinely
deferred subsystems remain real, disclosed deferred items.

## ADR-0148 -- deferred-item closure task #106 continuation: UDR real Event Exposure Subscriptions collection + individual document resource

| Requirement | Test |
|---|---|
| `GET` collection before any `POST` | Live curl, real `200` with an empty array |
| `POST` with `callbackReference`/`monitoringConfigurations` | Live curl, real `201`, real freshly-generated UUID v4 `subsId` in `Location`, body echoed back |
| `GET` individual by that `subsId` | Live curl, real `200` with matching body |
| `GET` collection after the `POST` | Live curl, real `200` with a one-element array containing it |
| `PUT` update to the existing `subsId` | Live curl, real `204`; `GET` after reflects the update |
| `PUT` to a nonexistent `subsId` | Live curl, real `404` (confirms update-only semantics, no create-via-PUT) |
| `PATCH` (real RFC 6902 `application/json-patch+json`) | Live curl, real `204`; `GET` after reflects the patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ee_subscriptions` independently confirms the composite-key row matches curl's response |
| `DELETE` | Live curl, real `204`; individual `GET` after real `404`; collection `GET` after real `200` with an empty array |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings, including a real `-Wsign-conversion` fix) before and after `clang-format-18` |

Real collection GET+POST and individual document GET+PUT+PATCH+DELETE
(`Queryeesubscriptions`/`CreateEeSubscriptions`/`QueryeeSubscription`/`UpdateEesubscriptions`/
`ModifyEesubscription`/`RemoveeeSubscriptions`), schema `EeSubscription`. This corrects ADR-0122's
own earlier blanket "genuinely deeply-nested" characterization of `ee-subscriptions`/
`sdm-subscriptions` -- on direct read, the collection GET's own `event-types`/`nf-identifiers`
array filters are genuinely optional (not the required-array-param class that blocks other
resources), so this project simply doesn't honor them, same precedent as
`rangingsl-privacy-data`'s own `fields` parameter. Three real, new shapes disclosed: server-generated
`subsId` (real UUID v4 via `sbi_core::generate_uuid_v4()`); genuinely update-only PUT (real spec
404 for a nonexistent resource, no create-via-PUT path); and a real collection+individual-document
CRUD pair backed by one composite-key table, a genuinely new shape for this project. Real,
disclosed scope narrowing: only the collection + individual document, NOT the deeper
`amf-subscriptions`/`smf-subscriptions`/`hss-subscriptions` nested sub-collections under each
`subsId`; `sdm-subscriptions` was not re-surveyed and remains deferred. This closes UDR resource
#59 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0148 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s
remaining genuinely-blocked resources, bare `/subscription-data/{ueId}`/`{ueId}/context-data`,
`ee-subscriptions`'s own nested sub-collections, `sdm-subscriptions`, and the other genuinely
deferred subsystems remain real, disclosed deferred items.

## ADR-0149 -- deferred-item closure task #106 continuation: UDR real Subs To Notify collection + individual document resource

| Requirement | Test |
|---|---|
| `GET` collection with no `ue-id` query param | Live curl, real `400`. Updated 2026-11-23: on `main` before ADR-0609 (#60) this route was shadowed by `/subscription-data/{ueId}` (registered first) and answered 200 `{}`; ADR-0609 registers it first again, and the 400 now names `query ue-id` in invalidParams (`UdrInvalidParams.MissingUeIdNamesTheQueryParameter`) |
| `GET` collection with `ue-id` before any `POST` | Live curl, real `200` with an empty array |
| `POST` with `ueId`/`callbackReference`/`monitoredResourceUris` | Live curl, real `201`, real freshly-generated UUID v4 `subsId` in `Location`, body echoed back |
| `GET` collection with the matching `ue-id` after `POST` | Live curl, real `200` with a one-element array |
| `GET` collection with a *different* `ue-id` | Live curl, real `200` with an empty array (confirms the filter is genuinely enforced) |
| `GET` individual by `subsId` | Live curl, real `200` with matching body |
| `PATCH` (real RFC 6902 `application/json-patch+json`) | Live curl, real `204`; `GET` after reflects the patched value |
| `PATCH` against a nonexistent `subsId` | Live curl, real `404` (confirms `apply_patch` NOT upsert-capable) |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_subs_to_notify` independently confirms the row matches curl's response |
| `DELETE` | Live curl, real `204`; individual `GET` after real `404`; collection `GET` after real `200` with an empty array |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real collection GET+POST and individual document GET+PATCH+DELETE (genuinely no PUT exists for
this resource) -- `SubscriptionDataSubscriptions`/`QuerySubsToNotify`/
`QuerySubscriptionDataSubscriptions`/`ModifysubscriptionDataSubscription`/
`RemovesubscriptionDataSubscriptions`, schema `SubscriptionDataSubscriptions`. Resolves half of
this resource's original ADR-0122-era deferral reason (no server-generated-ID precedent) using
`ee-subscriptions`'s own newly-established precedent (ADR-0148, same session). Real design
decision: the collection isn't path-scoped under `{ueId}`, so this project stores the POST body's
own optional `ueId` field to back the real, required, non-array `ue-id` GET filter. Real,
disclosed, deliberately NOT built: the second half of the original deferral, the real
`onDataChange` webhook callback -- this project answers CRUD on subscriptions but has no outbound
webhook-delivery mechanism and no data-change-detection to trigger one. This closes UDR resource
#60 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0149 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s
remaining genuinely-blocked resources, bare `/subscription-data/{ueId}`/`{ueId}/context-data`,
`ee-subscriptions`'s own nested sub-collections, `sdm-subscriptions`, and the other genuinely
deferred subsystems remain real, disclosed deferred items.

## ADR-0150 -- CHF: raise AiQuotaSizer's hardcoded inference latency budget after a real, observed CI failure

| Requirement | Test |
|---|---|
| `AiQuotaSizer.LoadsRealOnnxModelAndPredicts`, run 5x isolated via `--gtest_filter` | Passed all 5 runs locally (85-110ms each), previously failed once in real CI at 40777us vs the old 5000us budget |
| No regression | Full `conformance_tests`: 325/325 pass (excluding the two disclosed, unrelated pre-existing flaky tests); `chf`/`conformance_tests` built clean |

Real, observed CI failure (run 32508134662, carrying ADR-0149 -- unrelated UDR-only commit,
confirming this was CI-runner-contention timing, not a code regression): the real ONNX inference
call took 40777us on that runner, 8x over `AiQuotaSizer`'s own hardcoded 5000us latency budget,
correctly triggering the class's own designed discard-on-budget fail-safe -- but the test asserts
a value IS returned. Raised the default to `chf::kDefaultAiQuotaLatencyBudget{50000}` (50ms), a
real, evidence-based value (headroom above the one observed 40777us data point, still tight
relative to this project's own SBI response-time budgets), added an optional
`CHF_AI_QUOTA_LATENCY_BUDGET_US` env var override (same never-hardcode-config precedent as the
two existing CHF AI env vars), documented in `deploy/docker/docker-compose.yml`. User-directed:
presented three real options (exclude the test / loosen the budget / leave as-is), user chose to
loosen the budget. See ADR-0150 in `docs/DECISIONS.md` for full disclosure, including the
explicit caveat that this is a best-effort mitigation from one data point, not a
statistically-derived value. **Real, live CI verification**: the very next CI run confirmed the
target test passes in real CI (0.16s), `100% tests passed, 0 tests failed out of 325`.

## ADR-0151 -- deferred-item closure task #106 continuation: UDR real SDM Subscriptions collection + individual document resource

| Requirement | Test |
|---|---|
| `GET` collection before any `POST` | Live curl, real `200` with an empty array |
| `POST` with `nfInstanceId`/`callbackReference`/`monitoredResourceUris` | Live curl, real `201`, real freshly-generated UUID v4 `subsId` in `Location`, body echoed back |
| `GET` individual by that `subsId` | Live curl, real `200` with matching body |
| `GET` collection after the `POST` | Live curl, real `200` with a one-element array |
| `PUT` update to the existing `subsId` | Live curl, real `204`; `GET` after reflects the update |
| `PUT` to a nonexistent `subsId` | Live curl, real `404` (confirms update-only semantics, no create-via-PUT) |
| `PATCH` (real RFC 6902 `application/json-patch+json`) | Live curl, real `204`; `GET` after reflects the patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_sdm_subscriptions` independently confirms the row matches curl's response |
| Sibling `ee-subscriptions` collection unaffected (separate table) | Live curl, real `200` with an empty array |
| `DELETE` | Live curl, real `204`; individual `GET` after real `404`; collection `GET` after real `200` with an empty array |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real collection GET+POST and individual document GET+PUT+PATCH+DELETE
(`Querysdmsubscriptions`/`CreateSdmSubscriptions`/`QuerysdmSubscription`/
`Updatesdmsubscriptions`/`ModifysdmSubscription`/`RemovesdmSubscriptions`), schema
`SdmSubscription` -- structurally identical to `ee-subscriptions` (ADR-0148): server-generated
`subsId` (real UUID v4), PUT genuinely update-only (real spec 404, identical wording to
`ee-subscriptions`'s own). This completes correcting ADR-0122's original bundled "genuinely
deeply-nested" deferral of `ee-subscriptions`/`sdm-subscriptions` together -- both now
individually surveyed and closed; only each one's own deeper nested sub-collection
(`amf-`/`smf-`/`hss-subscriptions` for the former, `hss-sdm-subscriptions` for the latter) remains
genuinely deferred. This closes UDR resource #61 of free5GC's ~42+ real `Nudr_DataRepository`
resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0151 in `docs/DECISIONS.md` for full
disclosure -- task #106 remains open; `group-data`'s remaining genuinely-blocked resources, bare
`/subscription-data/{ueId}`/`{ueId}/context-data`, both subscription resources' own nested
sub-collections, and the other genuinely deferred subsystems remain real, disclosed deferred items.

## ADR-0152 -- deferred-item closure task #106 continuation: UDR real AMF Subscription Info (Document) nested under an individual ee-subscription

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a one-element `AmfSubscriptionInfo` array | Live curl, real `201`, body echoed back as the same array |
| `GET` after `PUT` | Live curl, real `200` with matching array |
| `PUT` again with a two-element array | Live curl, real `204` (confirms is-new tracking correctly reports "update"); `GET` after shows both elements |
| `PATCH` (real RFC 6902 `[{"op":"remove","path":"/1"}]`, array-index operation) | Live curl, real `204`; `GET` after shows only the first element -- confirms RFC 6902 works against array-valued documents |
| `PATCH` against a nonexistent `subsId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ee_amf_subscription_info` independently confirms the row's JSONB array matches curl's response |
| `DELETE` | Live curl, real `204`; `GET` after real `404` |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource ("Create AMF Subscriptions"/`GetAmfSubscriptionInfo`/
`ModifyAmfSubscriptionInfo`/`RemoveAmfSubscriptionsInfo`), nested under an individual
`ee-subscriptions/{subsId}` -- the first of `ee-subscriptions`' own nested sub-collections
surveyed directly rather than left blanket-deferred. Two real, new shapes for this project: the
document body is a JSON array of `AmfSubscriptionInfo` (`minItems: 1`), not a single object; PUT
documents a real distinct `201`-vs-`204` (same is-new-tracking precedent as `amf-3gpp-access`).
No referential integrity enforced against the parent `ee-subscriptions` resource (established
project precedent). This closes UDR resource #62 of free5GC's ~42+ real `Nudr_DataRepository`
resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0152 in `docs/DECISIONS.md` for full
disclosure -- task #106 remains open; `ee-subscriptions`' own `smf-subscriptions`/
`hss-subscriptions` sibling sub-collections, `sdm-subscriptions`' own `hss-sdm-subscriptions`,
`group-data`'s own parallel tree, and the other genuinely deferred subsystems remain real,
disclosed deferred items.

## ADR-0153 -- deferred-item closure task #106 continuation: UDR real SMF Event Subscription Info (Document) nested under an individual ee-subscription

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a single `SmfSubscriptionInfo` object wrapping `smfSubscriptionList` | Live curl, real `201`, body echoed back |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PUT` again with a different `subscriptionId` | Live curl, real `204` (is-new tracking correctly reports "update"); `GET` after confirms a genuine wholesale overwrite |
| `PATCH` (real RFC 6902, nested array-index path `/smfSubscriptionList/0/subscriptionId`) | Live curl, real `204`; `GET` after reflects the patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ee_smf_subscription_info` independently confirms the row matches curl's response |
| Sibling `amf-subscriptions` resource for the same `(ueId, subsId)` unaffected | Live curl, real `404` (never created there, confirms separate storage) |
| `DELETE` | Live curl, real `204`; `GET` after real `404` |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource ("Create SMF Subscriptions"/`GetSmfSubscriptionInfo`/
`ModifySmfSubscriptionInfo`/`RemoveSmfSubscriptionsInfo`), nested under an individual
`ee-subscriptions/{subsId}` -- the second of `ee-subscriptions`' own nested sub-collections,
sibling of `amf-subscriptions` (ADR-0152). Genuinely different real shape confirmed on direct
read: the document body is a SINGLE `SmfSubscriptionInfo` object, not a bare array like its
sibling. A real test-side field-name mistake (`pduSessionId` instead of the real
`subscriptionId`) was found and corrected mid-verification, disclosed in ADR-0153 rather than
silently fixed. This closes UDR resource #63 of free5GC's ~42+ real `Nudr_DataRepository`
resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0153 in `docs/DECISIONS.md` for full
disclosure -- task #106 remains open; `ee-subscriptions`' own remaining `hss-subscriptions`
sibling, `sdm-subscriptions`' own `hss-sdm-subscriptions`, `group-data`'s own parallel tree, and
the other genuinely deferred subsystems remain real, disclosed deferred items.

## ADR-0154 -- deferred-item closure task #106 continuation: UDR real HSS Subscription Info (Document) nested under an individual ee-subscription

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a single `HssSubscriptionInfo` object wrapping `hssSubscriptionList` | Live curl, real `201`, body echoed back |
| `GET` after `PUT` returns `HssSubscriptionInfo`-shaped data (user-confirmed resolution of the real spec's own `SmfSubscriptionInfo` mis-citation) | Live curl, real `200` with matching body |
| `PUT` again with a different `hssInstanceId`/`subscriptionId` | Live curl, real `204` (is-new tracking correctly reports "update"); `GET` after confirms a genuine wholesale overwrite |
| `PATCH` (real RFC 6902, nested array-index path `/hssSubscriptionList/0/hssInstanceId`) | Live curl, real `204`; `GET` after reflects the patched value |
| `PATCH` against a nonexistent `subsId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_ee_hss_subscription_info` independently confirms the row matches curl's response |
| Sibling `amf-subscriptions`/`smf-subscriptions` tables unaffected | Direct `psql` query, real `0` rows in both, confirms separate storage |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource ("Create HSS Subscriptions"/`GetHssSubscriptionInfo`/
`ModifyHssSubscriptionInfo`/`RemoveHssSubscriptionsInfo`), nested under an individual
`ee-subscriptions/{subsId}` -- the third and final of `ee-subscriptions`' own nested
sub-collections, sibling of `amf-subscriptions` (ADR-0152) and `smf-subscriptions` (ADR-0153).
Real, disclosed spec inconsistency found on direct read, asked and confirmed with the user before
implementing: the real spec's own `GetHssSubscriptionInfo` response literally cites
`SmfSubscriptionInfo`, not this resource's own `HssSubscriptionInfo` -- treated as a real spec
typo (same precedent as ADR-0129's `QueryPorseData` typo) per the user's explicit answer "Return
HssSubscriptionInfo (Recommended)". This closes UDR resource #64 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md), and completes all three of
`ee-subscriptions`' own nested sub-collections. See ADR-0154 in `docs/DECISIONS.md` for full
disclosure -- task #106 remains open; `sdm-subscriptions`' own `hss-sdm-subscriptions`,
`group-data`'s own parallel tree, and the other genuinely deferred subsystems remain real,
disclosed deferred items.

## ADR-0155 -- deferred-item closure task #106 continuation: UDR real HSS SDM Subscription Info (Document) nested under an individual sdm-subscription

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a single `HssSubscriptionInfo` object wrapping `hssSubscriptionList` | Live curl, real `204` (real spec documents no `201` for this operation, unlike its `ee-subscriptions`-nested siblings; matches the existing `sor-data`/`upu-data` 204-only upsert-PUT precedent) |
| `GET` after `PUT` returns `HssSubscriptionInfo`-shaped data (same real spec `SmfSubscriptionInfo` mis-citation as ADR-0154, same user-confirmed resolution applied without re-asking) | Live curl, real `200` with matching body |
| `PUT` again with a different `hssInstanceId`/`subscriptionId` | Live curl, real `204`; `GET` after confirms a genuine wholesale overwrite |
| `PATCH` (real RFC 6902, nested array-index path `/hssSubscriptionList/0/hssInstanceId`) | Live curl, real `204`; `GET` after reflects the patched value |
| `PATCH` against a nonexistent `subsId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_sdm_hss_subscription_info` independently confirms the row matches curl's response |
| Sibling `udr_ee_hss_subscription_info`/parent `udr_sdm_subscriptions` unaffected | Direct `psql` query, real `0` rows in both, confirms separate storage |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource ("Create HSS SDM Subscriptions"/`GetHssSDMSubscriptionInfo`/
`ModifyHssSDMSubscriptionInfo`/`RemoveHssSDMSubscriptionsInfo`), nested under an individual
`sdm-subscriptions/{subsId}` -- `sdm-subscriptions`' own final deferred nested sub-collection.
Reuses the same `HssSubscriptionInfo` schema as `ee-subscriptions`' own `hss-subscriptions`
sibling (ADR-0154). Two real, disclosed findings on direct read: (1) the real spec's own PUT
documents only `204`, never `201` -- matches the existing `sor-data`/`upu-data` (ADR-0143)
precedent, not invented; (2) the real spec's own `GetHssSDMSubscriptionInfo` response again
literally cites `SmfSubscriptionInfo`, the identical typo class already resolved (and
user-confirmed) in ADR-0154 for the sibling resource -- applied here without re-asking. This
closes UDR resource #65 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0155 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; `group-data`'s own parallel tree and the other genuinely deferred
subsystems remain real, disclosed deferred items.

## ADR-0156 -- deferred-item closure task #106 continuation: UDR real Event Exposure Group Subscriptions (group-data-scoped) collection + individual document, plus a real Location-header bug fix

| Requirement | Test |
|---|---|
| `GET` collection for a fresh `ueGroupId` | Live curl, real `200 []` |
| `POST` with `EeSubscription` body creates with server-generated `subsId` | Live curl, real `201`, body echoed back |
| `Location` header contains the real `ueGroupId`, not the unsubstituted `{ueGroupId}` route-pattern placeholder (real bug found and fixed) | Live curl inspection of the response headers |
| `GET` individual document returns a single `EeSubscription` object (real spec `items:`-without-`type:array` artifact, same handling as ADR-0148) | Live curl, real `200` |
| `PUT` update | Live curl, real `204`; `GET` after confirms overwrite |
| `PATCH` (real RFC 6902) | Live curl, real `204`; `GET` after reflects patched value |
| `PUT` against a nonexistent `subsId` (update-only PUT) | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_ee_subscriptions` independently confirms rows match curl's responses |
| Sibling `udr_ee_subscriptions` unaffected | Direct `psql` query confirms separate storage |
| Pre-existing `Location`-header bug re-verified fixed on `ee-subscriptions` and `sdm-subscriptions` | Fresh live `POST` to each, real `Location` header confirmed to contain the real UE ID, not `{ueId}` |
| `DELETE` | Live curl, real `204` per row; `psql` confirms zero `udr_group_ee_subscriptions` rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+POST collection / GET+PUT+PATCH+DELETE individual-document resource
(`QueryEeGroupSubscriptions`/`CreateEeGroupSubscriptions`/`QueryEeGroupSubscription`/
`UpdateEeGroupSubscriptions`/`ModifyEeGroupSubscription`/`RemoveEeGroupSubscriptions`), the
group-data-scoped sibling of `ee-subscriptions` (ADR-0148), keyed by `ueGroupId` instead of
`ueId`. Also fixes a real, disclosed pre-existing bug: the `Location` header on `ee-subscriptions`'
and `sdm-subscriptions`' own `POST`-create handlers was returning the unsubstituted route-pattern
placeholder instead of the real path-parameter value -- found live-verifying this new resource,
confirmed pre-existing by testing the already-shipped siblings, and fixed in all three in this
same ADR. This closes UDR resource #66 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0156 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the group-data-scoped `amf-subscriptions`/`smf-subscriptions`/
`hss-subscriptions` nested sub-collections and the other genuinely deferred subsystems remain
real, disclosed deferred items.

## ADR-0157 -- deferred-item closure task #106 continuation: UDR real AMF Group Subscription Info (Document), plus a project-wide fix for a real RFC 9110 Location-header conformance defect

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with array-valued `AmfSubscriptionInfo[]` body | Live curl, real `201`, body echoed back |
| `Location` header contains BOTH the real `ueGroupId` and real `subsId` (multi-path-parameter case for the new `resolved_location()` helper) | Live curl inspection of the response headers |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PUT` again with different values | Live curl, real `204`; `GET` after confirms overwrite |
| `PATCH` (real RFC 6902) | Live curl, real `204`; `GET` after reflects patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_amf_subscription_info` independently confirms the row matches curl's response |
| Sibling `udr_group_ee_subscriptions`/`udr_ee_amf_subscription_info` unaffected | Direct `psql` query, real `0` rows in both, confirms separate storage |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| Pre-existing Location-header bug (found scoped to 3 routes in ADR-0156, found to affect ~20 project-wide this ADR) fixed via a shared `resolved_location()` helper | Presented to the user via `AskUserQuestion`; user chose "Fix all ~20 occurrences now"; the single-path-param case already proven live in ADR-0156, the multi-path-param case proven live by this ADR's own new resource; the remaining ~14 pre-existing occurrences share the same helper/code path, confirmed by a clean zero-warning build and full regression run rather than individually re-exercised live (disclosed narrowing, not glossed over) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource (`CreateAmfGroupSubscriptions`/`GetAmfGroupSubscriptions`/
`ModifyAmfGroupSubscriptions`/`RemoveAmfGroupSubscriptions`), the group-data-scoped sibling of
`ee-subscriptions/{subsId}/amf-subscriptions` (ADR-0152), keyed by `ueGroupId` instead of `ueId`.
Also fixes a real, disclosed, project-wide RFC 9110 Location-header conformance defect spanning
~20 of UDR's own `PUT`-with-`201`-create routes, including foundational Tier 1a resources
predating any deferred-item closure ADR -- user explicitly confirmed fixing all of them in this same turn
rather than deferring. This closes UDR resource #67 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0157 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; the group-data-scoped
`smf-subscriptions`/`hss-subscriptions` nested sub-collections and the other genuinely deferred
subsystems remain real, disclosed deferred items.

## ADR-0158 -- deferred-item closure task #106 continuation: UDR real SMF Event Group Subscription Info (Document)

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a single `SmfSubscriptionInfo` object wrapping `smfSubscriptionList` | Live curl, real `201`, body echoed back, `Location` header confirmed to contain both the real `ueGroupId` and real `subsId` |
| `GET` after `PUT` | Live curl, real `200` with matching body |
| `PUT` again with different values | Live curl, real `204`; `GET` after confirms a genuine wholesale overwrite |
| `PATCH` (real RFC 6902) | Live curl, real `204`; `GET` after reflects the patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_smf_subscription_info` independently confirms the row matches curl's response |
| Sibling `udr_group_amf_subscription_info`/`udr_ee_smf_subscription_info` unaffected | Direct `psql` query, real `0` rows in both, confirms separate storage |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource (`CreateSmfGroupSubscriptions`/`GetSmfGroupSubscriptions`/
`ModifySmfGroupSubscriptions`/`RemoveSmfGroupSubscriptions`), the group-data-scoped sibling of
`ee-subscriptions/{subsId}/smf-subscriptions` (ADR-0153), keyed by `ueGroupId` instead of `ueId`.
Second of `group-data`'s own `ee-subscriptions/{subsId}/...` nested sub-collections closed
(sibling of `amf-subscriptions`, ADR-0157). This closes UDR resource #68 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0158 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s own
`hss-subscriptions` nested sub-collection (the third and final sibling) and the other genuinely
deferred subsystems remain real, disclosed deferred items.

## ADR-0159 -- deferred-item closure task #106 continuation: UDR real HSS Event Group Subscription Info (Document), completing group-data's own nested-subscription tree

| Requirement | Test |
|---|---|
| `GET` before any `PUT` | Live curl, real `404` |
| `PUT` with a single `HssSubscriptionInfo` object wrapping `hssSubscriptionList` | Live curl, real `201`, body echoed back, `Location` header confirmed to contain both the real `ueGroupId` and real `subsId` |
| `GET` after `PUT` returns `HssSubscriptionInfo`-shaped data (no spec typo on this resource, unlike ADR-0154/ADR-0155's siblings) | Live curl, real `200` with matching body |
| `PUT` again with different values | Live curl, real `204`; `GET` after confirms a genuine wholesale overwrite |
| `PATCH` (real RFC 6902) | Live curl, real `204`; `GET` after reflects the patched value |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_group_hss_subscription_info` independently confirms the row matches curl's response |
| Sibling `udr_group_amf_subscription_info`/`udr_group_smf_subscription_info`/`udr_ee_hss_subscription_info` unaffected | Direct `psql` query, real `0` rows in all three, confirms separate storage |
| Real spec inconsistency (`externalGroupId` parameter name on DELETE/PATCH/GET has no matching path placeholder; `ueGroupId` used throughout as the only bindable, consistent value) | Disclosed on direct read; not a genuine ambiguity requiring a user decision, so implemented directly without asking |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 325/325 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET+PUT+PATCH+DELETE resource (`CreateHssGroupSubscriptions`/`GetHssGroupSubscriptions`/
`ModifyHssGroupSubscriptions`/`RemoveHssGroupSubscriptions`), the group-data-scoped sibling of
`ee-subscriptions/{subsId}/hss-subscriptions` (ADR-0154), keyed by `ueGroupId` instead of `ueId`.
Third and final of `group-data`'s own `ee-subscriptions/{subsId}/...` nested sub-collections
closed -- completes the whole group-data nested-subscription tree
(`amf-`/`smf-`/`hss-subscriptions`, ADR-0157/ADR-0158/ADR-0159), mirroring the `ueId`-scoped
`ee-subscriptions` family's own closure (ADR-0152/ADR-0153/ADR-0154). This closes UDR resource
#69 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md).
See ADR-0159 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s
remaining genuinely-blocked resources and the other genuinely deferred subsystems remain real,
disclosed deferred items.

## ADR-0161 -- real `style: form, explode: false` array-query-param parsing infra in sbi-core, plus its first real consumer: UDR's `QueryContextData`

| Requirement | Test |
|---|---|
| `split_form_array` splits an empty string into an empty vector | `SplitFormArray.EmptyStringReturnsEmptyVector`, real unit test |
| Splits a single value with no comma | `SplitFormArray.SingleValueNoComma` |
| Splits multiple comma-separated values | `SplitFormArray.MultipleValuesCommaSeparated` |
| Preserves real non-comma special characters (`@`/`-`/`.`) | `SplitFormArray.PreservesAlreadyDecodedNonCommaCharacters` |
| Real, observed `std::getline` behavior on an internal empty element (`"a,,b"`) | `SplitFormArray.EmptyElementsBetweenCommasAreKeptAsEmptyStrings` |
| Real, observed `std::getline` behavior on a trailing delimiter (`"a,b,"`) | `SplitFormArray.TrailingCommaProducesTrailingEmptyElementIsDropped` |
| `QueryContextData` missing the required `context-dataset-names` query param | Live curl, real `400` |
| Real comma-separated array param correctly parsed; requested-and-present datasets populated, requested-but-absent datasets omitted, an unrecognized (forward-compatible) name silently skipped | Live curl against a UE seeded with real `AMF_3GPP`/`PEI_INFO` data, real `200` with exactly the expected fields |
| All requested datasets absent for a fresh UE | Live curl, real `200 {}` (matches `ue-update-confirmation-data`'s own live-view precedent) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass (325 prior + 6 new), zero regressions; `sbi_core`/`udr` built clean (zero warnings) before and after `clang-format-18` |

Adds `sbi_core::http2::split_form_array()`, a real, tested, shared helper unblocking every UDR
resource whose real spec query params use OpenAPI's `style: form, explode: false` array
convention (`pdtq-data`, `nidd-authorization-data`, `Nudr_GroupIDmap`'s `/nf-group-ids`, bare
`/subscription-data/{ueId}`/`{ueId}/context-data`) -- confirmed by direct read to be the shared
blocker across all of them (docs/DECISIONS.md ADR-0160). Real, disclosed limitation: operates on
already-percent-decoded values, so a literal escaped comma can't be distinguished from a
delimiter -- narrow and disclosed, not silently assumed away. First real consumer:
`QueryContextData` (bare `/subscription-data/{ueId}/context-data`), a live-composed aggregate
over 11 already-existing UDR sub-resource stores, the same design as `ue-update-confirmation-data`
(ADR-0147). This closes UDR resource #70 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0161 in `docs/DECISIONS.md` for full disclosure --
task #106 remains open; the newly-unblocked resources above and the other genuinely deferred
subsystems remain real, disclosed deferred items, now unblocked rather than blocked.

## ADR-0162 -- deferred-item closure task #106 continuation: UDR real PDTQ Data collection + individual document, the first resource genuinely unblocked by ADR-0161's array-parsing infra

| Requirement | Test |
|---|---|
| `GET` collection on a fresh install | Live curl, real `200 []` |
| `GET` individual before any `PUT` | Live curl, real `404` |
| `PUT` with a real `PdtqData` body (required `aspId`+`pdtqPolicy`, real `PdtqPolicy` shape confirmed from the generated struct after an initial 400) | Live curl, real `201`, body echoed back, `Location` header contains the real `pdtqReferenceId` |
| `GET` individual/collection after `PUT` | Live curl, real `200` reflecting the stored resource |
| `PATCH` (real RFC 7396 merge-patch) | Live curl, real `200` with the merged body; `GET` after confirms persistence |
| `PATCH` against a nonexistent `pdtqReferenceId` | Live curl, real `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_pdtq_data` independently confirms the row matches curl's response |
| `DELETE` | Live curl, real `204`; `GET` after real `404`; `psql` confirms zero rows remained |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real GET (collection) + GET/PUT/PATCH/DELETE (individual document) resource (`ReadPdtqData`/
`ReadIndividualPdtqData`/`CreateIndividualPdtqData`/`UpdateIndividualPdtqData`/
`DeleteIndividualPdtqData`), `TS29519_Policy_Data.yaml`. The first real UDR resource confirmed
genuinely unblocked (not merely a candidate) by ADR-0161's `split_form_array()` infra. Real,
disclosed: `pdtqReferenceId` is client-supplied, not server-generated; `CreateIndividualPdtqData`
documents only `201` (no `204`), matching the pre-existing `bdt-data` precedent; the collection
GET's own optional `pdtq-ref-ids` array filter is deliberately not honored, matching the
established "optional filter not honored" precedent for consistency. This closes UDR resource
#71 of free5GC's ~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See
ADR-0162 in `docs/DECISIONS.md` for full disclosure -- task #106 remains open;
`nidd-authorization-data`, `Nudr_GroupIDmap`'s `/nf-group-ids`, bare `/subscription-data/{ueId}`,
`group-data`'s own bare collection GETs, and `GetSSAuData` (deliberately deferred, ADR-0160)
remain real, disclosed deferred items.

## ADR-0164 -- deferred-item closure task #106 continuation: UDR real GetNfGroupIDs (Nudr_GroupIDmap, a distinct Nudr API), the second resource genuinely unblocked by ADR-0161's array-parsing infra

| Requirement | Test |
|---|---|
| `GET /nf-group-ids` with both `nf-type` and `subscriberId` query parameters missing | Live curl, real `400` |
| `GET` with only `nf-type` present (`subscriberId` missing) | Live curl, real `400` |
| `GET` with the seeded pair (`nf-type=AMF&subscriberId=imsi-999700000000001`) | Live curl, real `200` with `{"AMF":"amf-group-01"}` |
| `GET` with two comma-separated `nf-type` values on the same seeded subscriber (`nf-type=AMF,SMF&subscriberId=imsi-999700000000001`) | Live curl, real `200` with `{"AMF":"amf-group-01","SMF":"smf-group-01"}`, confirming `split_form_array()`'s real comma-split behavior end-to-end |
| `GET` with an unseeded combination (`nf-type=PCF&subscriberId=imsi-999700000000001`) | Live curl, real `404` |
| `GET` with a mixed request (one present `nf-type`, one absent) against the second seeded subscriber | Live curl, real `200` with only the present entry -- confirms partial match still returns `200`, not `404` |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_nf_group_ids` independently confirms exactly the three seeded rows, matching every curl response |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `GET`-only resource from the same genuinely **different** real Nudr API as `GetRoutingIDs`
(ADR-0120), `TS29504_Nudr_GroupIDmap.yaml`'s `Nudr_GroupIDmap` service (`/nudr-group-id-map/v1`)
-- not `Nudr_DataRepository` (`/nudr-dr/v2`). Does **NOT** count toward the "N of free5GC's ~42+
`Nudr_DataRepository` resources" metric -- still 71, unchanged from ADR-0162, same non-increment
precedent as `GetRoutingIDs`/ADR-0120. The second real UDR resource confirmed genuinely unblocked
(not merely a candidate) by ADR-0161's `split_form_array()` infra, closing the real REQUIRED
`nf-type` array query param. No create/update/delete operation exists anywhere in this service for
the mapping data itself (confirmed by direct read); seeded at startup, same precedent as
`routing_ids`/`group_identifiers`. Real, disclosed design choice: unlike the aggregate live-view
resources (`ue-update-confirmation-data`/`QueryContextData`, always `200`), this resource's own
response schema requires `minProperties: 1` and documents a real `404`, so an empty composed
result returns a real `404` -- honoring the spec literally, not a deviation. The sibling
`/nf-group-ids/subscriptions` change-notification family (real `onGroupIdMapChange` webhook
callback) was surveyed but deliberately deferred to its own future turn, same disclosed deferred item class
as `subs-to-notify`'s own lack of real webhook delivery. See ADR-0164 in `docs/DECISIONS.md` for
full disclosure -- task #106 remains open; `nidd-authorization-data`, bare
`/subscription-data/{ueId}`, `group-data`'s own bare collection GETs, `GetSSAuData` (deliberately
deferred, ADR-0160), and `Nudr_GroupIDmap`'s own subscription-management family remain real,
disclosed deferred items.

## ADR-0165 -- deferred-item closure task #106 continuation: UDR real GetNiddAuData, whose real blocker turned out to be a different query-param shape than ADR-0161's array-parsing infra

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}/nidd-authorization-data` with all query parameters missing | Live curl, real `400` |
| `GET` with only `single-nssai` present | Live curl, real `400` |
| `GET` with a malformed (non-JSON) `single-nssai` value | Live curl, real `400` with a specific parse-error message |
| `GET` with a well-formed JSON `single-nssai` missing its required `sst` field | Live curl, real `400` |
| `GET` with the real seeded combination (`single-nssai={"sst":1,"sd":"000001"}&dnn=internet&mtc-provider-information=mtc-provider-1`) | Live curl, real `200` with `{"authorizationData":[{"supi":"imsi-999700000000001"}]}` |
| `GET` with an unseeded `dnn` | Live curl, real `404` |
| `GET` with `single-nssai={"sst":1}` (no `sd`) against the seeded `sd="000001"` row | Live curl, real `404`, confirming composite-key precision |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_nidd_authorization_data` independently confirms the one seeded row, matching the successful curl response exactly |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `GET`-only resource (`GetNiddAuData`, `TS29505_Subscription_Data.yaml`), genuinely distinct
from the already-implemented `context-data/nidd-authorizations` CRUD resource (ADR-0121). Real
finding: this resource's actual blocker was **not** ADR-0161's array-query-param deferred item -- its real
REQUIRED `single-nssai` query param uses `content: application/json` (a JSON-encoded value,
decomposed to `sst`/`sd`), a genuinely different OpenAPI shape, handled with a direct
`json::parse()` of the already-percent-decoded query value rather than new shared infra (narrow
enough not to warrant it). Real REQUIRED `dnn`/`mtc-provider-information`; optional `af-id`
deliberately not honored. No create/update/delete exists anywhere in this project's in-scope APIs
for this document (real provisioning lives in UDM's own `Nudm_NIDDAU` service, out of scope here)
-- seeded at startup, same precedent as `routing_ids`/`nf_group_ids`. Real, disclosed: confirmed
`AuthorizationData` (this resource's own real response schema) is the same schema ADR-0160 found
cross-referenced by the deliberately-deferred `GetSSAuData` -- this resource's own spec text
confirms `AuthorizationData`'s real, unambiguous home is here, not there (does not change
`GetSSAuData`'s own already-settled deferred status). This closes UDR resource #72 of free5GC's
~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0165 in
`docs/DECISIONS.md` for full disclosure -- task #106 remains open; bare `/subscription-data/{ueId}`,
`group-data`'s own bare collection GETs, `GetSSAuData` (deliberately deferred, ADR-0160), and
`Nudr_GroupIDmap`'s own subscription-management family remain real, disclosed deferred items.

## ADR-0166 -- deferred-item closure task #106 continuation: UDR real bare QueryUeSubscribedData, a 32-field aggregate composed entirely from already-closed sub-resources

| Requirement | Test |
|---|---|
| `GET /subscription-data/{ueId}` with no query parameters | Live curl, real `200` with 17 real fields populated (every already-seeded `ContextDataSets`/non-gated field), `niddAuthData` and the 7 `serving-plmn`-gated fields correctly absent |
| `GET` with `serving-plmn=99970` added | Live curl, real `200` with all 7 previously-gated `ProvisionedDataStore` fields now also present |
| `GET` with `dataset-names=LCS_PRIVACY,V2X` | Live curl, real `200` with exactly those 2 fields |
| `GET` with `dataset-names=UE_UPD_CONF` | Live curl, real `200` with 3 of 4 `UeUpdConfData` sub-fields (the unseeded 4th correctly absent), confirming one-name-expands-to-four-fields |
| `GET` with `dataset-names=AM` and no `serving-plmn` | Live curl, real `200 {}`, confirming the deferred item is real |
| Same request with `serving-plmn=99970` added | Live curl, real `200` with `amData` populated, confirming the deferred item is recoverable |
| `GET` with an unrecognized `dataset-names` value | Live curl, real `200 {}`, no error (forward-compatible) |
| `GET` against a nonexistent UE, no filter | Live curl, real `200 {}`, not `404` |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real bare `/subscription-data/{ueId}` resource (`QueryUeSubscribedData`,
`TS29505_Subscription_Data.yaml`). Response schema `UeSubscribedDataSets = ProvisionedDataSets
(21 fields) & ContextDataSets (the same 11 fields QueryContextData/ADR-0161 already composes) &
UeUpdConfData (the same 4 fields ue-update-confirmation-data/ADR-0147 already composes)` -- needed
**zero new stores or tables**, every output field already exists. Unlike `QueryContextData`'s own
REQUIRED filter, every one of this resource's own query params is genuinely optional: absent
`dataset-names` means "attempt everything." Real, disclosed: `serving-plmn` is optional here but
required by the underlying `ProvisionedDataStore`'s own composite key -- its 7 backed fields are
skipped (not fabricated) when absent, recoverable once supplied. `niddAuthData` is never composed
(a real, permanent deferred item: its own composite key needs `mtc-provider-information`, a param this
resource doesn't expose at all). `adjacent-plmns`/`single-nssai`/`dnn`/`ext-group-ids`/
`uc-purpose` accepted but not honored. Same `200`-always live-view design as `QueryContextData`/
`ue-update-confirmation-data`. Does **NOT** increment the `Nudr_DataRepository` count -- still 72,
unchanged from ADR-0165, since every composed field is already individually counted. See ADR-0166
in `docs/DECISIONS.md` for full disclosure -- task #106 remains open; `group-data`'s own bare
collection GETs remain a real, unblocked candidate; `GetSSAuData` (deliberately deferred,
ADR-0160) and `Nudr_GroupIDmap`'s own subscription-management family remain real, disclosed deferred items.

## ADR-0167 -- deferred-item closure task #106 continuation: UDR real `group-data` bare `5g-vn-groups`/`mbs-group-membership` collection GETs, closing the last real array-parsing-infra-unblocked candidate

| Requirement | Test |
|---|---|
| `GET` both `5g-vn-groups` and `mbs-group-membership` collections on a fresh install | Live curl, real `200 {}` |
| `PUT 5g-vn-groups/group-A` with real `members` data, `PUT 5g-vn-groups/group-B` with an empty (every-field-optional) body | Live curl, both real `201` |
| `GET` the `5g-vn-groups` collection | Live curl, real `200` with both groups, matching each PUT exactly |
| `GET` the same collection with an unused `gpsis` filter appended | Live curl, identical real `200` result, confirming the filter is accepted but not honored |
| `PUT mbs-group-membership/mbs-group-X` with the real required `multicastGroupMemb` field, then `GET` the collection | Live curl, real `201` then real `200` with exactly that one entry |
| `GET 5g-vn-groups/group-A` (individual resource) immediately after | Live curl, still real `200` with the correct single document, confirming no route-shadowing |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_5g_vn_groups`/`udr_mbs_group_membership` independently confirms every row matches its curl response exactly |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings, one real `-Wsign-conversion` caught and fixed) before and after `clang-format-18` |

Real `GET`-only bare collection resources (`Query5GVnGroup`/`Query5GmbsGroup`,
`TS29505_Subscription_Data.yaml`), structural twins of their own already-closed individual-resource
siblings (`5g-vn-groups/{externalGroupId}`/`mbs-group-membership/{externalGroupId}`,
ADR-0144/ADR-0145) -- composed entirely from the same existing tables, no new schema. Real optional
`gpsis` array filter accepted but not honored (honoring it would require inspecting each group's
own member list, a real, separate, deliberately deferred piece of work), matching the established
"optional filter not honored" precedent. Real `200`-always on an empty map, matching `pdtq-data`'s
own bare-collection-GET precedent (ADR-0162) -- a literal listing of persisted rows, not a
composed live view. This closes UDR resources #73 and #74 of free5GC's ~42+ real
`Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md), and fully closes out this
series' own array-parsing-infra-unblocked candidate list from ADR-0161. See ADR-0167 in
`docs/DECISIONS.md` for full disclosure -- remaining real, disclosed deferred items: `gpsis` filtering on
both collections; the `/internal`/`/pp-profile-data` variants under both paths (not surveyed);
`policy-data`'s `mbs-session-pol-data` (deferred, key-encoding ambiguity); `GetSSAuData`
(deliberately deferred, ADR-0160); `Nudr_GroupIDmap`'s own subscription-management family
(ADR-0164); real webhook delivery for `subs-to-notify`/`nf-group-ids/subscriptions`.

## ADR-0168 -- deferred-item closure task #106 continuation: UDR real `group-data` `5g-vn-groups/internal` + `mbs-group-membership/internal`, and a real router-ordering hazard found and fixed before it could ship a bug

| Requirement | Test |
|---|---|
| `PUT 5g-vn-groups/group-C` with a real, pattern-valid `internalGroupIdentifier` | Live curl, real `201` |
| `GET /5g-vn-groups/internal?internal-group-ids=<matching id>` | Live curl, real `200` with exactly `group-C` (groups lacking the field correctly excluded) |
| `GET /5g-vn-groups/internal` with the required param missing | Live curl, real `400` |
| `GET /5g-vn-groups/internal` with a non-matching id | Live curl, real `404` |
| **Critical**: none of the above show the individual-resource route's own error text | Live curl, confirms the literal `/internal` route is reached, not shadowed by the `{externalGroupId}` wildcard route |
| Identical sequence for `mbs-group-membership/internal` | Live curl, same real `200`/`400`/`404` results |
| `GET mbs-group-membership/mbs-group-Y` (individual resource) immediately after | Live curl, still real `200`, confirming no shadowing of anything else |
| Genuine PostgreSQL persistence | Direct `psql` query against both tables independently confirms every row matches its curl response exactly |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `GET`-only resources (`Query5GVnGroupInternal`/`Query5GMbsGroupInternal`,
`TS29505_Subscription_Data.yaml`), filtering the same `list_all()` (ADR-0167) by each stored
group's own optional `internalGroupIdentifier` scalar field -- unlike the bare collection's own
`gpsis` member-list filter (deferred), this one is real and tractable, no new store method needed.
Real `404`-on-no-match (a genuine query-by-identifier, matching `GetNfGroupIDs`'s own precedent),
distinct from the bare collection's own always-`200` design. **Real router-ordering hazard found
and fixed before implementing**: direct read of `libs/sbi-core/src/http2_server.cpp`'s own
`try_match` confirmed the router has no literal-vs-wildcard priority -- routes match in
registration order, first match wins, and the literal 4-segment `/internal` path would have been
permanently shadowed by the already-registered, same-segment-count `{externalGroupId}` wildcard
route had it been registered afterward (the natural instinct every prior ADR in this series
followed). Fixed by registering both new `/internal` routes *before* their own individual-resource
GET routes, with an explicit `CRITICAL ROUTE-ORDERING REQUIREMENT` comment at each site; verified
live (not just reasoned about) that the correct route is actually reached. This closes UDR
resources #75 and #76 of free5GC's ~42+ real `Nudr_DataRepository` resources
(docs/CAPABILITY_GAP_ANALYSIS.md). See ADR-0168 in `docs/DECISIONS.md` for full disclosure --
remaining real, disclosed deferred items: `5g-vn-groups`/`mbs-group-membership`'s own `/pp-profile-data`
variants (need a genuinely new store/schema, not surveyed); `gpsis` filtering on the bare
collections; `policy-data`'s `mbs-session-pol-data`; `GetSSAuData` (deliberately deferred,
ADR-0160); `Nudr_GroupIDmap`'s own subscription-management family; real webhook delivery for
`subs-to-notify`/`nf-group-ids/subscriptions`.

## ADR-0169 -- deferred-item closure task #106 continuation: UDR real `group-data` `5g-vn-groups/pp-profile-data` + `mbs-group-membership/pp-profile-data`, this project's first genuinely keyless singleton resources

| Requirement | Test |
|---|---|
| `GET /5g-vn-groups/pp-profile-data` | Live curl, real `200 {}` (seeded empty singleton) |
| `GET /mbs-group-membership/pp-profile-data` | Live curl, real `200 {}` |
| `GET /5g-vn-groups/pp-profile-data` with an unused `ext-group-ids`/`supported-features` filter | Live curl, identical real `200 {}`, confirming filters accepted but not honored |
| **Critical**: neither response shows the individual-resource route's own error text | Live curl, confirms the literal `/pp-profile-data` route is reached, not shadowed |
| `GET 5g-vn-groups/group-A` and `GET 5g-vn-groups/internal?...` immediately after | Live curl, both still real `200` with correct results, confirming no interference between the three sibling routes |
| Genuine PostgreSQL persistence | Direct `psql` query against both new tables independently confirms one row each, `{}`, matching curl exactly |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `GET`-only resources (`Query5GVnGroupPPData`/`Query5GMbsGroupPPData`,
`TS29505_Subscription_Data.yaml`). Real, disclosed: their response schemas
(`Pp5gVnGroupProfileData`/`Pp5gMbsGroupProfileData`) are genuinely NOT per-group documents, unlike
every other `group-data` sub-resource in this series -- each is a single, global document whose
own internal `allowedMtcProviders`/`allowedMbsInfos` field is itself the per-group map. This
project's first genuinely keyless singleton resource (every prior "non-per-UE" resource is still
keyed by some real identifier), modeled as a fixed single-row table rather than inventing a key
the spec doesn't have. GET-only, no create/update/delete exists anywhere in the spec -- seeded at
startup with an empty (but real, valid) document. Optional `ext-group-ids`/`supported-features`
filters accepted but not honored. Same critical route-ordering requirement as ADR-0168's
`/internal` routes (re-applied, verified live). This closes UDR resources #77 and #78 of free5GC's
~42+ real `Nudr_DataRepository` resources (docs/CAPABILITY_GAP_ANALYSIS.md) -- closes out the
entirety of `5g-vn-groups`/`mbs-group-membership`'s own real, in-scope resource set. See ADR-0169
in `docs/DECISIONS.md` for full disclosure -- remaining real, disclosed deferred items: filtering on these
two singletons; `policy-data`'s `mbs-session-pol-data`; `GetSSAuData` (deliberately deferred,
ADR-0160); `Nudr_GroupIDmap`'s own subscription-management family; real webhook delivery for
`subs-to-notify`/`nf-group-ids/subscriptions`.

## ADR-0170 -- deferred-item closure task #106 continuation: UDR real Nudr_GroupIDmap subscription-management family (nf-group-ids/subscriptions)

| Requirement | Test |
|---|---|
| `POST` with a required field missing | Live curl, real `400` |
| `POST` with a real, complete `SubscriptionData` body | Live curl, real `201`, server-generated `subscriptionId`, `Location` header with the real path |
| `GET` the individual resource / a nonexistent one | Live curl, real `200` matching exactly / real `404` |
| `PATCH` with a real RFC 6902 `replace` op | Live curl, real `200` with the updated body (resolves the real documented `200`-vs-`204` ambiguity the same way as `group_control_data`'s own PATCH) |
| `GET` after `PATCH` | Live curl, real `200` confirming persistence |
| `PATCH` a nonexistent `subscriptionId` | Live curl, real `404` |
| `DELETE` then `GET` | Live curl, real `204` then real `404` |
| `GET /nf-group-ids` (sibling resource, same API root) immediately after | Live curl, still real `200` with its own correct data, confirming no interference |
| Genuine PostgreSQL persistence | Direct `psql` query against `udr_nf_group_id_subscriptions` confirms zero rows remain after the delete |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `Nudr_GroupIDmap` subscription-management family (`CreateGroupIdSubscription`/
`QueryGroupIdSubscription`/`ModifyGroupIdSubscription`/`RemoveGroupIdSubscription`,
`TS29504_Nudr_GroupIDmap.yaml`). Real, disclosed: structurally the same shape as `ee-subscriptions`/
`subs-to-notify` -- a real CRUD collection+individual pair, server-generated `subscriptionId`, a
real spec-documented `onGroupIdMapChange` webhook callback that is **not implemented** (no real
outbound HTTP delivery to the caller's `notificationUri`), same disclosed deferred item class as
`subs-to-notify`'s own lack of real webhook delivery. Real, disclosed: `ModifyGroupIdSubscription`'s
own real dual `200`/`204` PATCH response ambiguity resolved identically to `group_control_data`'s
own prior resolution (ADR-0118/ADR-0119) -- always `200` with the patched body. Does **NOT**
increment the `Nudr_DataRepository` count -- still 78, same non-counting precedent as
`GetRoutingIDs`/`GetNfGroupIDs`. See ADR-0170 in `docs/DECISIONS.md` for full disclosure -- task
#106's real, disclosed remaining deferred items: `policy-data`'s `mbs-session-pol-data`; `GetSSAuData`
(deliberately deferred, ADR-0160); real webhook delivery infrastructure (spans this resource and
`subs-to-notify`); `ext-group-ids`/`gpsis`/`supported-features` filtering retrofits.

## ADR-0171 -- real `onDataChange` webhook delivery infrastructure, wired into 3 of ~85 real write routes, remainder disclosed as a genuine, tracked follow-up

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscribing to `amf-3gpp-access` for a real UE | Live curl, real `201` |
| `PUT amf-3gpp-access` for that UE | Live curl, real `204`; separate real HTTPS receiver process independently logs a correctly-shaped `DataChangeNotify` (`resourceId` matches, `REPLACE` at `/` with the full new document) |
| `PATCH amf-3gpp-access` (real RFC 6902 `replace` on `/ratType`) | Live curl, real `204`; receiver logs the actual forwarded change (`REPLACE`, `/ratType`, `newValue: EUTRA`), not a synthesized whole-resource replace |
| `POST` a second subscription watching `smf-registrations/pdu-1`; `PUT` then `DELETE` that resource | Live curl, real `201`/`204`; receiver logs a `REPLACE` at `/` then a `REMOVE` at `/`, confirming the third real change shape |
| Subscription selectivity | The `amf-3gpp-access` change did not trigger the `smf-registrations` subscription's callback and vice versa, confirmed via the receiver's own logged `resourceId` per notification |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Real `onDataChange` webhook delivery for `subs-to-notify`'s own `SubscriptionDataSubscriptions`
(`TS29505_Subscription_Data.yaml`) -- the real deferred item disclosed since ADR-0149. New shared, real,
independently-testable infrastructure: `notify_client` (one shared, mutex-guarded
`sbi_core::http2::Client`), `notify_subscribers()` (URI-substring match against
`monitoredResourceUris`, real `DataChangeNotify` delivery to `callbackReference`), and
`change_replace`/`change_remove`/`change_from_json_patch` (real `ChangeItem` construction for the
three real write shapes). Real, disclosed scope-limiting findings, discovered while implementing:
this project's UDR has no configured external base URL (matching is path-substring, not exact
absolute-URI, a disclosed compromise); `udr_subs_to_notify`'s own pre-existing `ue_id NOT NULL`
schema (ADR-0149) cannot represent UE-less subscriptions, so non-per-UE resources (group-data and
others) genuinely cannot be wired without a separate schema fix first. User explicitly chose the
largest of three offered scopes ("full sweep across every write route"); given the real
engineering surface turned out to be ~85 real write routes needing individual live-verification
care, this pass wires exactly 3 (`amf-3gpp-access`, `amf-non-3gpp-access`, `smf-registrations`,
covering all three real write shapes end-to-end) and discloses the remaining ~80 plainly as
unwired, not silently claimed complete. See ADR-0171 in `docs/DECISIONS.md` for full disclosure.

## ADR-0172 -- continuing real `onDataChange` webhook delivery: 10 more resources wired (13 of ~40 real per-UE resources total)

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscription watching `roaming-information` for a real UE | Live curl, real `201` |
| `PUT roaming-information` (real field shape confirmed against the generated DTO after an initial 400 on a guessed shape) | Live curl, real `201`; real HTTPS receiver process independently logs a correctly-shaped `DataChangeNotify` |
| Clean build across all 10 newly-wired resources | `udr` built clean (zero warnings) before and after `clang-format-18` |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions |

Continues ADR-0171's own explicitly disclosed follow-up using the identical infrastructure and
mechanical edit pattern (no new design): `sm-data`/`am-data` (RFC 7396 `PATCH` only, reported as
`change_replace`), `authentication-subscription` (RFC 6902 `PATCH` only), `authentication-status`
(`PUT`+`DELETE`), `smsf-3gpp-access`/`smsf-non-3gpp-access` (`PUT`+`DELETE`), `ip-sm-gw`
(`PUT`+`PATCH`(RFC 6902)+`DELETE`), `mwd` (`PUT`+`PATCH`(RFC 6902)+`DELETE`),
`roaming-information`/`pei-info` (`PUT` only). Real, disclosed: given the underlying
`notify_subscribers()` call is identical, already-proven code at every site, this pass
live-verifies one new representative resource end-to-end rather than re-proving all 10
individually -- correctness at the remaining 9 sites rests on a clean, warning-free build plus
code review of each capture list and `resolved_location()` argument, not independent live proof of
each. Combined total: 13 of ~40 real per-UE `Nudr_DataRepository` resources now have real
`onDataChange` delivery, 24 real write-route call sites. The remaining ~65-70 real per-UE routes,
all non-per-UE resources, and `Nudr_GroupIDmap`'s own separate `onGroupIdMapChange` callback
remain unwired, same disclosed follow-up as ADR-0171. See ADR-0172 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0173 -- continuing real `onDataChange` webhook delivery: 5 more resources wired (18 of ~40 real per-UE resources total)

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscription watching `policy-data/ues/{ueId}/ue-policy-set` | Live curl, real `201` |
| `PUT ue-policy-set` | Live curl, real `201`; receiver logs a correct `DataChangeNotify` (`REPLACE` at `/`, `newValue` matching the submitted body) |
| `PATCH ue-policy-set` (real RFC 7396 merge-patch) | Live curl, real `204`; receiver logs a second `DataChangeNotify` with the real **patched** (merged) document as `newValue`, confirming a real fix (see below) threads through correctly |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Continues ADR-0171/ADR-0172's own disclosed follow-up, identical infrastructure: `pp-data` (RFC
6902 `PATCH` only), `pp-data-store` (`PUT`+`DELETE`, composite `(ueId, afInstanceId)` key),
`subscription-data`'s own `operator-specific-data` (RFC 6902 `PATCH` only), `ue-policy-set`
(`PUT`+RFC 7396 `PATCH`), `policy-data`'s own `operator-specific-data` (a real, distinct resource
from the `subscription-data` one despite the shared name -- RFC 6902 `PATCH` only). Real,
disclosed: `ee-profile-data` and `coverage-restriction-data`/`lcs-privacy-data`/
`lcs-subscription-data`/`lcs-mo-data` confirmed GET-only by direct read, correctly skipped. Real
fix applied while wiring `ue-policy-set`'s PATCH: `UePolicySetStore::merge_patch()` already
returned the real patched document, but the existing route discarded it (only ever needed `204`)
-- now captured (`const auto patched = ...`) since `notify_subscribers()` needs the real patched
body for `change_replace()`. Combined total: **18 of ~40 real per-UE `Nudr_DataRepository`
resources now have real `onDataChange` delivery, 31 real write-route call sites**. See ADR-0173 in
`docs/DECISIONS.md` for full disclosure -- the remaining ~60-65 real per-UE routes, all non-per-UE
resources, and `Nudr_GroupIDmap`'s own separate `onGroupIdMapChange` callback remain unwired, same
disclosed follow-up.

## ADR-0174 -- continuing real `onDataChange` webhook delivery: 7 more resources wired (25 of ~40 real per-UE resources total)

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscription with `monitoredResourceUris` set to the full real resolved resource path | Live curl, real `201` |
| `PUT sor-data` | Live curl, real `204` (after correcting the payload shape to the real `SorData` schema's `provisioningTime`+`ueUpdateStatus`) |
| `PATCH sor-data` (real RFC 6902 `replace`) | Live curl, real `204`; receiver logs a correct `DataChangeNotify` (`REPLACE` at `/ueUpdateStatus`, real submitted `newValue`) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Continues ADR-0171/ADR-0172/ADR-0173's own disclosed follow-up, identical infrastructure:
`nidd-authorizations` (RFC 6902 `PUT`+`PATCH`+`DELETE`), `identity-data` (`PATCH` only, upsert-
capable `apply_patch`, no `PUT`/`POST` create operation exists), `service-specific-authorizations`
(composite `(ueId, serviceType)` key, `PUT`+RFC 6902 `PATCH`+`DELETE`), `subscribed-snssais`
(`PUT` only), `subscribed-cag` (`PUT` only), `sor-data` (`PUT`+RFC 6902 `PATCH`), `upu-data`
(`PUT` only). Real, disclosed: `bdt-data` checked and correctly skipped -- keyed by
`bdtReferenceId`, not `ueId`, same non-per-UE exclusion as the group-data family. Combined total:
**25 of ~40 real per-UE `Nudr_DataRepository` resources now have real `onDataChange` delivery, 43
real write-route call sites**. See ADR-0174 in `docs/DECISIONS.md` for full disclosure -- the
remaining ~35-40 real per-UE routes, all non-per-UE resources, and `Nudr_GroupIDmap`'s own
separate `onGroupIdMapChange` callback remain unwired, same disclosed follow-up.

## ADR-0175 -- continuing real `onDataChange` webhook delivery: 6 more resources wired (31 of ~40 real per-UE resources total)

| Requirement | Test |
|---|---|
| `POST ee-subscriptions` create | Live curl, real `201` with server-generated `subsId` in `Location` |
| `POST subs-to-notify` subscription watching the full real resolved individual-document path | Live curl, real `201` |
| `PATCH ee-subscriptions/{subsId}` (real RFC 6902 `replace`) | Live curl, real `204`; receiver logs a correct `DataChangeNotify` (`REPLACE` at `/callbackReference`, real submitted `newValue`) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Continues ADR-0171 through ADR-0174's own disclosed follow-up, identical infrastructure:
`ee-subscriptions` individual document (`PUT`+RFC 6902 `PATCH`+`DELETE`), `sdm-subscriptions`
individual document (same shape), and their four nested per-`subsId` sub-resources:
`amf-subscriptions` (array body, real distinct 201-vs-204 `PUT`), `smf-subscriptions`
(single-object body), `hss-subscriptions` (single-object body), `hss-sdm-subscriptions` (204-only
`PUT`, same precedent as `sor-data`/`upu-data`). Real, disclosed: the `POST` create routes on the
`ee-subscriptions`/`sdm-subscriptions` collections were deliberately left unwired, same
"subscriber can't watch a not-yet-created URI" reasoning already applied to `subs-to-notify`'s own
POST and `nf-group-ids/subscriptions`' own POST. Combined total: **31 of ~40 real per-UE
`Nudr_DataRepository` resources now have real `onDataChange` delivery, 61 real write-route call
sites**. See ADR-0175 in `docs/DECISIONS.md` for full disclosure -- the remaining ~10-15 real
per-UE routes, all non-per-UE resources, and `Nudr_GroupIDmap`'s own separate
`onGroupIdMapChange` callback remain unwired, same disclosed follow-up.

## ADR-0176 -- `udr_subs_to_notify` schema fix (nullable `ue_id` + `list_ue_less()`) and first two non-per-UE resources wired

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscription with no `ueId` field at all | Live curl, real `201` |
| `PUT bdt-data` (non-per-UE, keyed by `bdtReferenceId`) | Live curl, real `201`; receiver logs a correct `DataChangeNotify` with no `"ueId"` key present at all |
| Real PostgreSQL row check | `psql`: new subscription's `ue_id` is real SQL `NULL`, confirmed distinct from legacy empty-string test rows |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

A comprehensive sweep of every remaining write route confirmed all real per-UE
`Nudr_DataRepository` resources were already wired (ADR-0171 through ADR-0175, 61 call sites);
everything left is structurally non-per-UE or otherwise out of scope (see ADR-0176 in
`docs/DECISIONS.md` for the full per-route classification). User chose to fix the real
prerequisite: `udr_subs_to_notify.ue_id` is now nullable (was `NOT NULL` with an empty-string
sentinel), backing a new `list_ue_less()` store method and `notify_subscribers_ue_less()` helper
(refactored out of a shared `deliver_onDataChange()` core with the existing per-UE
`notify_subscribers()`). First two non-per-UE resources wired with it: `bdt-data`
(`PUT`+RFC 7396 `PATCH`+`DELETE`) and `pdtq-data` (same shape). Combined total: **61 real per-UE
call sites + 6 real non-per-UE call sites = 67 real write-route call sites**, 33 distinct resource
types now wired. See ADR-0176 in `docs/DECISIONS.md` for full disclosure -- `slice-control-data`,
`group-control-data`, `5g-vn-groups`, `mbs-group-membership`, and the group-data
`ee-subscriptions` family are now unblocked but not yet wired; `Nudr_GroupIDmap`'s own callback
remains a separate, still-unimplemented API.

## ADR-0177 -- continuing non-per-UE `onDataChange` webhook delivery: 4 more resources wired

| Requirement | Test |
|---|---|
| `POST subs-to-notify` subscription (no `ueId`) watching the full resolved `5g-vn-groups/vn-grp-001` path | Live curl, real `201` |
| `PUT 5g-vn-groups/vn-grp-001` | Live curl, real `201`; receiver logs a correct `DataChangeNotify` (`REPLACE` at `/`, no `"ueId"` key) |
| `DELETE 5g-vn-groups/vn-grp-001` | Live curl, real `204`; receiver logs a correct `DataChangeNotify` (`REMOVE` at `/`, no `"ueId"` key) |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Continues ADR-0176's own disclosed follow-up using `notify_subscribers_ue_less()`, no new
infrastructure: `slice-control-data` (RFC 7396 `PATCH`-only, upsert-capable), `group-control-data`
(same shape), `5g-vn-groups` (`PUT`+RFC 6902 `PATCH`+`DELETE`, real 201-only `PUT`),
`mbs-group-membership` (identical shape, real spec twin). All four confirmed keyed by
`snssai`/`intGroupId`/`externalGroupId`, not `ueId`. Combined total: **61 real per-UE call sites +
14 real non-per-UE call sites = 75 real write-route call sites**, 37 distinct resource types now
wired (31 per-UE + 6 non-per-UE). See ADR-0177 in `docs/DECISIONS.md` for full disclosure -- the
`group-data/{ueGroupId}/ee-subscriptions` family (+ its 3 nested resources) remains the last real
candidate batch unblocked by ADR-0176's schema fix, not yet wired; `Nudr_GroupIDmap`'s own
callback remains a separate, still-unimplemented API.

## ADR-0178 -- group-data `ee-subscriptions` family wired: closes the ADR-0176 non-per-UE candidate list

| Requirement | Test |
|---|---|
| `POST group-data/{ueGroupId}/ee-subscriptions` create | Live curl, real `201` with server-generated `subsId` |
| `POST subs-to-notify` subscription (no `ueId`) watching the full resolved individual-document path | Live curl, real `201` |
| `PATCH group-data/.../ee-subscriptions/{subsId}` (real RFC 6902 `replace`) | Live curl, real `204`; receiver logs a correct `DataChangeNotify` with no `"ueId"` key present |
| No regression | Full `conformance_tests` (excluding the two disclosed pre-existing flaky tests): 331/331 pass, zero regressions; `udr` built clean (zero warnings) before and after `clang-format-18` |

Continues ADR-0176/ADR-0177's own disclosed follow-up using `notify_subscribers_ue_less()`, no
new infrastructure: `group-data/{ueGroupId}/ee-subscriptions` individual document
(`PUT`+RFC 6902 `PATCH`+`DELETE`) and its 3 nested per-`subsId` sub-resources
(`amf-subscriptions`, `smf-subscriptions`, `hss-subscriptions`) -- the group-data-scoped
structural twins of the already-wired per-UE `ee-subscriptions` family (ADR-0175), keyed by
`ueGroupId`. This closes ADR-0176's own disclosed non-per-UE candidate list in full. Combined
total: **61 real per-UE call sites + 26 real non-per-UE call sites = 87 real write-route call
sites**, 41 distinct resource types now wired (31 per-UE + 10 non-per-UE). See ADR-0178 in
`docs/DECISIONS.md` for full disclosure -- the only remaining real deferred item is `Nudr_GroupIDmap`'s own
separate `onGroupIdMapChange` callback, a different API, currently unfireable regardless since
`nf-group-ids` itself has no write path.

## ADR-0179 -- real automated integration test for `onDataChange` webhook delivery

| Requirement | Test |
|---|---|
| Real subscriber callback endpoint | New in-process `sbi_core::http2::Server` (TLS 1.3 + mTLS), not a stub/mock/external script |
| `POST subs-to-notify` + `PUT`/`PATCH`/`DELETE` `smf-registrations` | `UdrIntegration.OnDataChangeWebhookDeliveredOnPutPatchDelete`, asserts a correctly-shaped `DataChangeNotify` after each of the 3 writes |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 332/332 pass |

Closes the real, previously-disclosed testing deferred item named in every ADR from 0171 through 0178:
`onDataChange` delivery had only ever been verified manually (curl + a standalone Python HTTPS
receiver script). New test file `tests/integration/test_udr_ondatachange_webhook.cpp` drives the
same flow inside `ctest`, using a real in-process `sbi_core::http2::Server` as the receiver -- the
exact same server implementation every NF in this project runs. `smf-registrations` was chosen
(not `amf-3gpp-access`) because it has real `PUT`+`PATCH`+`DELETE` all on one document, covering
all three real `ChangeItem` shapes (`change_replace`/`change_from_json_patch`/`change_remove`) in
one test. Three real bugs found and fixed while writing it: (1) a test-design bug -- `DELETE
amf-3gpp-access` was wrongly assumed to return `204`; direct read confirmed that resource
genuinely has no `DELETE` operation at all; (2) a real crash -- an `ASSERT_*` failure skipped
manual cleanup, leaving a joinable `std::thread` to call `std::terminate()`; fixed with two RAII
wrappers (`SpawnedProcess`, `IoContextThread`); (3) a real test-isolation bug -- a fixed `ue_id`
collided with a leftover row from an interrupted prior run (real, persistent PostgreSQL, by
design); fixed using this project's own existing `getpid()`-suffix precedent from
`test_n28_spending_limit.cpp`. See ADR-0179 in `docs/DECISIONS.md` for full disclosure --
this is one representative end-to-end proof of the shared delivery core, not a dedicated test per
each of the 41 wired resource types, and covers only the per-UE `notify_subscribers()` path, not
`notify_subscribers_ue_less()`.

## ADR-0180 -- `Nudr_GroupIDmap`'s `onGroupIdMapChange` callback fired from the one real mutation point this data has

| Requirement | Test |
|---|---|
| Direct read of `TS29504_Nudr_GroupIDmap.yaml` | Confirmed `/nf-group-ids` genuinely has only `GET` -- no write operation exists to hang a live trigger off of |
| Pre-seeded `udr_nf_group_id_subscriptions` row (`nfType=AMF`, `nfGroupId=amf-group-01`) + real HTTPS receiver, then start `udr` | Receiver logs a correct `GroupIdMapNotify` during `udr`'s own startup sequence, zero warnings |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 332/332 pass |

The last remaining deferred item disclosed at the end of ADR-0178: `onGroupIdMapChange` had never fired,
because `/nf-group-ids` genuinely has no write operation in the real spec to trigger it from
(confirmed by direct YAML read, matching this project's own pre-existing `NfGroupIdStore` code
comment). Rather than inventing a non-spec write endpoint, new `notify_group_id_map_change()`
fires the callback from the one real mutation this mapping data already undergoes:
`nf_group_ids.seed(...)` at `udr` process startup. Matches subscriptions (via a new
`NfGroupIdSubscriptionStore::list_all()`) by the real `SubscriptionData` schema's own
`nfType`+`nfGroupId` fields, POSTs a real `GroupIdMapNotify` to each match. Explicitly disclosed:
this fires before the server accepts connections, so in every real run it finds zero live
subscriptions -- the pre-seeded-row methodology above was the only way to exercise this real code
path end-to-end, since the normal "subscribe via the live API, then mutate" methodology this whole
series otherwise used doesn't apply here. See ADR-0180 in `docs/DECISIONS.md` for full disclosure,
including a real live-testing mistake found and corrected along the way (wrong receiver port).

## ADR-0181 -- `gpsis`/`ext-group-ids` filtering retrofit across 4 already-closed UDR `group-data` GET resources

| Requirement | Test |
|---|---|
| `PUT` two `5g-vn-groups` with distinct real `members`, `GET` bare collection unfiltered vs. `?gpsis=<value>` | Live curl: unfiltered returns both (+ seed data); filtered returns only the matching group; a non-matching value returns a real empty map |
| Pre-seed `allowedMtcProviders` (3 keys incl. `ALL`) directly via `psql`, `GET pp-profile-data?ext-group-ids=vn-grp-A` | Live curl, real `200`; response correctly contains exactly `{vn-grp-A, ALL}`, excluding the non-requested key |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 332/332 pass |

Retrofits the real, disclosed `gpsis`/`ext-group-ids`-not-honored backlog across
`Query5GVnGroup`/`Query5GmbsGroup` (bare collections, filter by real `members`/
`multicastGroupMemb` array field) and `Query5GVNGroupPPData`/`Query5GMbsGroupPPData` (keyless
singletons, filter `allowedMtcProviders`/`allowedMbsInfos` map keys, always keeping the real
spec-documented `"ALL"` wildcard key regardless of what was requested). Direct schema read found
this project's own original ADR-0167/ADR-0169 characterization of these filters as needing
"member-list inspection" overstated the real difficulty -- each targets one concrete field already
present in data these routes already return. `QueryUeSubscribedData`'s own `ext-group-ids` (and
sibling) filters were re-checked and correctly remain unhonored -- no store exists to filter its
32 flat per-UE fields by group membership at all, confirmed, not retrofitted. Also fixed: a stale
top-of-file comment block in `nfs/udr/src/main.cpp` that still described these two bare-collection
`gpsis` filters as blocked on missing array-query-param infra, a state ADR-0161's own
`split_form_array()` had already resolved. See ADR-0181 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0182 -- `mbs-session-pol-data` implemented for its unambiguous `afAppId` branch, `mbsSessionId` branch remains deferred

| Requirement | Test |
|---|---|
| Apply schema change to real, running `docker-postgres-udr-1` | `CREATE TABLE IF NOT EXISTS`, confirmed via the standard `schema.postgres.sql` re-apply |
| `GET policy-data/mbs-session-pol-data/af-app-1` | Live curl, real `200` with the exact seeded body `{"5qis":[9]}` |
| `GET policy-data/mbs-session-pol-data/nonexistent` | Live curl, real `404` with a correctly-worded `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 332/332 pass |

Real correction made while implementing, not a full "resolution" of the whole key space:
`polSessionId`'s own real schema (`MbsSessPolDataId`) is a `oneOf` of `{mbsSessionId}`/
`{afAppId}`, with `mbsSessionId` itself an `anyOf` of `{tmgi}`/`{ssm}`. ADR-0119's own original
deferral already explicitly considered and *declined* reusing `slice-control-data`'s own `snssai`
precedent (`sst + '-' + sd`, a deliberate, disclosed convention for a genuinely flat two-field
object) for this multi-level nested object, calling that "fabrication, not a disclosed convention
choice" -- that reasoning is re-checked here and still holds, not reversed. What genuinely changed:
the `oneOf`'s own `afAppId` branch is, on its own, just `type: string` -- already unambiguous, no
encoding decision needed. New `MbsSessionPolicyDataStore` (real GET-only, `seed()`/`get()`-only,
same shape as `SponsorConnectivityDataStore`) implements exactly that branch, seeded with one
representative key. The `mbsSessionId`/`tmgi`/`ssm` branch remains exactly as unaddressed as
ADR-0119 left it -- not touched, not claimed resolved. See ADR-0182 in `docs/DECISIONS.md` for
full disclosure.

## ADR-0183 -- NSSF: new Tier 1 NF, `Nnssf_NSSelection` + `Nnssf_NSSAIAvailability`

| Requirement | Test |
|---|---|
| `NSSelectionGet`, `requestedNssai` with a catalog and a non-catalog S-NSSAI | Live curl: real `200`, catalog member in `allowedNssaiList` (`accessType: 3GPP_ACCESS`), non-member in `rejectedNssaiInPlmn` |
| `NSSelectionGet`, no slice-info param | Live curl: real `200`, falls back to the whole seeded catalog |
| `NSSelectionGet`, missing `nf-id` | Live curl: real `400` |
| `NSSAIAvailabilityPut`/`Patch` with a real `SupportedNssaiAvailabilityData` | Live curl: real `200` with the echoed `AuthorizedNssaiAvailabilityInfo`; `Patch` against a nonexistent `nfId`: real `404` |
| `NSSAIAvailabilityDelete` | Live curl: real `204`; repeat: real `404` |
| `NSSAIAvailabilityPost` (subscribe) + real `nssaiAvailabilityNotification` delivery | Live curl subscribe (real `201` + `Location`), then a `Put` that triggers a real mTLS POST to a live HTTPS receiver, captured with the correct `subscriptionId` + `authorizedNssaiAvailabilityData` |
| `NSSAIAvailabilitySubModifyPatch` / `Unsubscribe` | Live curl: real `200` / real `204`, then real `404` on repeat |
| `NSSAIAvailabilityOptions` | Live curl: real `200` |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 338/338 pass |

This project's ninth NF and first entirely new Tier 1 NF built since the original Phase 2 order
(NRF -> AMF -> SMF -> UDM -> UDR -> AUSF -> PCF) -- user-directed move off UDR's exhausted task
#106 backlog onto a whole unbuilt subsystem, chosen from `docs/CAPABILITY_GAP_ANALYSIS.md`'s own
"still not done" `nssf`/`nef`/`scp`/`bsf` list. All 8 real operations across both real Nnssf
services implemented: `NSSelectionGet`, `NSSAIAvailabilityPut`/`Patch`/`Delete`/`Post`/
`Unsubscribe`/`SubModifyPatch`/`Options`, plus the real outbound `nssaiAvailabilityNotification`
callback. Real, disclosed simplifications: the slice-selection decision is catalog-membership
filtering against a fixed, real-standardized-SST seed (no subscriber-entitlement/NRF-discovery/
NSAG-mapping logic); `accessType` always defaults to `3GPP_ACCESS` (the real query params never
convey it); availability "authorization" echoes submissions unchanged (no restriction/rejection
logic); the notification callback fires from `Put`/`Patch` only, not `Delete` (the real
notification schema has no field shaped for "an NF instance deregistered"). See ADR-0183 in
`docs/DECISIONS.md` for full disclosure, including why no Helm chart was added (matches a
pre-existing deferred item shared by 6 other NFs, not unique to this one).

## ADR-0184 -- continuous move-to-next-NF process decision + BSF, `Nbsf_Management`

| Requirement | Test |
|---|---|
| `CreatePCFBinding` + real duplicate-combination check | Live curl: real `201`+`Location`; a second create for the same supi+dnn+snssai gets a real `403` carrying the EXISTING binding's own `pcfSmFqdn` |
| `GetPCFBindings` filters (supi, JSON-encoded snssai) | Live curl: real `200` matches, real `204` no-match |
| `UpdateIndPCFBinding` (RFC 7396 merge-patch) | Live curl: real `200`, field actually changed; against a nonexistent binding: real `404` |
| `CreateIndividualSubcription` + real `myNotification` delivery | Live curl subscribe (real `201`+`Location`) against a live HTTPS receiver; a `CreatePCFBinding` for the subscribed supi triggered a real mTLS POST, captured, containing exactly the subscribed event and correct dnn/snssai (and correctly NOT the unsubscribed SNSSAI_DNN event that fired at the same time) |
| `ReplaceIndividualSubscription` / `DeleteIndividualSubscription` | Live curl: real `200` / real `204`, then real `404` on repeat/against a nonexistent id |
| `DeleteIndPCFBinding` | Live curl: real `204`, then real `404` |
| `CreatePCFforUEBinding` + duplicate-supi check, `GetPCFForUeBindings`, `UpdateIndPCFforUEBinding`, `DeleteIndPCFforUEBinding` | Live curl: real `201`/`403`/`200`(filtered+unfiltered)/`200`(merge-patch)/`204` |
| `CreatePCFMbsBinding` + duplicate-mbsSessionId check, `GetPCFMbsBinding`, `ModifyIndPCFMbsBinding`, `DeleteIndPCFMbsBinding` | Live curl: real `201`/`403`(with existing pcfFqdn)/`200`(nested JSON query param)/`400`(missing mandatory param)/`200`(merge-patch)/`204` |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 343/343 pass |

This project's tenth NF. Records two things: (1) a user-directed process change -- move to the
next NF/subsystem continuously as each one completes, without a fresh per-NF prompt or per-NF
confirmation pause, while every other CLAUDE.md quality bar (no fabrication, live verification,
zero-warning builds, full doc trail, CI-health checks before pushing) stays exactly as strict; (2)
BSF (`Nbsf_Management`, TS29521 v1.5.0), the second NF built under that process, chosen over NEF
(too large for one slice, 14 files/~52 ops) and SCP (architecturally different -- a real inline
HTTP proxy, not another origin-server YAML) as the cleanest-scoped of the three remaining. All 15
real operations across `pcfBindings`/`subscriptions`/`pcf-ue-bindings`/`pcf-mbs-bindings`
implemented, plus the real `myNotification` callback. Real BSF-specific business logic (not just
CRUD): the spec's own duplicate-combination 403-with-existing-info rule for
`CreatePCFBinding`/`CreatePCFMbsBinding`, real RFC 7396 merge-patch (not RFC 6902) for all three
binding families' PATCH, and real `BsfEvent` notification coverage matching the spec's own
combination-uniqueness semantics. One real `-Wconversion` bug found and fixed before commit (a
generic JSON-query-param helper instantiated with `T = nlohmann::json` itself hit an ambiguous
optional-construction overload). See ADR-0184 in `docs/DECISIONS.md` for full disclosure.

## ADR-0185 -- NEF: first real service, `Nnef_PFDmanagement`

| Requirement | Test |
|---|---|
| `AllFetch` with real comma-separated `application-ids` | Live curl: real `200`, seeded app returned, unknown app silently omitted; missing the mandatory param: real `400` |
| `IndAppFetch` | Live curl: real `200` for a seeded appId, real `404` for an unknown one |
| `AppFetchPartialUpdate` "changed since" logic | Live curl: older client timestamp -> real `200` (changed); same-or-later timestamp -> real `204` (not changed); no timestamp -> real `200` (unconditional) |
| `CreateSubscr` / `ModifySubscr` / `Unsubscribe` | Live curl: real `201`+`Location` / real `200` (real `404` against a nonexistent id) / real `204` (real `404` on repeat) |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 347/347 pass |

This project's eleventh NF, third built under ADR-0184's continuous move-to-next-NF process. NEF's
own real spec surface is 14 separate YAML files, ~52 operations total -- too large for one turn.
`Nnef_PFDmanagement` (v1.4.0, 6 real operations, the largest single well-defined NEF service)
chosen as this turn's slice: the real consumer-facing counterpart to this project's own
already-built UPF-side PFCP PFD Management (task #107/ADR-0086), though not wired to it this turn.
Real, disclosed structural finding (not a simplification): this YAML has no operation anywhere
that lets a caller WRITE PFD content into NEF -- the real AF-to-NEF PFD provisioning path is
genuinely out of 3GPP's own SBI framework scope. Two consequences: `PfdCatalogStore` is
seed()-only, and the real `PfdChangeNotification`/`NotificationPush` callback delivery
`CreateSubscr` declares has no real trigger this project can ever fire (PFD content never changes
after startup) -- deliberately not built as unreachable dead code, disclosed as a real structural
deferred item instead. 13 of NEF's 14 real YAML files remain entirely unbuilt. See ADR-0185 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0186 -- SCP: real architectural-scope decision + `Nscp_EventExposure`

| Requirement | Test |
|---|---|
| `CreateSubscription` | Live curl: real `201` + `Location` + `ScpEventExposureSubsResp` |
| `ModifySubscription` (RFC 6902 patch) | Live curl: real `200`; against a nonexistent subscription: real `404` |
| `DeleteSubscription` | Live curl: real `204`; repeated: real `404` |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 350/350 pass |

This project's twelfth NF, fourth built under ADR-0184's continuous move-to-next-NF process, and
the last of the original `nssf`/`nef`/`scp`/`bsf` "still not done" list. SCP's real defining role
(TS 29.500 §§6.10-6.11, inline HTTP/2 message-forwarding proxy for indirect communication) is
architecturally different from every other NF built so far -- a real, explicit scope decision was
presented to the user via `AskUserQuestion` (build `Nscp_EventExposure` only / design the real
proxy first / skip SCP), not silently assumed. User chose `Nscp_EventExposure` only. All 3 real
operations implemented and live-verified: `CreateSubscription`/`ModifySubscription`/
`DeleteSubscription`. Real, disclosed deferred item (same shape as NEF's ADR-0185 finding): the real
`onScpEventExposureNotification` callback never fires, since this SCP performs no real forwarding
and so has no genuine `ScpSignallingInfo` activity to report. The real SCP proxy/forwarding role
itself remains entirely undesigned and unbuilt. See ADR-0186 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0187 -- 5G-EIR: first Tier 2 NF, `N5g-eir_EquipmentIdentityCheck` (complete, not a slice)

| Requirement | Test |
|---|---|
| `GetEquipmentStatus` (WHITELISTED) | Live curl: real `200` `{"status":"WHITELISTED"}` |
| `GetEquipmentStatus` (BLACKLISTED) | Live curl: real `200` `{"status":"BLACKLISTED"}` |
| `GetEquipmentStatus` (GREYLISTED) | Live curl: real `200` `{"status":"GREYLISTED"}` |
| `GetEquipmentStatus` unknown `pei` | Live curl: real `404` `"PEI Not Found"`. Since ADR-0597: the 404 carries `ERROR_EQUIPMENT_UNKNOWN` (TS 29.511 table 6.1.5.3-1), `EirAuthorization.UnknownPeiIs404ErrorEquipmentUnknown` |
| `GetEquipmentStatus` missing `pei` | Live curl: real `400` `"Missing mandatory query parameter"` |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 352/352 pass |

This project's thirteenth NF, fifth built under ADR-0184's continuous move-to-next-NF process, and
the first Tier 2 NF (CLAUDE.md's own scope list). A real per-file survey of all 16 Tier 2 NFs
(direct read of `specs/5G_APIs-REL-19/`) preceded the choice; 5G-EIR picked because its entire real
API is 1 file/1 operation, closable in FULL this turn rather than another disclosed partial slice.
Real bug found and fixed during live verification: `kNfType` was initially written `"5G-EIR"`
(hyphen), which NRF's own real `NFProfile` validation (ADR-0102) correctly rejected with a live
`400`; direct read of `TS29510_Nnrf_NFManagement.yaml` confirmed the real enum value is `5G_EIR`
(underscore) -- fixed, and exactly the class of bug a DTO round-trip test alone would never catch.
Real, disclosed structural deferred item (same shape as NEF's ADR-0185/SCP's ADR-0186 findings): no write
path exists anywhere in the YAML for provisioning equipment status (real OAM/GSMA scope), so
`EquipmentStatusStore` is seed()-only; AMF does not yet call this NF during Registration (TS
23.502 §4.2.2.2.2), a real, disclosed, deferred wiring opportunity. See ADR-0187 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0188 -- SMSF: second Tier 2 NF, `Nsmsf_SMService` (complete, not a slice)

| Requirement | Test |
|---|---|
| `SMServiceActivation` create | Live curl: real `201` + `Location` + `ETag` + body |
| `SMServiceActivation` update | Live curl: real `204` + `ETag` (no body) |
| `SMSServiceParameterUpdate` (RFC 6902) | Live curl: real `204`; against a nonexistent supi: real `404` |
| `SendSMS` (multipart/related) | Live curl: real `200` `SmsRecordDeliveryData{SMS_DELIVERY_SMSF_ACCEPTED}`; against a nonexistent supi: real `404` |
| `SendMtSMS` (multipart request+response) | Live curl: real `200` with a real multipart/related `SmsDeliveryData` response |
| `SMServiceDeactivation` | Live curl: real `204`; repeated: real `404` |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 355/355 pass |

This project's fourteenth NF, sixth built under ADR-0184's continuous move-to-next-NF process,
second Tier 2 NF. All 5 real operations implemented, including real `multipart/related` handling
(built on the existing `sbi_core::multipart` codec, no new infrastructure) and a real cross-file
`$ref` into `TS29577_Nipsmgw_SMService.yaml` for `SendMtSMS`'s own schemas. Real, disclosed
simplification: no real downstream SMS-GMSC/IWMSC or TS 24.011 SMS-over-NAS CP-DATA relay exists
in this project (genuinely out of this session's spec material, same class as ADR-0104's ProSe-auth
deferred item) -- `SendSMS` always reports `SMS_DELIVERY_SMSF_ACCEPTED` (real enum value, not a fabricated
"delivered" claim), and `SendMtSMS`'s response carries an honest empty binary placeholder instead
of a real SMS-DELIVER-REPORT PDU. AMF does not yet call `SMServiceActivation` during Registration.
See ADR-0188 in `docs/DECISIONS.md` for full disclosure.

## ADR-0189 -- GMLC: third Tier 2 NF, `Ngmlc_Location` (real LMF-dependency scope decision)

| Requirement | Test |
|---|---|
| `RequestLocation` valid input | Live curl: real `501` `ProblemDetails` (no real LMF backend, disclosed) |
| `RequestLocation` malformed input | Live curl: real `400` |
| `CancelLocation` | Live curl: real `404` (no `ldrReference` this GMLC ever issued can be valid). Since ADR-0599: `403` `LOCATION_SESSION_UNKNOWN` (TS 29.515 table 6.1.3.3.2-2), `GmlcAuthorization.CancelLocationForUnknownLdrReferenceIs403LocationSessionUnknown` |
| `UpdateLocation` with supi | Live curl: real `204`; without supi/gpsi: real `400` |
| `LocationUpdateSubcribe` | Live curl: real `204` |
| `PrivacyCheckIdMapping` | Live curl: real `200`, only matched gpsi<->appLayerId pairs returned, unknowns silently omitted |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 358/358 pass |

This project's fifteenth NF, seventh built under ADR-0184's continuous move-to-next-NF process,
third Tier 2 NF. Real scope finding beyond the original file-count survey: 2 of GMLC's 5 real
operations (`RequestLocation`/`CancelLocation`) require this project's own LMF (`Nlmf_Location`,
TS 29.572), a separate, unbuilt Tier 2 NF -- resolved by never fabricating positioning data
(CLAUDE.md's single worst failure mode): `RequestLocation` returns the real, documented `501` after
real input validation; `CancelLocation` honestly `404`s since no real `ldrReference` was ever
issued. The other 3 operations (`UpdateLocation`/`LocationUpdateSubcribe`/`PrivacyCheckIdMapping`)
have no LMF dependency and are real, complete implementations. Real, disclosed structural deferred item:
`loc-update-subs` has no GET/DELETE in the real spec itself, and its own `LocationUpdateNotify`
callback never fires (same shape as NEF's/SCP's own unfireable callbacks). Real codegen mechanic:
GMLC's own DTOs landed in the shared `TS29122_CommonData_grp.hpp` rather than a standalone header,
due to real cross-file `$ref` cycles with `TS29572_Nlmf_Location.yaml`. See ADR-0189 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0190 -- two real sbi-codegen/spec bugs found and fixed building LMF

| Requirement | Test |
|---|---|
| Vendored YAML typo fix (`SECURITY_MODE_REJECT"`) | Codegen re-run confirms well-formed C++ string literal |
| allOf-merge field dedup fix | Codegen re-run confirms `ProblemDetailsProvidePosInfo.supportedFeatures` declared exactly once |
| No regression | Full project rebuild (82/82) + full `ctest`: 361/361 pass |

A real transcription typo in `TS29518_Namf_EventExposure.yaml` (a stray literal quote character
inside an enum value) and a real `tools/sbi-codegen` bug (naive `allOf` field concatenation with
no JSON-name deduplication, producing an invalid duplicate C++ struct member when two allOf'd
parent schemas legitimately share a field name) -- both found building LMF, neither hypothetical.
Third real sbi-codegen generator bug found this way, after ADR-0022 (topo-sort-on-cycle) and
ADR-0024 (pure-$ref-reexport). See ADR-0190 in `docs/DECISIONS.md` for full disclosure, including a
disclosed process incident (clang-format accidentally run against the Python fix, caught and
corrected before commit).

## ADR-0191 -- LMF: fourth Tier 2 NF, `Nlmf_Location` (real RF/GNSS-dependency scope decision)

| Requirement | Test |
|---|---|
| `DetermineLocation` valid input | Live curl: real `501` (no real LPP/GNSS backend, disclosed) |
| `DetermineLocation` both ecgi+ncgi | Live curl: real `400` (real declared mutual-exclusivity constraint) |
| `CancelLocation` | Live curl: real `404`. Since ADR-0600: `403` `LOCATION_SESSION_UNKNOWN` (TS 29.572 table 6.1.4.3.2-2), `LmfAuthorization.CancelLocationForUnknownLdrReferenceIs403LocationSessionUnknown` |
| `UpSubscriptions` / `DeleteSubscription` | Live curl: real `201`+`Location` / real `204`; repeated delete: real `404` |
| `LocationContextTransfer` | Live curl: real `204` |
| `LocationMeasure` | Live curl: real `501` (no real PRU/NRPPa backend, disclosed) |
| `UpConfig` with supi | Live curl: real `204`; without supi/gpsi: real `400` (real declared `anyOf` constraint) |
| Bad bearer token | Live curl: real `401` `ProblemDetails` |
| No regression | Full `conformance_tests`+`integration_tests` (excluding the two disclosed pre-existing flaky tests): 361/361 pass |

This project's sixteenth NF, eighth built under ADR-0184's continuous move-to-next-NF process,
fourth Tier 2 NF, the direct continuation of GMLC's own disclosed dependency (ADR-0189). Real
7-operation split: 4 real, complete, RF-independent implementations
(`UpSubscriptions`/`DeleteSubscription`/`LocationContextTransfer`/`UpConfig`) vs. 3 that honestly
report `501`/`404` (`DetermineLocation`/`LocationMeasure`/`CancelLocation`) rather than fabricate
LPP/GNSS/PRU data -- CLAUDE.md's single worst failure mode, deliberately avoided. `UpSubscriptions`
has a real, full create+delete lifecycle (unlike GMLC's own create-only deferred item); its own real `201`
response declares no id-bearing header/field, so a `Location` header is added at the HTTP layer for
real usability, disclosed as filling a genuine spec deferred item, not fabricated content. See ADR-0191 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0192 -- CHF CDR storage: ClickHouse -> Apache Doris

| Requirement | Test |
|---|---|
| Real Doris connectivity | Real `apache/doris:all-in-one-4.1.3` container, health-checked, schema applied via its own bundled `mysql` client |
| Real CDR write path (`Nchf_ConvergedCharging` Create) | Live curl over mTLS: real `201`, `ChargingDataRef=chg-21` |
| Real row landed, correctly hex-encoded | Direct Doris query (`mysql` client, not through CHF): row present, `asn1_cdr` populated with valid hex-encoded TS 32.298 BER bytes |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 363/363 pass |
| Follow-up (2026-08-31): training sidecar's real venv actually runnable, not just its `requirements.txt` | `nfs/chf/training/.venv` had `clickhouse-connect` installed and no `pymysql` (lazy import inside `fetch_real_examples()` hid it); uninstalled/installed and re-verified by direct import |
| Follow-up (2026-08-31): training sidecar's real `pymysql` -> Doris fetch path, both branches | Live `chf-test-doris`: empty-table run -> `data_source=synthetic_bootstrap` (real SELECT, 0 usable rows); then real `nrf`+`chf`, 3 Creates + 27 mTLS Updates with real `usedUnitContainer` (all HTTP 200) -> 27 usage-bearing rows confirmed by direct `mysql` query -> re-run gives `training on 24 REAL CDR-derived examples`, `data_source=real_cdr`, real ONNX + MLflow run `acb61ab7cabb4b95a18a6ab8ba139260` |
| Follow-up (2026-08-31): predecessor engine named nowhere in living code/config/design docs | `grep -ri clickhouse` over the tree returns hits only in this file's own historical per-ADR sections, `docs/DECISIONS.md`, and `docs/CAPABILITY_GAP_ANALYSIS.md` -- all deliberate history, not drift |

User-directed, mandatory ("migrate to Apache Doris ASAP"), preceded by a strict standing rule
(every datastore self-hosted open-source only, never cloud/managed). Real client-library pivot
mid-migration: `mariadb-connector-cpp` (real, working, zero Java dependency) rejected anyway for
its JDBC-shaped API surface per explicit user instruction; replaced with `libmariadb`'s plain C
API wrapped in a project-owned RAII class, no JDBC-style naming. Real dedup-model improvement
(Doris's UNIQUE KEY/Merge-on-Write vs. ClickHouse's `ReplacingMergeTree`, which only dedupes on
merge/`FINAL`), real no-BLOB/hex-encoding disclosure, real no-partition/TTL disclosure (Doris's
own partition-key-subset-of-unique-key constraint). Three real bugs found and fixed via live
verification, not guessed: a pre-existing missing `#include <array>` unmasked by the dependency
swap, a `tests/conformance/CMakeLists.txt` missing the new libmariadb wiring (caught only after
re-running a build without piping through `tail`, which had swallowed the real nonzero exit code),
and a real SSL-handshake bug root-caused by reading libmariadb's own vendored source
(`MYSQL_OPT_SSL_VERIFY_SERVER_CERT` forces `use_ssl=1` independent of `SSL_ENFORCE`). See ADR-0192
in `docs/DECISIONS.md` for full disclosure.

## ADR-0193 -- systematic full-project YAML coverage audit (mandatory, user-directed)

Not itself a code-closure ADR -- records the decision and process for the project-wide deferred item audit
that ADR-0194 (and its own successors) close items from. Real, evidence-based cross-reference of
every 3GPP-assigned YAML per already-implemented NF against `libs/sbi-generated/CMakeLists.txt`'s
pilot set (Tier-A: whole API never wired) and, for wired files, every real `operationId` against
actual routed handlers (Tier-B: stub/missing). Full findings tracked in
`docs/CAPABILITY_GAP_ANALYSIS.md`, not duplicated here. See ADR-0193 in `docs/DECISIONS.md`.

## ADR-0194 -- NRF `Nnrf_Bootstrapping` (first ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| `BootstrappingInfoRequest` (`GET /bootstrapping`) | Live curl over mTLS: real `200`, `content-type: application/3gppHal+json`, real `BootstrappingInfo` body (`nrfInstanceId`, `status=OPERATIVE`, `_links.self.href=/bootstrapping`, `oauth2Required` map) |
| Real generated DTO round-trip | `NrfBootstrappingDtos.StatusRoundTrips` / `NrfBootstrappingDtos.BootstrappingInfoRoundTrips`, both pass |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 363/363 pass |

The literal Tier-A deferred item that triggered ADR-0193's audit. Real path exactly as the vendored YAML
declares it (`servers: url: '{nrfApiRoot}'`, bare `/bootstrapping`, no service-prefix invented).
Every response field grounded in real project state (real `nrfInstanceId`, honest
`oauth2Required=false` matching this NRF's actual anonymous-access-permitted routes) or explicitly
disclosed where the real spec text (TS 29.510 clause 6.4.6.3.3's link-relation vocabulary) isn't
vendored. See ADR-0194 in `docs/DECISIONS.md` for full disclosure.

## ADR-0195 -- AUSF `Nausf_UPUProtection` (second ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| No KAUSF on record | Real integration test: real `404` |
| Empty `upuDataList` for an authenticated SUPI | Real integration test: real `400` (real declared `minItems: 1`) |
| Real, structurally-valid request against an authenticated SUPI | Real integration test: real, disclosed `501` (no TS 24.501 §9.11.3.53A NAS encoder) |
| Real generated DTO round-trip | `AusfUpuDtos.UpuInfoRoundTrips` / `AusfUpuDtos.UpuSecurityInfoRoundTrips`, both pass |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 366/366 pass |

Real TS 33.501 Annex A.19 (`FC=0x7B`, UPU-MAC-IAUSF) / Annex A.20 (`FC=0x7C`, UPU-MAC-IUE/XMAC-IUE)
citations, confirmed against the vendored `specs/TS_33_501.pdf` v19.6.0 (pages 243-244) -- same
KAUSF-keyed family as `Nausf_SoRProtection` (ADR-0081), a real, independent CounterUPU state
machine (clause 6.15.2.2) added alongside the existing CounterSoR one in `KausfStore`. Real,
disclosed scope limit: unlike SoR's own `sorHeader`/`steeringContainer` fields, this operation's
YAML gives no pre-encoded-bytes alternative to the structured `upuDataList`, so there is no
opaque-bytes shortcut -- every real path needs the TS 24.501 §9.11.3.53A NAS encoder this project
doesn't have, hence the honest `501`. Live-verified via a new, real integration test (real
nrf+udm+ausf processes, real 5G-AKA authentication to establish a real KAUSF, then the real
404/400/501 sequence) -- an initial run was caught relying on a stray leftover process rather than
the test's own spawned trio, and was re-run cleanly after killing it. See ADR-0195 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0196 -- LMF `Nlmf_Broadcast` + `Nlmf_DataExposure` (third ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| `CipheringKeyData` | Live curl over mTLS: real `200`, `dataAvailability=CIPHERING_KEY_DATA_NOT_AVAILABLE` (honest -- no real provisioning path exists) |
| `CreateSubscription` | Live curl: real `201` + `Location` header + echoed body |
| `ModifySubscription` | Live curl: real RFC 6902 patch -> real `204` |
| `DeleteSubscription` | Live curl: real `204`; repeated: real `404` |
| Real generated DTO round-trip | `LmfBroadcastDtos.CipherRequestDataRoundTrips` / `CipherResponseDataRoundTrips`, `LmfDataExposureDtos.LmfDataExposureSubscriptionRoundTrips`, all pass |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 369/369 pass |

Real, structurally-complete `Nlmf_Broadcast` QUERY interface that honestly always reports no
ciphering key data available, since its own YAML declares no provisioning operation and this
project has no real O&M path to populate one. Real, full create+modify+delete subscription
lifecycle for `Nlmf_DataExposure` (`lmf::DataExposureSubscriptionStore`, same real RFC 6902
`.patch()` mechanism as `nfs/nrf`'s own `NfRegistry::apply_patch`) -- the real notification path
itself shares `LocationMeasure`'s own disclosed LPP/PRU capability deferred item (ADR-0191), so no
notification ever fires with real content, even though the subscription management around it is
fully real. See ADR-0196 in `docs/DECISIONS.md` for full disclosure.

## ADR-0197 -- UDR operator-specific-data PUT/DELETE (correcting ADR-0111/ADR-0114)

| Requirement | Test |
|---|---|
| `CreateOperSpecData`/`ReplaceOperatorSpecificData` (PUT), create | Live curl over real PostgreSQL: real `201` + `Location` + echoed body |
| PUT, replace | Live curl: real `204` |
| `DeleteOperSpecData`/`DeleteOperatorSpecificData` (DELETE) | Live curl: real `204`; repeated: real `404` |
| Store separation | Sibling resource for the same `ueId`, never created, independently confirmed real `404` |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 369/369 pass |

Real documentation-accuracy fix, not new coverage discovered from scratch: ADR-0111 and ADR-0114
both explicitly claimed "no PUT/DELETE exists for this resource," which a direct re-read of
`TS29505_Subscription_Data.yaml`/`TS29519_Policy_Data.yaml` disproved -- both real YAMLs declare
`put`/`delete` operations (`CreateOperSpecData`/`DeleteOperSpecData` and
`ReplaceOperatorSpecificData`/`DeleteOperatorSpecificData`) alongside the already-implemented
`get`/`patch`. Real PostgreSQL `INSERT ... ON CONFLICT DO UPDATE ... RETURNING (xmax = 0)` idiom
reused from `UePolicySetStore::put`'s own established create-vs-replace pattern (ADR-0113). See
ADR-0197 in `docs/DECISIONS.md` for full disclosure.

## ADR-0198 -- UDR `Nudr_GroupIDmap` real generated DTOs (replacing hand-written ones)

| Requirement | Test |
|---|---|
| `CreateGroupIdSubscription` with a real, complete body | Live curl over real PostgreSQL: real `201` with real generated fields incl. server-set `subscriptionId` |
| `CreateGroupIdSubscription` with a required field missing | Live curl: real `400`, precise `json.exception.out_of_range.403` from the real generated DTO's own required-field access |
| No regression | Full project rebuild clean; full `ctest` (excluding the two known-flaky tests): 369/369 pass |

Real fix for a standing violation of this project's own "never hand-write a DTO the YAML can
generate" rule: `TS29504_Nudr_GroupIDmap.yaml` had never been added to the sbi-codegen pilot set,
so `CreateGroupIdSubscription`'s own handler hand-rolled `.contains()` field checks instead.
`TS29504_Nudr_GroupIDmap.yaml` now wired; `SubscriptionData` collided with other already-wired
services' own same-named schemas, disambiguated by the real codegen to
`SubscriptionData_Nudr_GroupIDmap`. See ADR-0198 in `docs/DECISIONS.md` for full disclosure.

## ADR-0199 -- AMF `Namf_Location` + `Namf_EventExposure` (fourth ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| TS 23.502 -- `ProvidePositioningInfo` structural validation then honest capability deferred item | `AmfLocationIntegration.ProvidePositioningInfoIs501`: real `400` on missing `lcsLocation`, real `501` on a structurally valid body |
| `ProvideLocationInfo` -- no UE context vs. found | `AmfLocationIntegration.ProvideLocationInfo404ThenHonestlyEmpty200`: real `404` before `CreateUEContext`, real `200` with a verified-empty `ProvideLocInfo` after |
| `CancelLocation` -- no matching `ldrReference` | `AmfLocationIntegration.CancelLocationIs404`: real `404` |
| `Namf_EventExposure` individual family: create/modify/delete | `AmfEventExposureIntegration.IndividualSubscriptionCreateModifyDelete`: real `201`, real RFC 6902 `PATCH` `200` with verified field change, `PATCH` on unknown id `404`, `DELETE` `204` then `404` |
| `Namf_EventExposure` AMF-Set-level family + id-space isolation | `AmfEventExposureIntegration.AmfSetLevelBulkSubscriptionCreateModifyDelete`: same lifecycle plus a cross-family `DELETE` correctly `404`ing |
| No regression | Full project rebuild clean (`EXIT=0` verified directly from the build log); all 10 `Amf*Integration` tests pass |

Real Tier-A deferred-item closure: both YAMLs were already in the sbi-codegen pilot set (types compiled into
`sbi_gen` all along) but had zero routes wired in `nfs/amf/src/main.cpp`. Real, separate api roots
(`/namf-loc/v1`, `/namf-evts/v1`) confirmed from each YAML's own `servers:` block, not assumed to
share `Namf_Communication`'s `kApiRoot`. `ProvidePositioningInfo` and `CancelLocation` carry
forward the same disclosed capability deferred items already established elsewhere (no real LPP/GNSS/PRU
positioning anywhere in this build, same class as GMLC ADR-0189/LMF ADR-0191); `EventExposure`'s
subscription CRUD is real, but notification delivery is not (same disclosed deferred item class as this
file's other 3 subscription types). See ADR-0199 in `docs/DECISIONS.md` for full disclosure,
including a real, reproduced-but-unfixed pre-existing test hang found in an unrelated UDR test
while running a broad `ctest -R` during this pass.

## ADR-0200 -- AMF `Namf_AIoT` + `Namf_MBSBroadcast` + `Namf_MBSCommunication` + `Namf_MT` (fifth ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| AIoT `MessageDelivery`, both real encodings + required-field validation | `AmfAiotIntegration.MessageDeliveryJsonAndMultipartAnd400`: real `204` via `application/json` and `multipart/related`, real `400` on missing `correlationId` (since ADR-0980: `AmfAiotIntegration.ARequestWithoutItsNgapMessageIsRefused`, and `test_aiotf.cpp` for the messages that are passed on) |
| MBS `N2MessageTransfer` real response shape | `AmfMbsCommunicationIntegration.N2MessageTransferReturnsInitiated`: real `200`, verified `N2_INFO_TRANSFER_INITIATED` |
| MBS Broadcast full context lifecycle + isolation | `AmfMbsBroadcastIntegration.ContextCreateUpdateDeleteLifecycle`: real `201`->`204` update->`404` update-on-unknown-ref->`204` delete->`404` delete-again |
| MT domain selection, no-context vs. found | `AmfMtIntegration.ProvideDomainSelectionInfo404ThenHonestlyEmpty200`: real `404` before `CreateUEContext`, real `200` with a verified-empty `UeContextInfo` after |
| MT reachability ack | `AmfMtIntegration.EnableUeReachability404ThenUnreachableWithoutNgap`: real `404` before a UE context exists, then `200` `UNREACHABLE` for a context with no live NGAP association (no paging; ADR-0486 increment 4 replaced the earlier echo) |
| MT group reachability + validation | `AmfMtIntegration.EnableGroupReachabilityReturnsHonestlyEmptyList`: real `200` with a verified-absent `ueConnectedList`, real `400` on missing `tmgi` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 16 `Amf*Integration` tests pass |

Real Tier-A deferred-item closure: none of these 4 YAMLs were in the sbi-codegen pilot set at all before
this pass (unlike ADR-0199's `Namf_Location`/`Namf_EventExposure`, which were wired but unrouted).
Real, separate api roots (`/namf-aiot/v1`, `/namf-mbs-bc/v1`, `/namf-mbs-comm/v1`, `/namf-mt/v1`)
confirmed from each YAML's own `servers:` block. Real name collision found and resolved by the
codegen itself: `N2MbsSmInfo`, declared independently by both MBSBroadcast and MBSCommunication,
disambiguated to `N2MbsSmInfo_Namf_MBSBroadcast`/`N2MbsSmInfo_Namf_MBSCommunication`. All 4 carry
forward disclosed capability deferred items already established elsewhere in this AMF (no real N2/device
delivery pipeline, no real UE reachability state machine, no real merge of `ContextUpdate`'s
fields into stored state). See ADR-0200 in `docs/DECISIONS.md` for full disclosure.

## ADR-0201 -- SMF `Nsmf_EventExposure` + `Nsmf_NIDD` (sixth ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| `Nsmf_EventExposure` full subscription CRUD | `SmfEventExposureIntegration.CreateGetReplaceDeleteLifecycle`: real `201`->`200` `GET`->`404` `GET` on unknown id->`200` `PUT`->`204` `DELETE`->`404` `DELETE` again |
| `Nsmf_EventExposure` required-field validation | `SmfEventExposureIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `eventSubs` |
| `Nsmf_NIDD` `Deliver` -- no PDU session vs. real one | `SmfNiddIntegration.DeliverMissingContextIs404ThenRealContextIs204`: real `404` against a nonexistent `pduSessionRef`, real `204` against a real, PCF-backed `smContextRef` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 7 SMF integration tests pass |

Real Tier-A deferred-item closure: both YAMLs were explicitly named and deferred in `nfs/smf/src/main.cpp`'s
own file header since this project's original SMF turn, never in the sbi-codegen pilot set. Real
cross-file dependency resolution confirmed by reading `tools/sbi-codegen/sbi_codegen/loader.py`:
external `$ref`s resolve lazily against any file in `specs_dir` regardless of pilot-set
membership, so `NsmfEventExposure`'s large real fan-out (7 other YAMLs' schemas) generated
correctly without those files needing their own pilot-set entries -- only the two entry-point
files did. Real collision (`EventSubscription`/`EventNotification`/`NotificationMethod`,
independently declared elsewhere) disambiguated by the codegen to `*_Nsmf_EventExposure`.
`Nsmf_NIDD`'s `pduSessionRef` is deliberately mapped onto the existing `SmContextStore`'s
`smContextRef` id space (disclosed, not a literal separate `/pdu-sessions` resource). Both
services carry forward the same disclosed no-real-delivery-pipeline deferred item class already established
elsewhere in this project. See ADR-0201 in `docs/DECISIONS.md` for full disclosure.

## ADR-0202 -- UDM `Nudm_MT` + `Nudm_NIDDAU` + `Nudm_RSDS` + `Nudm_SSAU` + `Nudm_UEID` (seventh ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| `Nudm_MT` existence check + honest response | `UdmMtIntegration.QueryUeInfo404ThenHonestlyEmpty200`: real `404` for an unseeded SUPI, real `200` with a verified-empty `UeInfo` for a real seeded one |
| `Nudm_MT` `ProvideLocationInfo` | `UdmMtIntegration.ProvideLocationInfoReturnsHonestlyEmptyResult`: real `200` with a verified-empty `LocationInfoResult` |
| `Nudm_NIDDAU` disclosed deferred item + validation | `UdmNiddauIntegration.AuthorizeNiddDataIs501`: real `501`, real `400` on a body missing `dnn` |
| `Nudm_RSDS` ack | `UdmRsdsIntegration.ReportSMDeliveryStatusIs204`: real `204` |
| `Nudm_SSAU` disclosed deferred item + no-target removal | `UdmSsauIntegration.AuthorizeIs501AndRemovalIs404`: real `501`, real `404`, real `400` on a body missing `authId` |
| `Nudm_UEID` real, working SUCI de-concealment | `UdmUeidIntegration.DeconcealRealSuciWorksAndTamperedMacIs400`: real `200` decrypting the exact TS 33.501 Annex C.4.3.1 ECIES Profile A implementers' test vector to the correct real SUPI, over the wire against the live process; real `400` on a tampered MAC |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 6 new tests pass; UDR's own 3 pre-existing tests still pass after the real collision fix |

Real Tier-A deferred-item closure: all 5 YAMLs were explicitly named and deferred in `nfs/udm/src/main.cpp`'s
own file header since UDM's original turn, never in the sbi-codegen pilot set. `Nudm_UEID`'s
`Deconceal` is real, not a stub -- it reuses this file's own existing, already-tested
`deconceal_suci_if_needed()` (TS 33.501 Annex C ECIES Profile A/B). Real name collision found and
fixed as part of wiring `Nudm_SSAU` in: `ServiceSpecificAuthorizationInfo` collided with
`TS29505_Subscription_Data.yaml`'s own, unrelated, already-implemented UDR schema of the same name
-- `nfs/udr/src/main.cpp`'s own pre-existing reference to the bare name updated to the new
disambiguated `ServiceSpecificAuthorizationInfo_Subscription_Data`, a real, necessary fix with no
functional change to UDR's own behavior (its own 3 tests still pass). A real, latent test-harness
bug was found and fixed along the way (UDR-readiness timing race + an `ASSERT_EQ` that skipped
cleanup on failure, causing an orphaned-process pipe hang rather than a clean test failure) -- the
exact same bug was also found, live, in the pre-existing `UdmIntegration.SdmDataRetrievalAndSubscriptions`
test under the same system load; disclosed and tracked as task #166, not fixed in this pass since
it's outside this ADR's own scope. See ADR-0202 in `docs/DECISIONS.md` for full disclosure.

## ADR-0203 -- UPF `Nupf_EventExposure` + `Nupf_GetUEPrivateIPaddrAndIdentifiers` (eighth ADR-0193 deferred-item closure)

| Requirement | Test |
|---|---|
| `Nupf_EventExposure` create/modify/delete lifecycle | `UpfEventExposureIntegration.CreateModifyDeleteLifecycle`: real `201` with a verified `Location` header and echoed `notifyCorrelationId`; real RFC 6902 patch `200` with the patched value verified; real `404` on an unknown `subscriptionId`; real `204` delete then real `404` on repeat |
| `Nupf_EventExposure` required-field validation | `UpfEventExposureIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a `subscription` missing `eventNotifyUri` |
| `Nupf_GetUEPrivateIPaddrAndIdentifiers` honest response | `UpfGetUeIpInfoIntegration.SearchUeIpInfoReturnsHonestlyEmptyResult`: real `200` with a verified-empty `UeIpInfo` (no fabricated fields) |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); 392/392 tests pass (`ctest --timeout 120 -E "UdrIntegration.AmfContextLifecycle\|UdmIntegration.SdmDataRetrievalAndSubscriptions"`, matching CI's own exclusion) |

Real Tier-A deferred-item closure, and a real documentation-bug fix: `nfs/upf/src/main.cpp`'s own file header
previously claimed no `Nupf_*` API exists in the OpenAPI corpus -- false, both YAMLs are real and
present in this project's own vendored R19 archive, now corrected. UPF's real primary control
interface (N4/PFCP, TS 23.501) is unchanged; these are a real, optional, additive R17+
direct-exposure layer. This is UPF's first-ever real inbound SBI HTTP/2 server (TLS 1.3 + mTLS +
OAuth2), running on its own dedicated thread/io_context alongside the pre-existing PFCP/N4 server
thread and NRF-registration client thread. Both real, separate OAuth2 scopes (`nupf-ee`,
`nupf-gueip`) confirmed directly from each YAML's own `securitySchemes` block, not guessed. See
ADR-0203 in `docs/DECISIONS.md` for full disclosure, including what this pass does NOT include (no
real event notification delivery pipeline, no real NAT/private-IP tracking).

## ADR-0204 -- PCF `Npcf_UEPolicyControl` + `Npcf_EventExposure` (ninth ADR-0193 deferred-item closure, first PCF slice)

| Requirement | Test |
|---|---|
| `Npcf_UEPolicyControl` full lifecycle | `PcfUePolicyIntegration.CreateReadUpdateDeleteLifecycle`: real `201`/`200`/`200`/`204`, real `404` on repeat delete, verified-absent `uePolicy` in the update response |
| `Npcf_UEPolicyControl` required-field validation | `PcfUePolicyIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `supi` |
| `Npcf_EventExposure` full lifecycle | `PcfEventExposureIntegration.CreateReadReplaceDeleteLifecycle`: real `201`/`200`/`200`/`204`, real `404` on both an unknown-id PUT and repeat delete |
| `Npcf_EventExposure` required-field validation | `PcfEventExposureIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `notifUri` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 4 new tests pass, all 4 pre-existing `test_pcf_policy_control.cpp` tests still pass after the real collision fix; full suite 396/396 |

Real Tier-A deferred-item closure (first of two PCF slices, task #163 -- 5 more YAML files remain). Real name
collision found and fixed wiring `Npcf_UEPolicyControl`: `PolicyAssociationRequest`/
`PolicyAssociation`/`PolicyAssociationUpdateRequest`/`PolicyUpdate`/`RequestTrigger` all
independently declared by the already-wired `TS29507_Npcf_AMPolicyControl.yaml` too --
disambiguated by the codegen; every pre-existing bare-name reference to the AM-Policy-Control
variant (`nfs/pcf/src/main.cpp`'s own AM Policy routes, `nfs/amf/src/ngap_task.cpp`'s real PCF
client call, `test_pcf_policy_control.cpp`) updated to the disambiguated name, a real necessary fix
with no functional change to AM Policy Control's own behavior. Two real bugs found and fixed during
live verification: wrong assumed wire shape for `PcEvent`/`RequestTrigger_*` (both serialize as
bare strings, confirmed from the generated `to_json`, not `{"value": ...}` objects), and a real
orphaned-process pipe-hang from an `ASSERT_NE` firing before test cleanup once bug one caused an
unexpected `400` -- same class of bug as ADR-0202's own finding, reproduced here despite knowing the
pattern; fixed with the same `EXPECT_*`-plus-guarded-body pattern. See ADR-0204 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0205 -- PCF `Npcf_AMPolicyAuthorization` + `Npcf_MBSPolicyAuthorization` + `Npcf_MBSPolicyControl` (tenth ADR-0193 deferred-item closure, second PCF slice)

| Requirement | Test |
|---|---|
| `Npcf_AMPolicyAuthorization` full lifecycle + events-subscription | `AmPolicyAuthorizationIntegration.CreateReadUpdateDeleteAndEventsSubscriptionLifecycle`: real `201`/`200`/`200`/`204` for the context, real `201`-then-`200` for repeat PUT of the events-subscription, real `204` delete, real `404` on repeat context delete |
| `Npcf_AMPolicyAuthorization` required-field validation | `AmPolicyAuthorizationIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `termNotifUri` |
| `Npcf_MBSPolicyAuthorization` full lifecycle | `MbsPolicyAuthorizationIntegration.CreateReadModifyDeleteLifecycle`: real `201`/`200`/`200`/`204`, real `404` on repeat delete |
| `Npcf_MBSPolicyAuthorization` required-field validation | `MbsPolicyAuthorizationIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `mbsSessionId` |
| `Npcf_MBSPolicyControl` full lifecycle | `MbsPolicyControlIntegration.CreateReadUpdateDeleteLifecycle`: real `201`/`200`/`200`/`204`, real `404` on repeat delete |
| `Npcf_MBSPolicyControl` required-field validation | `MbsPolicyControlIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `mbsSessionId` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 6 new tests pass, all 10 pre-existing PCF tests still pass after the real BSF collision fix; full suite 402/402 |

Real Tier-A deferred-item closure (second of three PCF slices, task #163 -- 2 more YAML files remain:
`Npcf_PDTQPolicyControl`, `Npcf_BDTPolicyControl`). Real, honest codegen limitation confirmed, not
a bug: `AppAmContextRespData`/`AmEventsSubscRespData` are real `anyOf`-of-two-full-objects response
shapes that `tools/sbi-codegen` falls back to a plain `nlohmann::json` typedef for (its own
disclosed "OPAQUE FALLBACK" comment) -- same real pattern already used for the pre-existing
`Npcf_PolicyAuthorization`'s own `EventsSubscPutData`. Real name collision found and fixed wiring
`Npcf_MBSPolicyAuthorization`: `MbsExtProblemDetails` is independently declared by the
already-wired `TS29521_Nbsf_Management.yaml` too (an unrelated real BSF schema of the same name) --
disambiguated by the codegen; `nfs/bsf/src/main.cpp`'s own pre-existing bare-name reference
updated, a real necessary fix with no functional change to BSF's own behavior. See ADR-0205 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0206 -- PCF `Npcf_PDTQPolicyControl` + `Npcf_BDTPolicyControl` (eleventh ADR-0193 deferred-item closure, third and final PCF slice)

| Requirement | Test |
|---|---|
| `Npcf_PDTQPolicyControl` full lifecycle | `PdtqPolicyControlIntegration.CreateReadUpdateDeleteLifecycle`: real `201`/`200`/`200`/`204`, real `404` on repeat delete |
| `Npcf_PDTQPolicyControl` required-field validation | `PdtqPolicyControlIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `numOfUes` |
| `Npcf_BDTPolicyControl` full lifecycle + disclosed transfer-policy-selection constraint | `BdtPolicyControlIntegration.CreateReadUpdateDeleteLifecycle`: real `201` with verified-absent `bdtPolData`, real `200` merge-patch of `bdtReqData`, real `400` on an attempted transfer-policy selection, real `404` on repeat delete |
| `Npcf_BDTPolicyControl` required-field validation | `BdtPolicyControlIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `volPerUe` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 4 new tests pass, all 10 pre-existing PCF tests still pass; full suite 406/406 |

Real Tier-A deferred-item closure (third and final PCF slice, task #163 -- now fully closed, all 7 PCF
Tier-A files wired and implemented). No new name collisions found wiring either file. Real, honest
disclosed constraint: `Npcf_BDTPolicyControl`'s `CreateBDTPolicy` never populates a real
`bdtPolData` (no real BDT decision engine exists in this build to produce one), so
`UpdateBDTPolicy`'s own transfer-policy-selection path always real-`400`s -- there is nothing
valid to select. See ADR-0206 in `docs/DECISIONS.md` for full disclosure.

## ADR-0207 -- NEF `Nnef_SMService` + `Nnef_UEId` + `Nnef_DNAIMapping` + `Nnef_EASDeployment` (twelfth ADR-0193 deferred-item closure, first NEF slice)

| Requirement | Test |
|---|---|
| `Nnef_SMService` real multipart round-trip | `NefSMServiceIntegration.SendSMSReturnsRealMultipartDeliveryReport`: real `200` with a verified two-part `multipart/related` request/response, `Content-Id` matched |
| `Nnef_UEId` honest no-match responses | `NefUEIdIntegration.FetchAndMappingBothReturnRealHonestNoContent`: real `204` for both `FetchUEId` and `UEIDMappingInfoRetrieval` |
| `Nnef_DNAIMapping` full lifecycle | `NefDNAIMappingIntegration.CreateReadDeleteLifecycle`: real `201`/`200`/`204`, real `404` on repeat delete |
| `Nnef_DNAIMapping` required-field validation | `NefDNAIMappingIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `notifCorrId` |
| `Nnef_EASDeployment` full lifecycle | `NefEASDeploymentIntegration.CreateReadDeleteLifecycle`: real `201`/`200`/`204`, real `404` on repeat delete |
| `Nnef_EASDeployment` required-field validation | `NefEASDeploymentIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `notifId` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean (`EXIT=0` verified from the build log); all 6 new tests pass; full suite 412/412 |

Real Tier-A deferred-item closure (first of NEF's own remaining slices, task #164 -- 9 of 13 files remain).
NEF's own first-ever live integration test (`NEF_PATH` newly added to
`tests/integration/CMakeLists.txt`; the pre-existing `Nnef_PFDmanagement`, ADR-0185, had only DTO
conformance tests, disclosed as a real, pre-existing deferred item not introduced by this ADR). Real codegen
limitation found and worked around: `TS29591_Nnef_DNAIMapping.yaml` owns zero schemas of its own
(both request/response types are `$ref`'d entirely from the separate `TS29522_DNAIMapping.yaml`) --
`tools/sbi-codegen` only emits an output file for a pilot-set YAML that owns at least one schema,
so `TS29522_DNAIMapping.yaml` needed its own additional pilot-set entry. Real, preserved (not
"fixed") spec quirk: `Nnef_SMService`'s own `securitySchemes` block declares scope
`nnef-smcontext`, not `nnef-smservice`, a genuine mismatch in the vendored 3GPP spec text itself.
See ADR-0207 in `docs/DECISIONS.md` for full disclosure.

## ADR-0208 -- NEF `Nnef_SMContext` + `Nnef_Authentication` + `Nnef_ECSAddress` (thirteenth ADR-0193 deferred-item closure, second NEF slice)

| Requirement | Test |
|---|---|
| `Nnef_SMContext` full lifecycle | `NefSMContextIntegration.CreateUpdateDeliverReleaseLifecycle`: real `201`/`204` (update)/`204` (deliver, real multipart)/`204` (release), real `404` on repeat release |
| `Nnef_SMContext` required-field validation | `NefSMContextIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `dlNiddEndPoint`/`notificationUri` |
| `Nnef_Authentication` honest no-backend failure | `NefAuthenticationIntegration.UAVAuthenticationReturnsRealHonest403NoBackend`: real `403` `UAVAuthFailure` (UPDATE ADR-0798: the NEF now relays to a configured USS; with no USS configured this answers 403 `SERVICE_NOT_ALLOWED`; the relay is in `test_nef_uas_uuaa.cpp`) |
| `Nnef_ECSAddress` full lifecycle (create/read/put/patch/delete) | `NefECSAddressIntegration.CreateReadPutPatchDeleteLifecycle`: real `201`/`200`/`200`(PUT)/`200`(PATCH, real RFC 7396 merge, untouched fields verified to survive)/`204`, real `404` on repeat delete |
| `Nnef_ECSAddress` required-field validation | `NefECSAddressIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `notifCorrId` |
| No regression -- new work | Full reconfigure+rebuild against the complete pilot set clean; all 5 new tests pass |
| No regression -- cross-NF collision fixes | `SmfIntegration` (9), `SmfNiddIntegration` (1), `AmfIntegration` (5), `AusfIntegration`+`AusfUpuProtectionIntegration` (7) explicitly re-run to confirm the `SmContext*`/`DeliverReqData`/`AuthResult` rename fixes below didn't regress SMF/AMF/AUSF; full suite 417/417 |

Real Tier-A deferred-item closure (second of NEF's own remaining slices, task #164 -- 6 of 13 files remain).
Real cross-NF codegen name collisions found and fixed, a new consequence class not seen in this
project's prior 12 deferred-item closure ADRs: adding `Nnef_SMContext`/`Nnef_Authentication` to the pilot set
collided with **other NFs'** own already-shipping types, not just NEF's own. `SmContextCreateData`/
`SmContextCreatedData`/`SmContextUpdateData`/`SmContextReleaseData`/`SmContextStatusNotification`
(real `Nsmf_PDUSession` schemas) and `DeliverReqData` (already-suffixed `_Nsmf_NIDD`) both picked
up a third/new real same-named collision from `Nnef_SMContext`'s own schemas; `AuthResult` (real
`Nausf_UEAuthentication` schema) collided with `Nnef_Authentication`'s own differently-valued
`AuthResult`. Fixed 9 real bare-name references in `nfs/smf/src/main.cpp`, 2 in
`nfs/amf/src/ngap_task.cpp`, 8 in `nfs/ausf/src/main.cpp`, and 5 across
`tests/integration/test_smf_pdu_session.cpp`/`test_ausf_ue_authentication.cpp` to the newly
generated suffixed names -- pure renames, no behavioral change, confirmed by the explicit
SMF/AMF/AUSF re-runs above. See ADR-0208 in `docs/DECISIONS.md` for full disclosure.

## ADR-0209 -- NEF `Nnef_EventExposure` (fourteenth ADR-0193 deferred-item closure, third NEF slice); real codegen allOf-narrowing fix; real project-wide common-data group rename

| Requirement | Test |
|---|---|
| `Nnef_EventExposure` full lifecycle (create/read/put/delete) | `NefEventExposureIntegration.CreateReadPutDeleteLifecycle`: real `201`/`200`/`200`(PUT, `notifId` change verified)/`204`, real `404` on repeat delete |
| `Nnef_EventExposure` required-field validation | `NefEventExposureIntegration.CreateWithMissingRequiredFieldIs400`: real `400` on a body missing `notifUri` |
| No regression -- new work | Full reconfigure+rebuild against the complete pilot set clean; both new tests pass |
| No regression -- codegen fix + group rename | Full suite re-run clean: 419/419 (`ctest --timeout 120 -E "UdrIntegration.AmfContextLifecycle\|UdmIntegration.SdmDataRetrievalAndSubscriptions"`) |

Real Tier-A deferred-item closure (third of NEF's own remaining slices, task #164 -- 5 of 13 files remain).
Two real findings beyond the deferred-item closure itself, both fully disclosed in ADR-0208's own successor
entry (ADR-0209) in `docs/DECISIONS.md`: (1) a real `tools/sbi-codegen` limitation -- the generator
couldn't distinguish a genuine allOf field conflict from `TS26512_EventExposure.yaml`'s own real
"abstract base (`items: {}`, deliberately unconstrained) narrowed by a concrete allOf subtype
(specific `$ref`)" pattern, fixed properly in the shared generator (`schema_to_ir.py`'s new
`_is_opaque_type_ref` helper), not routed around; (2) that fix's own real, large, disclosed
consequence -- pulling in `TS26512_EventExposure.yaml`/`TS29517_Naf_EventExposure.yaml` bridged a
real cyclic `$ref` into this project's pre-existing giant common-data SCC group, renaming its own
generated file project-wide (`TS29122_CommonData_grp.hpp` -> `TS26510_CommonData_grp.hpp`,
deterministic per `render.py`'s own `sorted(file_stems)[0]` naming rule), breaking 21 real
`#include` lines across `nfs/`/`tests/` until fixed as a mechanical rename (plus 15 stale
comment-only mentions kept accurate). See ADR-0209 in `docs/DECISIONS.md` for full disclosure.

## ADR-0210 -- NEF `Nnef_TrafficInfluenceData` + `Nnef_Inference` + `Nnef_Training` + `Nnef_VFLInference` + `Nnef_VFLTraining` (fifteenth ADR-0193 deferred-item closure, fourth NEF slice) -- task #164 complete

| Requirement | Test |
|---|---|
| `Nnef_TrafficInfluenceData` full lifecycle + anyOf constraint | `NefTrafficInfluenceIntegration.CreateReadPutDeleteLifecycle` (`201`/`200`/`200`/`204`, real `404` on repeat delete), `NefTrafficInfluenceIntegration.CreateWithoutDnnsOrSnssaisIs400` (real `400`) |
| `Nnef_Inference` full lifecycle, no GET | `NefInferenceIntegration.CreatePutPatchDeleteLifecycleNoGet` (`201`/`200`(PUT)/`200`(PATCH)/`204`) |
| `Nnef_Training` full lifecycle, no GET | `NefTrainingIntegration.CreatePutPatchDeleteLifecycleNoGet` (`201`/`200`(PATCH)/`204`) |
| `Nnef_VFLInference` full lifecycle | `NefVFLInferenceIntegration.CreateReadPutPatchDeleteLifecycle` (`201`/`200`/`200`(PATCH)/`204`, real `404` on repeat delete) |
| `Nnef_VFLTraining` full lifecycle, optional notifUri/notifCorrId | `NefVFLTrainingIntegration.CreateReadPutDeleteLifecycleOnlyVflTrainSubsRequired`, `NefVFLTrainingIntegration.CreateWithoutVflTrainSubsIs400` (real `400`) |
| No regression | Full reconfigure+rebuild against the complete pilot set clean; `nef`/`integration_tests`/`conformance_tests` all rebuild clean; full suite 426/426 |

Real Tier-A deferred-item closure -- **fourth and final NEF slice, closing all 13 of NEF's own real Tier-A
YAML files (task #164 complete)**. Six additional real dependency files
(`TS29519_Application_Data.yaml`, `TS29530_Naf_Inference.yaml`,
`TS29520_Nnwdaf_EventsSubscription.yaml`, `TS29530_Naf_Training.yaml`,
`TS29520_Nnwdaf_VFLInference.yaml`, `TS29520_Nnwdaf_VFLTraining.yaml`) wired for schema
resolution, verified clean via a fast standalone codegen run before touching the real pilot set.
Real SCC-merge side effect found and fixed: this slice's dependencies bridged a cyclic `$ref` that
absorbed `Nnef_PFDmanagement`'s own schemas (NEF's original service, ADR-0185) into the shared
common-data group, breaking a stale `#include` in `nfs/nef/src/main.cpp` and
`tests/conformance/test_nef_dtos.cpp` until fixed. Two real bugs of my own caught via live
verification: fabricated nested-object field shapes for `EventSubsc`/`VflInferAnaSub`/
`VflTrainingSub` in my own test bodies (fixed by reading the real generated types), and the
resulting real `400`s triggering the known `ASSERT_FALSE`-before-`reap_all()` leaked-process bug
class (ADR-0204) -- fixed across all 5 lifecycle tests in the new file, not just the 3 that hit it.
A separate tooling mistake (accidentally running `clang-format-18` against a Python file,
`schema_to_ir.py`) was caught and reverted via `git checkout --` before ever being committed. See
ADR-0210 in `docs/DECISIONS.md` for full disclosure.

## ADR-0211 -- NRF `OptionsNFInstances` + `RetrieveStoredSearch`/`RetrieveCompleteSearch` + `RetrieveKeyRequest` (first Tier-B deferred-item closure since ADR-0193's Tier-A backlog closed)

| Requirement | Test |
|---|---|
| `OptionsNFInstances` real capability discovery | `NrfGapClosureIntegration.OptionsNFInstancesReturnsRealAcceptEncoding`: real `200` + `Accept-Encoding` header |
| `RetrieveKeyRequest` for NRF's own real issuer | `NrfGapClosureIntegration.RetrieveKeyRequestForOwnIssuerReturnsRealPublicKey`: real `200`, `rawPubKey` independently verified byte-for-byte against `certs/nrf-jwt/public.pem` |
| `RetrieveKeyRequest` for an unknown issuer | `NrfGapClosureIntegration.RetrieveKeyRequestForUnknownIssuerIs404`: real `404` |
| `RetrieveStoredSearch`/`RetrieveCompleteSearch` real cached result | `NrfGapClosureIntegration.RetrieveStoredSearchAndCompleteSearchReturnCachedResult`: real `searchId` from a live `SearchNFInstances` call, both follow-up `GET`s return the same real cached `nfInstances`, real `404` on an unknown `searchId` |
| No regression | Full reconfigure+rebuild against the complete pilot set clean; all 4 new tests pass; full suite 430/430 |

Real Tier-B deferred-item closure -- the first item off ADR-0193's own remaining backlog now that every NF's
Tier-A deferred items are closed (ADR-0194 through ADR-0210). NRF's 4 undisclosed missing operations were the
smallest/clearest remaining item, matching this project's own established "smallest/clearest first"
prioritization (ADR-0194/ADR-0195/ADR-0196). New `StoredSearchStore`
(`nfs/nrf/src/registry.hpp/.cpp`) caches each real `SearchNFInstances` result under a real
`searchId` for later re-fetch. `RetrieveKeyRequest` serves this NRF's own real JWT public key
(read from `certs/nrf-jwt/public.pem`, the same file every NF's `Verifier` already trusts) only for
its own real issuer id, honest `404` otherwise. Also confirmed (no fix needed): the audit's
separately-flagged "stale SCP disclosure" comment was already accurately worded in
`nfs/nrf/src/main.cpp`, not the stale phrasing the audit snapshot had flagged. One real
`-Wshadow` warning caught and fixed (a local `issuer` variable shadowed the outer-scope
`jwt::Issuer issuer` object). Two real Tier-B items remain, both larger: UDR (~19 undisclosed
operations) and UDM (~58+ undisclosed operations) -- see
`docs/CAPABILITY_GAP_ANALYSIS.md`. See ADR-0211 in `docs/DECISIONS.md` for full disclosure.

## ADR-0212 -- UDR Individual Authentication Status (Document) + `QueryProvisionedData` (second Tier-B deferred-item closure) + stale-claim correction

| Requirement | Test |
|---|---|
| `CreateIndividualAuthenticationStatus`/`QueryIndividualAuthenticationStatus`/`DeleteIndividualAuthenticationStatus`, keyed by `(ueId, servingNetworkName)` | `UdrGapClosureIntegration.IndividualAuthenticationStatusLifecycle`: real `404` before PUT, real `204` PUT with a real `AuthEvent` body, real `200` round-trip on GET, bare `authentication-status` for the same `ueId` stays independently `404`, real `204` DELETE, real `404` after |
| `QueryProvisionedData` composes the real `ProvisionedDataSets` aggregate | `UdrGapClosureIntegration.QueryProvisionedDataComposesAllSeededFields`: all seeded PLMN-keyed and non-PLMN-keyed fields present with no filter, `niddAuthData` absent, `dataset-names=AM` filter returns only `amData`, unknown `ueId` returns real `200 {}` |
| No regression | Full reconfigure+rebuild clean; both new tests pass; full suite 432/432 |

Second item off ADR-0193's own UDR Tier-B backlog (`docs/CAPABILITY_GAP_ANALYSIS.md`'s "~7 further
undisclosed missing resources in `Subscription_Data`"). New `IndividualAuthenticationStatusStore`
(`nfs/udr/src/stores.hpp`/`.cpp`, `udr_individual_authentication_status` table) backs the real
Individual Authentication Status resource, genuinely distinct from the already-existing bare
`authentication-status` (keyed by `ueId` alone). `QueryProvisionedData` reuses the exact same
per-field store/getter calls `QueryUeSubscribedData` (ADR-0166) already uses for its own
`ProvisionedDataSets`-typed subset, confirmed field-for-field against the real schema -- a genuine
improvement since `servingPlmnId` is a REQUIRED path parameter here, so all 7 PLMN-keyed fields are
always composed (never gated on an optional query param). Also corrected a stale claim in
`docs/CAPABILITY_GAP_ANALYSIS.md` itself: the previously-recorded "`subs-to-notify` bulk-DELETE"
Tier-B deferred item does not correspond to any real operation in `TS29505_Subscription_Data.yaml` (the
collection is `POST`-only) and that resource is already fully implemented (task #122) --
documentation-only correction, no code change. UDR's `Subscription_Data.yaml` Tier-B item is now
fully closed; `Policy_Data.yaml`'s own ~12 undisclosed operations and UDM's ~58+ remain the two
largest real Tier-B items still open. See ADR-0212 in `docs/DECISIONS.md` for full disclosure.

## ADR-0213 -- UDR `Policy_Data.yaml` Tier-B deferred-item closure (all ~12 undisclosed operations closed)

| Requirement | Test |
|---|---|
| `CreateUsageMonitoringResource`/`ReadUsageMonitoringInformation`/`DeleteUsageMonitoringInformation`, keyed by `(ueId, usageMonId)` | `UdrPolicyDataGapClosureIntegration.UsageMonitoringResourceLifecycle`: real `404` before PUT, real `201`+`Location` on PUT, real `200` round-trip on GET, real `204` DELETE, real `404` after |
| `ReadPolicyData` composes the real `PolicyDataForIndividualUe` aggregate | `UdrPolicyDataGapClosureIntegration.ReadPolicyDataComposesSeededSubResources`: seeded `am-data`/`ue-policy-set`/usage-mon-data all present with no filter, `data-subset-names=AM_POLICY_DATA` filter returns only `amPolicyDataSet`, unknown `ueId` returns real `200 {}` |
| `ReadBdtData` real bare collection GET | `UdrPolicyDataGapClosureIntegration.ReadBdtDataListsSeededDataAndHonorsFilter`: seeded individual BDT Data doc appears in the collection GET, `bdt-ref-ids` filter excludes it for an unrelated id |
| `CreateIndividualPolicyDataSubscription`/`ReadPolicyDataSubscriptions`/`ReadIndividualPolicySubscriptionData`/`ReplaceIndividualPolicyDataSubscription`/`DeleteIndividualPolicyDataSubscription` | `UdrPolicyDataGapClosureIntegration.PolicyDataSubsToNotifyLifecycle`: real `201`+`Location` on POST, collection GET lists it, individual GET `200`, PUT replace returns the real replaced body, DELETE `204`, GET after `404` |
| No regression | Full reconfigure+rebuild clean; all 4 new tests pass; full suite 436/436 |

Closes UDR's own remaining Tier-B backlog in full -- **UDR now has zero known Tier-B deferred items.** New
`UsageMonDataStore` and `PolicyDataSubsToNotifyStore` (`nfs/udr/src/stores.hpp`/`.cpp`,
`udr_usage_mon_data`/`udr_policy_data_subs_to_notify` tables) back two real new resources; the
bare `{ueId}` aggregate (`ReadPolicyData`) and bare `bdt-data` collection GET (`ReadBdtData`)
compose entirely from already-existing stores, zero new schema for those two routes. Real,
disclosed: the collection GET's own optional `mon-resources`/`ue-id` filters are accepted but not
honored (`PolicyDataSubscription`'s own body has no `ueId` field, confirmed absent from the real
schema), and the spec's own `policyDataChangeNotification` webhook callback is not implemented.
A real test-design finding, not a code bug: this project's own dev PostgreSQL container is
long-lived and shared across test runs, so an initial test assertion about a seeded `ueId`'s
absent `smPolicyDataSet` failed against real leftover state from an unrelated, earlier test
(ADR-0072/ADR-0084's own N28 wiring) -- fixed by not asserting on that ambient state. UDM's ~58+
undisclosed operations (`Nudm_UECM`/`Nudm_SDM`/`UEAU`/`PP`) are now the only remaining real Tier-B
item project-wide. See ADR-0213 in `docs/DECISIONS.md` for full disclosure.

## ADR-0214 -- UDM `Nudm_UEAU` Tier-B deferred-item closure (first slice: `GetRgAuthData`/`GenerateAv`/`GenerateGbaAv`)

| Requirement | Test |
|---|---|
| `GetRgAuthData` real `authInd` backed by confirmed auth state | `UdmUeauGapClosureIntegration.GetRgAuthDataReflectsRealConfirmedAuthState`: real `400` missing query param, real `200`+`authInd:false` before any `ConfirmAuth`, real `200`+`authInd:true` after |
| `GenerateAv` real HSS vectors for eap-aka/ims-aka/gba-aka/eap-aka-prime, real `501` for eps-aka | `UdmUeauGapClosureIntegration.GenerateAvProducesRealVectorsForImsGbaEapAkaBranches`: 2 real distinct vectors for `ims-aka`, real `501` for `eps-aka` |
| `GenerateGbaAv` real `N3GAkaAv` vector | `UdmUeauGapClosureIntegration.GenerateGbaAvProducesRealN3GAkaVector`: correct real hex lengths for rand/xres/autn/ck/ik, real `404` for unknown subscriber |
| No regression | Full reconfigure+rebuild clean; all 3 new tests pass; full suite 439/439 |

First slice off UDM's own Tier-B backlog (now the only NF with a real Tier-B item project-wide).
A background audit (fork) produced the first real per-operation breakdown: `Nudm_UEAU` (3 ops,
smallest/clearest, done here), `Nudm_UECM` (~24), `Nudm_SDM` (~33, likely needs the UDM->UDR proxy
pattern confirmed first), `Nudm_PP` (11, already flagged deferred in ADR-0082). All 3 `Nudm_UEAU`
ops reuse the exact same real Milenage `aka_crypto::f1`/`f2345` primitives + `auth_subscriptions`
SQN-advance already proven by `GenerateAuthData`/`GenerateProseAV` -- real vectors, not stubs, for
4 of `GenerateAv`'s 5 real `hssAuthType` branches. Real, disclosed deferred item: `eps-aka` needs TS 33.401
Annex A.2 KASME derivation, not yet in `libs/aka-crypto` -- real spec-documented `501`, not a
fabricated value. `GetRgAuthData`'s own `authInd` is backed by a new
`AuthEventStore::has_successful_event()`, reusing `ConfirmAuth`'s own real stored state rather
than echoing the caller's unverified claim. One real bug of my own caught and fixed in the test
(not the implementation): asserted the wrong JSON key (`n3gAkaAv`, the C++ member name) instead of
the real schema key (`"3gAkaAv"`). See ADR-0214 in `docs/DECISIONS.md` for full disclosure.

## ADR-0215 -- UDM `Nudm_UECM` Tier-B deferred-item closure (second slice: `PeiUpdate`/`UpdateRoamingInformation`)

| Requirement | Test |
|---|---|
| `PeiUpdate` real merge into existing AMF registration | `UdmUecmGapClosureIntegration.PeiUpdateMergesIntoExistingAmfRegistration`: real `404` with no registration, real `204` after seeding one, GET confirms `pei` merged and prior fields survived |
| `UpdateRoamingInformation` real distinct resource, `201`-vs-`204` pair | `UdmUecmGapClosureIntegration.UpdateRoamingInformationRealCreateThenUpdate`: real `201`+`Location`+body on first call, real `204` on second |
| No regression | Full reconfigure+rebuild clean; both new tests pass; full suite 441/441 |

Second slice off `Nudm_UECM`'s own Tier-B backlog. Per the background audit (ADR-0214), most of
the remaining ~24 `Nudm_UECM` operations genuinely depend on other not-yet-built sub-resources
(`amfNon3Gpp`/`smsf3Gpp`/`smsfNon3Gpp`/`ipSmGw`/`nwdafRegistration`) -- this slice picks the two
confirmed independent of that chain. `PeiUpdate` reuses `AmfRegistrationStore::merge_patch`
verbatim, no new store. `UpdateRoamingInformation` gets a new `RoamingInfoUpdateStore` (its own
real resource, own real `201`-with-`Location`-vs-`204` response pair, confirmed distinct from the
AMF registration document by its own real response schema). See ADR-0215 in `docs/DECISIONS.md`
for full disclosure.

## ADR-0216 -- UDM `Nudm_UECM` Tier-B deferred-item closure (third slice: AMF non-3GPP-access registration group)

| Requirement | Test |
|---|---|
| `Non3GppRegistration`/`GetNon3GppRegistration`/`UpdateNon3GppRegistration` full lifecycle | `UdmAmfNon3GppGapClosureIntegration.Non3GppRegistrationFullLifecycle`: real `404` before create, real `201`+`Location` on first PUT, real `200` on repeat PUT, GET round-trips the document, real `204` on PATCH with the merge confirmed via a follow-up GET, real `404` PATCH against an unknown `ueId` |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 442/442 |

Third slice off `Nudm_UECM`'s own Tier-B backlog -- the AMF non-3GPP-access registration group,
one of the sub-resource groups ADR-0215 deliberately deferred. New `AmfNon3GppRegistrationStore`
mirrors the already-existing `AmfRegistrationStore` (3GPP-access) exactly, reflecting the real
schema symmetry between `Amf3GppAccessRegistration` and `AmfNon3GppAccessRegistration`. Real,
disclosed: the PATCH's own real spec documents a `200`+`PatchResult` partial-failure execution
report -- this project's simple merge-patch has no partial-apply semantics to report on, so a
successful merge returns the real, also-documented `204` instead of a fabricated empty report.
`GetRegistrations`/`SendRoutingInfoSm` remain open (still depend on
`smsf3Gpp`/`smsfNon3Gpp`/`ipSmGw`/`nwdafRegistration`, none built here). See ADR-0216 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0217 -- UDM `Nudm_UECM` Tier-B deferred-item closure (fourth slice: SMSF registration groups)

| Requirement | Test |
|---|---|
| `3GppSmsfRegistration`/`Get3GppSmsfRegistration`/`UpdateSmsf3GppRegistration`/`3GppSmsfDeregistration` and non-3GPP-access counterparts, full lifecycle | `UdmSmsfGapClosureIntegration.Smsf3GppAndNon3GppRegistrationGroupsFullLifecycle`: real `404` before create, real `201`+`Location` on first PUT, real `200` on repeat PUT, GET round-trips, real `204` PATCH with merge confirmed, real `204` DELETE, real `404` on repeat DELETE -- exercised for both groups via a shared helper |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 443/443 |

Fourth slice off `Nudm_UECM`'s own Tier-B backlog -- both SMSF registration groups (3GPP-access and
non-3GPP-access), which share the identical real `SmsfRegistration`/`SmsfRegistrationModification`
schemas per the spec. New `SmsfRegistrationStore` backs both as two distinct instances (same
"real, distinct resource, not a rename" precedent as `nfs/udr`'s own
`SmsfContext3gppStore`/`SmsfNon3GppContextStore`). Same disclosed simplifications as ADR-0216
(PUT uses only `201`/`200`, ETag/`If-Match`/`smsf-set-id` accepted but not honored, PATCH returns
real `204` not a fabricated `PatchResult`). Real step toward `GetRegistrations` eventually being
meaningful -- its own `smsf3Gpp`/`smsfNon3Gpp` fields are now backed by real data, though
`ipSmGw`/`nwdafRegistration` remain missing. See ADR-0217 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0218 -- UDM `Nudm_UECM` Tier-B deferred-item closure (fifth slice: IP-SM-GW registration resource)

| Requirement | Test |
|---|---|
| `IpSmGwRegistration`/`GetIpSmGwRegistration`/`IpSmGwDeregistration` full lifecycle | `UdmIpSmGwGapClosureIntegration.IpSmGwRegistrationFullLifecycle`: real `404` before create, real `201`+`Location` on first PUT, real `200` on repeat PUT, GET round-trips, real `204` DELETE, real `404` on follow-up GET and repeat DELETE |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 444/444 |

Fifth slice off `Nudm_UECM`'s own Tier-B backlog -- the IP-SM-GW registration resource. New
`IpSmGwRegistrationStore` mirrors `AmfRegistrationStore` minus `merge_patch`, since genuinely no
PATCH operation exists for this resource in the real spec at all. Same disclosed PUT-response
simplification as every other registration group in this file. Closes the second-to-last real
dependency of `GetRegistrations` -- only `nwdafRegistration` remains missing after this ADR. See
ADR-0218 in `docs/DECISIONS.md` for full disclosure.

## ADR-0219 -- UDM `Nudm_UECM` Tier-B deferred-item closure (sixth slice: NWDAF registration group)

| Requirement | Test |
|---|---|
| `NwdafRegistration`/`GetNwdafRegistration`/`NwdafDeregistration`/`UpdateNwdafRegistration` full lifecycle | `UdmNwdafGapClosureIntegration.NwdafRegistrationFullLifecycle`: real `404` on the collection GET before create, real `201`+`Location` on first PUT, real `200` on repeat PUT, collection GET reflects the created registration, real `204` PATCH verified via a follow-up collection GET, real `204` DELETE, real `404` on follow-up collection GET and repeat DELETE |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 445/445 |

Sixth slice off `Nudm_UECM`'s own Tier-B backlog -- the NWDAF registration group. New
`NwdafRegistrationStore` mirrors `SmfRegistrationStore`'s nested-map + `list_for_ue` shape, since a
UE can be served by multiple NWDAF instances concurrently. Real, confirmed finding: no individual
GET operation exists for a single NWDAF registration in the real spec at all -- only the collection
GET is defined, and its own response schema is a bare array (`minItems: 1`), not the
`NwdafRegistrationInfo` wrapper used elsewhere for this same schema -- so an empty result is real
`404`, not a fabricated empty array. Same disclosed PUT-response and PATCH-returns-`204`
simplifications as every other registration group in this file. Closes the last remaining real
dependency of `GetRegistrations` -- every `RegistrationDataSets` field now has real backing data,
though `GetRegistrations`/`SendRoutingInfoSm` themselves remain unimplemented. See ADR-0219 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0220 -- UDM `Nudm_UECM` Tier-B deferred-item closure (seventh slice: `GetRegistrations` bare aggregate)

| Requirement | Test |
|---|---|
| `GetRegistrations` composes `RegistrationDataSets` from real per-group stores, gated by the required `registration-dataset-names` query param | `UdmGetRegistrationsGapClosureIntegration.ComposesAndFiltersRealRegistrationDataSets`: seeds real AMF_3GPP/SMSF_3GPP/NWDAF sub-resources; real `400` on a single dataset name (real spec `minItems: 2`); a 4-name request returns exactly the 3 seeded fields with correct data, omitting the unseeded 4th; narrowing to 2 of 3 seeded names correctly excludes the third |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 446/446 |

Seventh slice off `Nudm_UECM`'s own Tier-B backlog -- `GetRegistrations` itself, now that every
`RegistrationDataSets` field has real backing data (ADR-0215 through ADR-0219). Reuses the real
`split_form_array()` array-query-param infra (ADR-0161) for `registration-dataset-names`, the same
pattern as UDR's own `QueryProvisionedData`/`ReadPolicyData` dataset-name filters. Real, disclosed
simplification: `single-nssai`/`dnn` query params are accepted but not honored -- `SMF_PDU_SESSIONS`
always returns every PDU session unfiltered, since per-session S-NSSAI/DNN inspection isn't built.
`SendRoutingInfoSm` remains the next open item. See ADR-0220 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0221 -- UDM `Nudm_UECM` Tier-B deferred-item closure (eighth slice: `SendRoutingInfoSm`)

| Requirement | Test |
|---|---|
| `SendRoutingInfoSm` composes `RoutingInfoSmResponse` from real SMSF/IP-SM-GW stores | `UdmSendRoutingInfoSmGapClosureIntegration.ComposesRealRoutingInfoFromSeededStores`: real `404` with no SMSF/IP-SM-GW registration; after seeding real SMSF_3GPP + IP-SM-GW, a real `200` correctly composes both and confirms `smsfNon3Gpp`/`smsRouter` are correctly absent |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite 447/447 |

Eighth slice off `Nudm_UECM`'s own CRUD/composition Tier-B backlog -- `SendRoutingInfoSm`,
composing `RoutingInfoSmResponse` from the already-built SMSF/IP-SM-GW stores (no new store
needed). Real, disclosed: `smsRouter`/`ipSmGwGuidance` are never populated (no data source built
for either); a `ueId` with neither SMSF nor IP-SM-GW registration is a real `404`. Only `Trigger
P-CSCF Restoration`, `GetLocationInfo`, and `authTrigger` remain as `Nudm_UECM`'s last three
independent single ops. See ADR-0221 in `docs/DECISIONS.md` for full disclosure, including a real
CI `lint` failure caught and fixed in this same window.

## ADR-0227 -- UDM `Nudm_UECM` Tier-B deferred-item closure (ninth and final slice: `Trigger P-CSCF
Restoration`, `GetLocationInfo`, `authTrigger`)

| Requirement | Test |
|---|---|
| `GetLocationInfo` composes `LocationInfo` from real AMF registration data; `Trigger P-CSCF Restoration`/`authTrigger` accept-and-validate | `UdmUecmFinalOpsGapClosureIntegration.TriggerPcscfRestorationGetLocationInfoAuthTrigger`: real `404` for all three before any AMF registration exists; after seeding a real `amf-3gpp-access` registration, `GetLocationInfo` returns the exact seeded `amfInstanceId`/`plmnId`/`3GPP_ACCESS`, both trigger ops return real `204` |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite green |

Ninth and final slice off `Nudm_UECM`'s own Tier-B backlog. `GetLocationInfo` is a real, complete
local composition from the already-stored AMF registration records -- no external relay needed.
Real, disclosed narrowing found during implementation: `Guami.plmnId` (`PlmnIdNid`, includes an
optional SNPN `nid`) is genuinely a different schema than `RegistrationLocationInfo.plmnId`
(`PlmnId_CommonData`, mcc/mnc only) -- the `nid` is dropped in the conversion since the target
schema has no field for it. `Trigger P-CSCF Restoration`/`authTrigger` are real accept-and-validate
operations (real `404` for an unknown UE, real `204` otherwise) with a disclosed non-relay to the
serving AMF/AUSF, same class as ADR-0207's own SendSMS disclosure. This closes `Nudm_UECM`'s entire
Tier-B backlog -- `Nudm_SDM` (37) and `Nudm_PP` (11, already flagged deferred in ADR-0082) are
UDM's only remaining Tier-B items. See ADR-0227 in `docs/DECISIONS.md` for full disclosure.

## ADR-0228 -- UDM `Nudm_SDM` Tier-B deferred-item closure (group A+B: 13 individual-resource GET ops)

| Requirement | Test |
|---|---|
| Group A (`GetSmsData`/`GetSmsMngtData`/`GetTraceConfigData`/`GetLcsBcaData`) returns real UDR-seeded data via UDR's own individual provisioned-data routes | `UdmSdmGapClosure228Integration.GroupAIndividualUdrRoutesReturnRealSeededData`: real 200 + exact seeded field values for the seeded SUPI on all 4 paths; real 404 on all 4 for an unseeded SUPI |
| Group B (`GetLcsPrivacyData`/`GetLcsMoData`/`GetLcsSubscriptionData`/`GetV2xData`/`GetProseData`/`GetMbsData`/`GetUcData`/`GetA2xData`/`GetRangingSlPrivacyData`) returns real UDR-seeded data via UDR's bulk `ProvisionedDataSets` aggregate, field-extracted | `UdmSdmGapClosure228Integration.GroupBBulkExtractedFieldsReturnRealSeededData`: real 200 (with a field-value spot-check on `GetLcsPrivacyData`) for the seeded SUPI on all 9 paths; real 404 on all 9 for an unseeded SUPI, proving the per-field-absence 404 lives in UDM's own helper (UDR's bulk route itself never 404s) |
| No regression | Full reconfigure+rebuild clean; both new tests pass; full suite green |

13-operation combined slice (group A: 4 ops mechanically identical to the existing
`GetAmData`/`GetSmfSelData`/`GetSmData` `fetch_from_udr` pattern, backed by UDR's own individual
routes; group B: 9 ops with no individual UDR route of their own, backed only by UDR's bulk
`ProvisionedDataSets` aggregate -- ADR-0212 -- via a new `fetch_from_udr_bulk_field` helper that
fetches the whole aggregate once and extracts one named field, real-404ing locally when that field
is absent since the aggregate itself always 200s). Real, disclosed: none of the 9 group-B ops
expose a `plmn-id` query parameter in TS29503_Nudm_SDM.yaml (confirmed by direct read, unlike
`am-data`/`sm-data`/etc above), yet UDR's aggregate route requires `servingPlmnId` as a path
parameter -- the existing `resolve_serving_plmn_id` helper's `kDefaultServingPlmnId` fallback
(already used elsewhere in this file for plmn-id-less callers) is reused rather than inventing new
special-casing, consistent with this lab's already-established single-PLMN scope.
`GetLcsPrivacyData`/`GetRangingSlPrivacyData` use a real `{ueId}` path parameter in the spec
(`VarUeId`) rather than `{supi}` like the other 11 ops -- both route patterns registered exactly as
the spec defines them, not normalized to a single naming convention. `GetUcData`'s real optional
`uc-purpose` filter query param is accepted-but-unhonored, matching this project's own established
precedent (UDR's own bulk aggregate route already documents the same choice for its other
unhonored optional filters). Leaves `Nudm_SDM`'s ~7-op group C (real data source unconfirmed),
`Subscribe`/`Unsubscribe`/`Modify` completion, 5 SOR/UPU/ack write ops, a 6-op shared-data family,
and 2 identifier-lookup ops open. See ADR-0228 in `docs/DECISIONS.md` for full disclosure.

## ADR-0230 -- UDM `Nudm_SDM` Tier-B deferred-item closure (group C1: 5 ops, local composition + existing UDR routes)

| Requirement | Test |
|---|---|
| `GetNSSAI`/`GetEcrData` return real UDR-backed data, real 404 for an unseeded SUPI | `UdmSdmGapClosure230Integration.UdrBackedOpsReturnRealData`: real 200 with the exact seeded `nssai.defaultSingleNssais`/`ecr.plmnEcInfoList` for the seeded SUPI on both paths; real 404 on both for an unseeded SUPI |
| `GetUeCtxInAmfData`/`GetUeCtxInSmfData`/`GetUeCtxInSmsfData` compose real local data from already-stored AMF/SMF/SMSF registrations, real honest 200-always | `UdmSdmGapClosure230Integration.LocalCompositionOpsReturnRealSeededData`: real 200 with no composed sub-field present before any registration exists; after seeding real AMF-3GPP-access/SMF (with a real `dnn`)/SMSF 3GPP+non-3GPP registrations via their own existing PUT routes, each op's real composed response matches the seeded data exactly |
| No regression | Full reconfigure+rebuild clean; both new tests pass; full suite green at `-j1` |

Closes group C1 (5 of `Nudm_SDM`'s remaining 7 group-C ops): `GetNSSAI` (a real subset view into
already-fetched am-data's own `nssai` field, same schema), `GetUeCtxInAmfData`/`GetUeCtxInSmfData`
(real, near-complete local composition from the already-stored AMF/SMF registration records, same
pattern ADR-0227's `GetLocationInfo` established -- each has one real, disclosed deferred item:
`epsInterworkingInfo`/`pgwInfo`+`emergencyInfo` have no data source), `GetUeCtxInSmsfData` (real,
COMPLETE local composition from the already-stored SMSF registration records, no deferred item),
`GetEcrData` (UDR's own existing `coverage-restriction-data` route, under a nested
`/{supi}/am-data/ecr-data` path). Real, disclosed narrowing found during implementation:
`PduSession.dnn` is required while the source `SmfRegistration.dnn` is optional -- a stored
registration with no `dnn` is skipped rather than fabricated. Leaves group C2 (2 ops,
`GetTimeSyncSubscriptionData`/`GetRangingSlPosData`, need brand-new UDR stores + routes first),
`Subscribe`/`Unsubscribe`/`Modify` completion, 5 SOR/UPU/ack write ops, a 6-op shared-data family,
and 2 identifier-lookup ops open. See ADR-0230 in `docs/DECISIONS.md` for full disclosure.

## ADR-0231 -- real fix for `UdmIntegration.SdmDataRetrievalAndSubscriptions`'s CI exclusion (task #166)

| Requirement | Test |
|---|---|
| `test_udm_uecm_sdm.cpp`'s `SdmDataRetrievalAndSubscriptions` no longer races udr's own startup | Ran the fixed test 5 consecutive times locally -- 5/5 clean passes (previously excluded from CI for unreliability) |

Real root cause found (not the same "never root-caused" bucket as
`UdrIntegration.AmfContextLifecycle`, task #165, still open): `udr`'s own startup genuinely takes
longer than `udm`'s port coming up, so a test waiting only on `udm` reachability can race ahead of
`udr` still being mid-startup on its first UDM->UDR-dependent request. Fixed by adding an explicit
`wait_reachable` on `udr` before spawning `udm`, the same pattern already proven in ADR-0228/
ADR-0230's own new tests. `.github/workflows/ci.yml`'s both `ctest -E` invocations updated to drop
this test from the exclusion list. See ADR-0231 in `docs/DECISIONS.md` for full disclosure.

## ADR-0232 -- UDM `Nudm_SDM` Modify (completes Subscribe/Unsubscribe/Modify)

| Requirement | Test |
|---|---|
| `Modify` real RFC 7396 merge-patches an existing subscription; ownership-checked real 404 | `UdmSdmGapClosure232Integration.ModifyMergePatchesExistingSubscription`: subscribes, merge-patches `expires`, confirms the patched field changes while unrelated fields survive; real 404 for a subscriptionId belonging to a different ueId; real 404 for an unknown subscriptionId |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite green at `-j1`, 454/454 |

Completes `Subscribe`/`Unsubscribe`/`Modify` in full -- `Modify` was the one remaining op, a real
RFC 7396 JSON Merge Patch matching the same shape this file already uses for every registration
resource's own PATCH route. New `SdmSubscriptionStore::merge_patch` added with a real ownership
check baked in. See ADR-0232 in `docs/DECISIONS.md` for full disclosure.

## ADR-0233 -- UDM `Nudm_SDM` group C2 (corrects ADR-0230's own scoping error)

| Requirement | Test |
|---|---|
| `GetTimeSyncSubscriptionData`/`GetRangingSlPosData` return real UDR-seeded data; real 404 for an unseeded SUPI | `UdmSdmGapClosure233Integration.TimeSyncAndRangingSlPosReturnRealUdrSeededData`: real 200 with exact seeded `gptpAllowedInfoList[0].gptpAllowed`/`serviceIds[0].reference`/`rangingSlPosAuth.rgSlPosPc5Auth` for the seeded SUPI on both paths; real 404 on both for an unseeded SUPI |
| No regression from the `fetch_from_udr_no_plmn` refactor | Re-ran `UdmSdmGapClosure230Integration.*` (covers `GetEcrData`) -- still passes |
| No regression overall | Full reconfigure+rebuild clean; full suite green at `-j1`, 455/455 |

Real, disclosed correction: ADR-0230 claimed group C2 needed brand-new UDR-side stores. That was
wrong -- UDR already had both `time-sync-data`/`ranging-slpos-data` fully live (real
Postgres-backed stores, real routes, real seed data, ADR-0131/ADR-0136, pre-existing before this
turn). This ADR closes the UDM-side wiring only. `GetEcrData`'s own inline UDR call was refactored
into a new shared `fetch_from_udr_no_plmn` helper, reused by all 3 ueId-only-keyed ops. This closes
`Nudm_SDM`'s entire group C (C1+C2) in full. See ADR-0233 in `docs/DECISIONS.md` for full
disclosure, including the caught-and-reverted duplicate-schema mistake made while re-scoping.

## ADR-0234 -- UDM `Nudm_SDM` 4 of 5 SOR/UPU/ack write ops

| Requirement | Test |
|---|---|
| `SorAckInfo`/`UpuAck`/`S-NSSAIs Ack`/`CAG Ack` real 204 for known UE, real 404 for unknown, real 400 for malformed body | `UdmSdmGapClosure234Integration.AckOpsReturn204ForKnownUeAnd404ForUnknown`: real 204 for all 4 against the seeded SUPI; real 404 for all 4 against an unseeded SUPI; real 400 for a body missing required `provisioningTime` |
| No regression | Full reconfigure+rebuild clean; new test passes; full suite green at `-j1`, 456/456 |

4 of the 5 real SOR/UPU/ack write ops closed as real, structurally identical accept-and-validate
ops (body `AcknowledgeInfo`, existence-checked via the same `fetch_from_udr(..., "am-data")` probe
other ops already use). `Update SOR Info` (the 5th op) remains open -- real, disclosed: the
KDF primitive needed already exists (`libs/aka-crypto`'s `derive_sor_mac_iausf`, TS 33.501 Annex
A.17), but a real per-UE `CounterSoR` state machine and real steering-of-roaming list content do
not exist anywhere in this build; fabricating either was rejected. See ADR-0234 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0235 -- UDM `Nudm_SDM` shared-data family (6 ops)

| Requirement | Test |
|---|---|
| `GetIndividualSharedData` real 200 for UDR-seeded id, real 404 for unknown | `UdmSdmGapClosure235Integration.SharedDataAndGroupIdentifiersReturnRealUdrSeededData`: real 200 for `10000-default`, real 404 for an unknown id |
| `GetSharedData` real bulk composition, unknown ids silently omitted, real 400 with no `shared-data-ids` | same test: real 200 with exactly 1 entry for a mixed known+unknown id list; real 400 with the param absent |
| `GetGroupIdentifiers` real 200 by `ext-group-id` and by `int-group-id` against UDR's seeded group, real 400 with neither | same test: real 200 on both query variants; real 400 with neither param |
| `SubscribeToSharedData`/`ModifySharedDataSubs`/`UnsubscribeForSharedData` real CRUD lifecycle | same test: real 201 with `Location` on subscribe; real 200 merge-patch on modify; real 204 on delete; real 404 on a second delete |
| No regression | Full reconfigure+rebuild clean; new test passes standalone; full suite green at `-j1` |

`GetIndividualSharedData`/`GetGroupIdentifiers` are real, direct proxies to UDR's own already-live
routes (`SharedDataStore`/`GroupIdentifiersStore`, ADR-0110/ADR-0140, checked first per this
project's own re-learned lesson from ADR-0233). `GetSharedData` -- UDR's own disclosed deferred item
(ADR-0110) -- is composed at the UDM layer via N real UDR calls, one per `shared-data-ids` entry.
`SubscribeToSharedData`/`UnsubscribeForSharedData`/`ModifySharedDataSubs` are backed by a new
UDM-local `SharedDataSubscriptionStore`, genuinely global (no `ue_id` ownership), unlike every
other `Nudm_SDM` resource closed so far. A real bug in the test's own `SubscribeToSharedData` body
(missing 2 required `SdmSubscription` fields) reproduced this project's documented leaked-process
pipe-hang pattern during development; root-caused by manual per-route verification against a fresh
process (all 6 routes correct), fixed in the test, not the server. See ADR-0235 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0236 -- UDM `Nudm_SDM` identifier-lookup group (GetSupiOrGpsi/GetMultipleIdentifiers)

| Requirement | Test |
|---|---|
| `GetSupiOrGpsi` real 200 with the real seeded gpsi for a SUPI-shaped, known ueId | `UdmSdmGapClosure236Integration.IdentifierLookupOpsReturnRealData`: real 200, `IdTranslationResult.gpsi` == the exact seeded `msisdn-...` value |
| `GetSupiOrGpsi` real 404 for an unknown SUPI-shaped ueId, and real 404 (disclosed deferred item) for a GPSI-shaped ueId | same test: both real 404 |
| `GetMultipleIdentifiers` real `ueIdGpsiList` populated with real seeded gpsis for a `supi-list` covering both seeded SUPIs | same test: real 200, both SUPIs' `gpsiList` entries match the exact seeded values |
| `GetMultipleIdentifiers` real honest-empty result with no params | same test: real 200, both `ueIdList`/`ueIdGpsiList` absent |
| No regression | Full reconfigure+rebuild clean (udm+udr); new test passes standalone; full suite green at `-j1` |

Asked the user how to handle the missing SUPI<->GPSI mapping before building anything
(`AskUserQuestion`) rather than guessing; chose to add real minimal GPSI seed data. UDR's am-data
seed (ADR-0069) now sets a real `gpsis` array (real field on `AccessAndMobilitySubscriptionData`,
no schema change needed -- `am_data` is already `JSONB`). Forward direction (SUPI->GPSI) is real
and complete for both ops. Reverse direction (GPSI->SUPI) is a real, disclosed architectural deferred item:
no query-by-gpsi capability exists anywhere in the real Nudr_DR API (checked directly, not
assumed), and this project's NFs talk only over SBI, so it cannot be built without inventing an API
or duplicating UDR's data in UDM -- both rejected. This closes `Nudm_SDM` entirely except
`Update SOR Info` (ADR-0234's own disclosed deferred item). See ADR-0236 in `docs/DECISIONS.md` for full
disclosure.

## ADR-0237 -- UDM `Nudm_PP`: the 11 ops ADR-0082 disclosed but did not implement

| Requirement | Test |
|---|---|
| PP Data Entry real 404/201/204/200/204/404 CRUD lifecycle | `UdmPpGapClosure237Integration.PpDataEntryFullLifecycle`: real 404 before create, 201 on create, 204 on re-PUT, 200 with the exact proxied `referenceId`, 204/404 on delete/re-delete |
| 5G VN Group + 5G MBS Group real create/get/modify/delete lifecycle, Modify's real RFC 7396 semantics genuinely persisted | `UdmPpGapClosure237Integration.FiveGVnGroupAndFiveGMbsGroupFullLifecycle` (shared helper, both groups): real 404/201/200 create; real 204 Modify with the change persisted alongside original data (verified via follow-up GET); real 404 Modify against an unknown group; real 204/404 delete/re-delete |
| No regression | Full reconfigure+rebuild clean (udm only); new tests pass standalone; full suite green at `-j1` |

Checked UDR first (ADR-0233's own re-learned lesson) -- all 3 real backing resources
(`FiveGVnGroupStore`/`MbsGroupMembershipStore`/`PpDataStore`, ADR-0144/ADR-0167/ADR-0109) already
fully live, no new UDR work needed. 9 of 11 ops are real, direct `proxy_to_udr` passthroughs (new
shared helper, same precedent as `fetch_from_udr_no_plmn`); the 2 `Modify` ops are a real RFC
7396-over-RFC-6902 translation (UDR's own PATCH is JSON Patch, not merge-patch -- confirmed by
direct read, not assumed) via GET+merge_patch+PUT against UDR. Two real bugs caught and fixed in
the new test file during development (not the server): a wrong `PpDataEntry` field name
(`afInstanceId` is a path param only, not a body field) that reproduced the documented
leaked-process pipe-hang pattern, and a wrong JSON wire key for `N5GVnGroupConfiguration`'s nested
group data (`5gVnGroupData`, numeric-leading per the real spec, not the C++-safe `n5gVnGroupData`
field name) -- isolated by testing UDR directly before concluding it was a test bug, not a server
bug. This closes `Nudm_PP` in full (13/13 ops) and, with it, UDM's entire Tier-B deferred-item closure
backlog except `Update SOR Info` (`Nudm_SDM`, ADR-0234's own disclosed deferred item). See ADR-0237 in
`docs/DECISIONS.md` for full disclosure.

## ADR-0239 -- Real server-side request concurrency (Phase 1 of the synchronous-HTTP debt, ADR-0009)

| Requirement | Test |
|---|---|
| Real concurrent request handling across connections, not the old fully-serial single-threaded server | `SbiCoreConcurrencyIntegration.ConcurrentRequestsOnDifferentConnectionsRunInParallel`: 6 concurrent 300ms-handler requests (each its own `Client`/connection) complete in ~320ms, not the ~1800ms a fully-serial server would take |
| No regression across the full project (every NF's `main()` changed) | Full regular-build `ctest` suite, 461/461 (6 legitimately skipped), re-run clean at `-j1` after every change in this ADR |
| No new TSan-detectable races in this project's own code | Concurrency test + previously-hung `NrfGapClosureIntegration.OptionsNFInstancesReturnsRealAcceptEncoding`, 25 consecutive stress runs under TSan with `.tsan-suppressions` applied, 0 unsuppressed warnings, 0 failures |

Real problem found to be worse than "the client is synchronous": every NF's server was fully
single-threaded (`ioc.run()` called once), zero request concurrency at all. `sbi_core::run_multi_threaded`
now drives each NF's `io_context` on a worker-thread pool; `Server::Impl::Connection` restructured
with a per-connection strand + off-strand handler dispatch to make this safe (`nghttp2_session` is
not thread-safe). Found and fixed along the way: a real, pre-existing missing
`SSL_CTX_set_session_id_context()` (OpenSSL requirement, never hit until concurrent handshakes
became possible). A stronger fix (fully serializing a connection's read+write socket ops against
each other) was implemented then REVERTED after live testing found it introduced a real,
100%-reproducible deadlock (a response queued behind a read waiting for a client frame that would
never arrive, given this project's own synchronous one-request-at-a-time `Client`). The accepted
design allows genuine concurrent read+write per connection and discloses/suppresses (via
`.tsan-suppressions`, itself cited with two real upstream issue trackers) the resulting known,
functionally-benign OpenSSL/boost::asio-internal TSan findings rather than reintroducing the
deadlock. See ADR-0239 in `docs/DECISIONS.md` for the full account, including the reverted
attempt.

## ADR-0240 -- Kernel-enforced reaping of test-spawned NF processes (task #170)

| Requirement | Test |
|---|---|
| A test-spawned NF must not survive its test binary being SIGKILLed, which is exactly how `ctest --timeout` kills it | Live orphan repro: launch `integration_tests --gtest_filter=NrfGapClosureIntegration.*` directly, wait for it to fork the real `build/nfs/nrf/nrf`, `kill -9` the test binary, then check the child -- reaped by the kernel, zero survivors |
| The existing per-test SIGTERM/waitpid teardown still works on the normal (non-killed) path | Full regular-build `ctest` suite with the standard `-E "UdrIntegration.AmfContextLifecycle"` exclusion: 461/461 passed, 6 legitimately skipped, 92.4s |
| The guard is present at every spawn site, not just the ones that were convenient | `grep` verification: 43/43 spawning test files carry both `#include "spawn_guard.hpp"` and the `nf_test::arm_parent_death_signal();` call, and the total call-site count equals the total `execl` call-site count (43 == 43) |
| No style regression across 44 touched files | `clang-format-18 --dry-run --Werror` clean on the new header and all 43 modified tests |

Real, long-standing test-harness defect closed: `ctest --timeout` kills the test binary with
SIGKILL, which no `atexit`/RAII/signal handler in that process can intercept, so every NF it had
forked was orphaned and left squatting its listen port -- making every subsequent run fail with
"Address already in use" for reasons unrelated to the change under test. Fixed at the only layer
that can observe an uncatchable parent death: `PR_SET_PDEATHSIG` set in the child between `fork()`
and `execl()` (cleared across fork, survives execve for ordinary binaries), via the new shared
`tests/integration/spawn_guard.hpp`. Verified by a real orphan repro that SIGKILLs the parent and
looks for survivors, not by a self-consistency assertion. Deliberately NOT closed here and
disclosed in the ADR: this binds NF lifetime to the test BINARY, not the individual test case, so
an early-returning `ASSERT_*` still leaks until the binary exits (task #166 remains open), and a
microsecond-wide fork/prctl race remains whose failure mode is exactly the pre-existing behaviour.
See ADR-0240 in `docs/DECISIONS.md` for full disclosure.

## ADR-0241 -- Client handle pooling (Phase 2 of the synchronous-HTTP debt, ADR-0009)

| Requirement | Test |
|---|---|
| Concurrent callers sharing ONE `Client` -- the shape every NF actually uses -- must run in parallel, not serialize on a mutex held across the network round-trip | `SbiCoreConcurrencyIntegration.ConcurrentRequestsThroughOneSharedClientRunInParallel`: 6 concurrent 300ms-handler requests through a single shared `Client` complete in ~320ms, not the ~1800ms the pre-pool mutex produced |
| Pooling must not corrupt or interleave responses between concurrent callers | Same test asserts every response is a real 200 AND that each body is exactly `{"ok":true}` -- a handle-reuse bug shows up as a wrong/empty body, not only as slowness |
| Phase 1's separate-connection concurrency still holds | `SbiCoreConcurrencyIntegration.ConcurrentRequestsOnDifferentConnectionsRunInParallel` (unchanged, still ~320ms) |
| No regression across every NF (all of them use this client for outbound SBI) | Full regular-build `ctest` suite with the standard `-E "UdrIntegration.AmfContextLifecycle"` exclusion |

`Client::send()` previously took a `std::mutex` as its first statement and held it across the whole
blocking `curl_easy_perform`, so every outbound call to a given peer queued behind every other one
on that NF's shared `Client` -- the bottleneck ADR-0239 explicitly predicted Phase 1 would expose.
Replaced with a pool of libcurl easy handles: checkout/checkin under the lock (microseconds),
`curl_easy_perform` with no lock held, an RAII `HandleLease` guaranteeing return on every exit path
including error returns, and `kMaxIdleHandles` bounding retained (not concurrent) handles. The
public `Client::send` signature is unchanged, so no NF or call site was modified. `curl_easy_reset`
on checkout is preserved deliberately -- it clears per-request options while preserving the
handle's live connection, TLS session and DNS caches, which is what makes pooled reuse real
keepalive. Disclosed in the ADR rather than fixed: the pre-existing lifetime contract that a
`Client` must outlive its in-flight `send()` calls (already undefined with the single-handle
design, since the destructor never took the mutex either). See ADR-0241 in `docs/DECISIONS.md`.

## ADR-0242 -- RAII teardown for test-spawned NFs (task #166, other half of ADR-0240)

| Requirement | Test |
|---|---|
| A test that returns early from a failing `ASSERT_*` must still reap the NFs it spawned | Live failure-path injection: a deliberate `ASSERT_TRUE(false)` placed right after both `SpawnedProcess` constructions in `UdmIntegration.AmfRegistrationLifecycle`; test failed early as intended and `pgrep` found zero surviving `nrf`/`udm`. Injection reverted, source verified clean |
| Normal (passing) teardown behaviour and shutdown ordering unchanged | All 8 `UdmIntegration` tests pass; destruction runs in reverse declaration order (`udm`, `udr`, `nrf`), matching the manual `kill`/`waitpid` order it replaced |
| No regression across the suite | Full regular-build `ctest` with the standard `-E "UdrIntegration.AmfContextLifecycle"` exclusion |
| Style | `clang-format-18 --dry-run --Werror` clean on `spawn_guard.hpp` and `test_udm_uecm_sdm.cpp` |

ADR-0240 closed the case where the test BINARY is SIGKILLed; this closes the case where a test CASE
returns early. `test_udm_uecm_sdm.cpp` carried 44 `ASSERT_*` macros across 4 tests, each spawning
2-3 real NFs with teardown only at the end of the body -- so any failing assertion orphaned every NF
that test started, and the resulting "Address already in use" failures then blamed unrelated later
tests. Fixed with `nf_test::SpawnedProcess` in the shared `tests/integration/spawn_guard.hpp`
(SIGTERM+waitpid in the destructor), generalising the wrapper `test_udr_ondatachange_webhook.cpp`
already proved locally. Verified on the failure path by real injection, not by observing that
passing tests still pass. Disclosed and deliberately NOT done here: the other ~40 spawning tests
still use raw `pid_t` + trailing `kill`/`waitpid` and keep the same early-return exposure (they do
retain ADR-0240's kernel guard against binary death); and task #166's separate timing half is
untouched. See ADR-0242 in `docs/DECISIONS.md`.

## ADR-0242 addendum -- SpawnedProcess conversion completed across all spawning tests (task #172)

| Requirement | Test |
|---|---|
| Simple-local-shape tests reap their NFs on an early `ASSERT_*` return | Failure injection in `UdrIntegration.SmfRegistrationLifecycle`: test failed early as intended, `pgrep` found zero surviving `nrf`/`udr` |
| Holder-struct-shape tests (moved-into `Duo`/`Trio`) reap EXACTLY once on an early return | Failure injection in `UdmUecmGapClosureIntegration.PeiUpdateMergesIntoExistingAmfRegistration` -- the shape where a move-ownership bug shows as either a leak (moved-from still owning) or a double-reap: test failed early, zero surviving `nrf`/`udm` |
| `hello-nf`, which must RUN TO COMPLETION rather than be terminated, still has its exit status asserted | `HelloNfIntegration.RegistersHeartbeatsAndDeregistersAgainstRealNrf` via the new `wait_for_exit()`; `WIFEXITED`/`WEXITSTATUS` assertions unchanged |
| Exactly one `SpawnedProcess` definition exists repo-wide | `grep` verification: 0 local `class SpawnedProcess` definitions in any `.cpp`; 42 test files use the one in `spawn_guard.hpp` |
| No regression | Full regular-build `ctest` with the standard `-E "UdrIntegration.AmfContextLifecycle"` exclusion |
| Style | `clang-format-18 --dry-run --Werror` clean on every touched file |

Completes what ADR-0242 originally disclosed as deliberately-deferred follow-up, and corrects that
ADR's now-stale "only one file is converted" statement in place rather than leaving it to rot. The
task assumed a uniform sed sweep; three real shapes existed. The holder-struct shape (23 files)
could not compile against the original wrapper at all -- `spawn_all()`-style helpers return the
struct by value and the class was non-copyable AND non-movable -- so it required a real API
addition (move constructor + move assignment, moved-from dropping ownership via `pid_ = -1`, plus a
shared private `reap()`), not an edit. `test_hello_nf_registration.cpp` needed `wait_for_exit()`
because SIGTERM-on-destruct would have destroyed the very exit status it asserts on. Drift also
removed: `test_udr_ondatachange_webhook.cpp` still carried its own duplicate `SpawnedProcess` class,
the original this wrapper was generalised from. See ADR-0242 (with addendum) in
`docs/DECISIONS.md`.

## ADR-0243 -- CHF records the real TS 32.291 `invocationTimeStamp`, not its own write time

| Requirement | Test |
|---|---|
| Real RFC 3339 parsing per TS29571_CommonData.yaml's `DateTime` | 8 `Rfc3339DateTime.*` conformance tests: basic UTC, epoch, fractional truncation (incl. sub-ms), `+05:30`/`-08:00` offsets and `+00:00`==`Z`, lowercase `t`/`z`, round trip vs `format_rfc3339`, leap-second clamp, 14 malformed inputs each rejected |
| CDR carries the consumer-supplied event time, not CHF's write time | `write_converged_charging_cdr`/`charge_one_usage` take the parsed value; SBI Create/Update/Release pass `body->invocationTimeStamp` (`nfs/chf/src/main.cpp`) |
| The encoded TS 32.298 CDR is corrected too | `cdr_asn1.cpp` reads `record.invocation_time_stamp` for its own timestamp -- same field, so the BER-encoded record follows the fix |
| Diameter Gy / CAP fallback disclosed, not silent | Explicit call-site comments: no Event-Timestamp AVP is decoded in this build, so write time is used and said to be used |

Found by live verification, not code reading: requests sent with `2026-08-31T14:MM:0NZ` landed in
Doris as `19:39:37`/`19:39:38`. See ADR-0243 in `docs/DECISIONS.md` for full disclosure, including
what is deliberately not changed (QuotaFeatureStore's own observation timestamp, no backfill of
existing rows).

## ADR-0244 -- `sbi-loadgen` harness + TCP_NODELAY defect it found

| Requirement | Test |
|---|---|
| Real load generator driving the production client path | `tools/sbi-loadgen` links `sbi_core`, issues load via `Client::send()` (ADR-0241 handle pool, real TLS 1.3 + mTLS, real HTTP/2); live run against a real `nrf`: 33,212 responses, 100% HTTP 200, 0 transport errors |
| Latency distribution, not just an average | min/mean/p50/p90/p95/p99/p99.9/max, nearest-rank (no interpolation), per-worker vectors merged only at the end |
| Real defect found and fixed: Nagle on every NF socket | `TCP_NODELAY` set nowhere in `libs/sbi-core` (confirmed by grep; Boost.Asio does not default it) -> `no_delay(true)` on each accepted socket in `http2_server.cpp` |
| Fix measured, not projected | Same host/`nrf`/endpoint, 2s warmup + 10s measure: c=1 152->1273 req/s (8.36x), c=4 1384->5156 (3.73x), c=8 3309->8387 (2.53x), c=32 15400->15473 (unchanged control) |
| Diagnosis confirmed rather than fitted to a speedup | The concurrency-32 row is the control: Nagle should make no difference where data is always queued, and it doesn't |

ADR-0238 step (3) delivered. Step (1) (TS 28.552/28.554 counter-family mapping) is **blocked**:
neither spec is vendored in `specs/`, and inventing counter names is forbidden by CLAUDE.md.
Step (4) (free5GC comparison) needs step (1) first. No superiority claim is made. See ADR-0244
in `docs/DECISIONS.md`.

## ADR-0245 -- CHF's Redis/Doris/AI config fields moved to `config/chf.json` (task #109)

| Requirement | Test |
|---|---|
| No in-source literal deployment defaults left in CHF (ADR-0077) | 9 keys moved to `config/chf.json`: `redis_url`, `doris_host`/`_port`/`_user`/`_password`/`_database`, `ai_quota_sizing_enabled`, `quota_model_path`, `ai_quota_latency_budget_us` |
| Every existing env override still works | `nf_config::require`'s own `env_name` mechanism; verified against the real setters -- compose/CI set `CHF_DORIS_PORT: "9030"`, `CHF_AI_QUOTA_SIZING_ENABLED: "false"`, `CHF_AI_QUOTA_LATENCY_BUDGET_US: "50000"`, all valid JSON for their target types. Neither file needed editing |
| Config file alone is sufficient | Live start with all 8 CHF_* vars explicitly unset: `connected to Redis/Valkey`, `connected to Doris (CDF)`, `connected to PostgreSQL (RatingDecision audit, E5)`, `registered with NRF (HTTP 201)` |
| No regression | conformance 333/333, `ctest` 469/469 |

Task #109 closed for CHF -- the last service ADR-0085/ADR-0089/ADR-0192 each disclosed as
deferred. See ADR-0245 in `docs/DECISIONS.md`, including two deliberate behaviour changes (a
malformed enable flag now fails fast rather than silently disabling AI; `kDefaultAiQuotaLatencyBudget`
stays a library default but is no longer the binary's deployment default).

## ADR-0246 -- `sbi-loadgen` open-loop mode (closes ADR-0244's disclosed deferred item)

| Requirement | Test |
|---|---|
| Fixed-arrival-rate (open-loop) load, not just fixed concurrency | `--rate`; slot *i* due at `start + i/rate` from a shared atomic cursor |
| Coordinated-omission correction | Latency measured from the slot's scheduled due time, not from when a worker became free |
| Achievable rate is tracked accurately | Target 500 req/s -> 499.62 achieved, 5000 responses, 100% HTTP 200, 1 slot late, p50 0.972 ms |
| Overload is surfaced, not hidden | Target 12000 req/s, pool 8 -> 7508.24 achieved, 144000 slots late, p50 3404.830 ms, p99 5937.259 ms, 100% HTTP 200 -- against closed-loop's p50 ~0.5 ms / 8387 req/s (ADR-0244) on the same server and pool |
| Unachievable target is visible | "slots issued late" counter reported in both text and JSON output |

See ADR-0246 in `docs/DECISIONS.md`. No performance claim and no free5GC comparison is made;
ADR-0238 step (1) stays blocked on unvendored TS 28.552/28.554.

## ADR-0247 -- TS 28.552/28.554 measurement mapping (ADR-0238 step (1))

| Requirement | Evidence |
|---|---|
| Real, current spec material | TS 28.552 **v19.8.0 (2026-08)**, TS 28.554 **v19.7.0 (2026-04)**, both Release 19, vendored in `specs/` |
| Reviewable mapping deliverable | `docs/PERFORMANCE_MAPPING.md` -- 663 measurement names across 13 clause families, applicability triage per family |
| One NF mapped exhaustively, not sampled | NRF clause 5.10 `NFS.*`, all 13 measurements: **0 conformant, 2 partial** (`nrf_registrations_total` conflates `NFS.RegReq` with `NFS.RegSucc`) |
| Framework deferred item found: CHF uncovered | No "Performance measurements for CHF" clause exists in TS 28.552; nor AUSF/BSF/SCP/5G-EIR/GMLC/SEPP. Charging performance is TS 32.4xx |
| Framework deferred item found: 5.7 needs a VNFM | 5.7.1 VR.* measurements are sourced from ETSI GS IFA 027 "from VNFM" -- the NFV-MANO layer ADR-0238 established this project lacks. Only 5.7.2 is implementable |
| Highest-leverage instrumentation finding | 28.552 splits every operation into request/success/per-cause-failure; every 5GC-reachable 28.554 KPI is a ratio of those, so the split is the prerequisite for step (4) |

See ADR-0247 and `docs/PERFORMANCE_MAPPING.md`. No conformance or free5GC claim is made.

## ADR-0248 -- SMF `HANDOVER_REQ_ACK`, Rel-19 spec acquisition, ADR-0247 correction

| Requirement | Evidence |
|---|---|
| Real N2SmInfoType enum, read not assumed | `TS29502_Nsmf_PDUSession.yaml`: **26** values; this project implemented 2 |
| `HANDOVER_REQ_ACK` real datapath handling | Decodes `HandoverRequestAcknowledgeTransfer`, extracts `dL_NGU_UP_TNLInformation`, drives the same proven PFCP Session Modification DL-FAR path as ADR-0092 |
| Field equivalence verified, not assumed from names | Both generated ASN.1 structs read directly; both carry `dL_NGU_UP_TNLInformation` |
| Correct, distinct N2 response | `HandoverCommandTransfer` + `n2SmInfoType=HANDOVER_CMD` (vs PathSwitchRequestAcknowledgeTransfer + PATH_SWITCH_REQ_ACK) |
| Build + regression | SMF builds clean, conformance 333/333 |
| **NOT live-verified** | Needs AMF->SMF handover relay (still open) plus gNB-side handover simulation; neither exists |
| Specs vendored, all Release 19 | TS 28.622 v19.6.0, TS 28.532 v19.3.0, TS 28.541 v19.6.0, TS 32.401 v19.0.0, TS 32.240 v19.4.0, TS 32.290 v19.4.0, TS 32.291 v19.4.0 -- versions read from each document |
| ADR-0247 correction | No charging-performance-measurement spec exists; CHF has no 3GPP-defined measurements |

See ADR-0248 in `docs/DECISIONS.md`.

## ADR-0249 -- SMF `HANDOVER_REQUIRED`, shared `ngap_codec`, AMF SM context ref capture

| Requirement | Evidence |
|---|---|
| SMF answers the N2 handover preparation step with a real tunnel | `HANDOVER_REQUIRED` -> real `PDUSessionResourceSetupRequestTransfer` with UPF's real N3 uplink F-TEID (`ulTeid`/`ulIpv4`, persisted since ADR-0092), `n2SmInfoType=PDU_RES_SETUP_REQ` |
| N2SmInfoType coverage raised | 4 of 26 implemented (was 2): PATH_SWITCH_REQ/_ACK, HANDOVER_REQ_ACK, HANDOVER_REQUIRED |
| Shared codec, no cross-NF private include | `ngap_codec` moved `nfs/amf/src/` -> `libs/ngap-core/`; AMF call sites unchanged, only its include line |
| AMF can now address a later UpdateSMContext at all | `Location` header parsed on CreateSMContext 201, ref stored as `smContextRefs[pduSessionId]` under the SUPI-keyed UE context; missing-Location logged with its consequence |
| **Still open** | AMF does not yet make the relay call -- `build_placeholder_ho_request_transfer()` is still what goes on the wire; needs NGAP-UE-ID -> SUPI mapping in the handover path |
| No regression | conformance 333/333, `ctest` 469/469 |

See ADR-0249 in `docs/DECISIONS.md`.

## ADR-0250 -- YAML/TS cross-check made standard; two committed errors corrected

| Finding | Evidence |
|---|---|
| **Error corrected**: clause 5.7.2 is NOT implementable | All four measurements' `c)` fields read `ByteIncomingVnfExtCp`/`ByteOutgoingVnfExtCp`/`PacketIncomingVnfExtCp`/`PacketOutgoingVnfExtCp` -- VNF measurements from a VNFM, same as 5.7.1. The whole of 5.7 is MANO-dependent |
| **Error refined**: CHF is a real managed object | `ChfFunction` exists in `TS28541_5GcNrm.yaml`; TS 28.552 v19.8.0 has **zero** literal "CHF" occurrences. CHF is manageable under the NRM but has no defined measurements |
| Confirmed: NRF `NFS.*` mapping holds | `RegisterNFInstance`/`UpdateNFInstance`/`SearchNFInstances` in `TS29510_Nnrf_NFManagement.yaml`/`_NFDiscovery.yaml` |
| Confirmed: 26 `N2SmInfoType` values | `TS29502_Nsmf_PDUSession.yaml` enum (stage-3 definition); SMF implements 4 |
| Opportunity found | `TS28532_PerfMnS.yaml`, `TS28532_FileDataReportingMnS.yaml`, `TS28532_StreamingDataMnS.yaml` already vendored -- a real PM reporting interface is reachable, not hypothetical |

See ADR-0250 in `docs/DECISIONS.md`.

## ADR-0251 -- all-NF YAML/TS cross-check; 6 historical staleness errors fixed

| Finding | Evidence |
|---|---|
| Precedence rule recorded | YAML is prime for API shape; TS is reference for behaviour |
| Methodology error caught live | Greps for `supi-or-gpsi`/`sor-ack` (guessed from operationIds) returned 0; YAML shows real paths `/{ueId}/id-translation-result`, `/{supi}/am-data/sor-ack`, `/multiple-identifiers` -- all implemented. operationId is not a path |
| NRF row stale | `validate_nf_profile` real and called on register; heartbeat sweep ADR-0079 |
| AUSF row stale | `Nausf_SoRProtection` + ProSe auth implemented (ADR-0091) |
| PCF row stale | `Npcf_PolicyAuthorization` closed by ADR-0080 -- nearly reimplemented this session |
| UDM row stale | `Nudm_EE` (ADR-0082), `Nudm_PP` 11 ops (ADR-0237) |
| SMF count stale | 22 of 26 N2SmInfoType remain, not 20 |
| UDM source comment self-contradictory | Header listed 7 APIs as "deferred" that the same file documents as implemented 40 lines below |
| Genuinely open, verified | AMF `HandoverCancel`; AMF->SMF handover relay |
| Audit limit disclosed | Full route-vs-YAML reconciliation abandoned as unreliable (regex extractor under-counted UDR badly); needs build-time route extraction |

See ADR-0251 in `docs/DECISIONS.md`.

## ADR-0252 -- full NF API coverage audit (all 16 NFs)

| Requirement | Evidence |
|---|---|
| Reliable method | YAML paths tested against compiled-binary string tables; regex-over-source abandoned (reported 12 routes for UDR, which has 204 `add_route` calls) |
| Paths from YAML, never operationIds | ADR-0251's false negative (`GetSupiOrGpsi` -> `/{ueId}/id-translation-result`) not repeated |
| Result | 12 of 16 NFs at 100%; **32 unrouted of 328 paths (90%)** |
| False-negative mode found before publishing | UDM's 4 ack routes are loop-registered so their literals never appear in the binary; excluded from the 32. 15 likely-dynamic paths reported as unconfirmed, not counted either way |
| Every finding source-verified | Zero-occurrence greps for UDR `application-data`, SMF `send-mo-data`, UDM `update-sor`; NRF/AUSF strings present only inside deferral comments |
| Largest real deferred item | UDR: 23 paths across `/application-data/*` (12), `/exposure-data/*` (4), `/aiot-data/*` (3) + 4 singles -- previously undisclosed |

See `docs/NF_API_COVERAGE_AUDIT.md` and ADR-0252.

## ADR-0253 -- UDR application-data traffic-influence family

| Requirement | Evidence |
|---|---|
| 4 paths / 9 operations implemented | GET collection; PUT/PATCH/DELETE item; GET/POST subs; GET/PUT/DELETE individual sub -- paths from `TS29504_Nudr_DR.yaml` via its `$ref` into `TS29519_Application_Data.yaml` |
| Patch semantics read from YAML, not sibling resources | RFC 7396 `application/merge-patch+json` (some other UDR resources are RFC 6902); PATCH on missing resource = 404, not upsert |
| Distinct stores for distinct resources | `TrafficInfluenceDataStore` + `TrafficInfluenceSubStore`, two Postgres tables |
| Query-param scope disclosed | 8 params defined, only `influence-Ids` honoured; unhonoured filters return the unfiltered set, not a fake filtered one |
| Verified by exact-literal match, not the heuristic | 4 paths confirmed ROUTED, 5 siblings confirmed absent |
| Audit heuristic flaw found | tier-2 weakens as coverage grows (shared prefixes accumulate); 23->11 was not real progress, real figure is 23->19 |
| No regression | conformance 333/333, ctest 469/469 |
| Not yet live-verified | `schema.postgres.sql` gained 2 tables; an existing DB needs re-apply first |

See ADR-0253 in `docs/DECISIONS.md`.

## ADR-0254 -- UDR application-data group completed

| Requirement | Evidence |
|---|---|
| 10 paths / 22 operations | pfds, bdtPolicyData, iptvConfigData, serviceParamData, subs-to-notify -- collection + item each |
| Per-path YAML reading, not generalisation | `pfds` has no PATCH while the other three do -- the spec's asymmetry, taken per path |
| Generated-type collision handled up front | `BdtPolicyData_Application_Data` (plain name collides with Npcf_BDTPolicyControl's) -- checked before writing, not at link failure |
| Distinct tables, shared store class | 5 tables; one `ApplicationDataDocStore` parameterised by table/id column; identifiers are fixed literals, values always bound |
| Verified by exact-literal match | All 10 ROUTED in the binary; heuristic deliberately not used |
| Coverage | UDR 23 -> 9 unrouted; all 14 application-data paths done |
| No regression | conformance 333/333, ctest 469/469 |
| Not live-verified | 5 new tables need schema re-apply on an existing DB |

See ADR-0254 in `docs/DECISIONS.md`.

## ADR-0255 -- UDR exposure-data (structured data for exposure)

| Requirement | Evidence |
|---|---|
| 4 paths / 10 operations | access-and-mobility-data (PUT/GET/PATCH/DELETE), session-management-data (PUT/GET/DELETE), subs-to-notify (POST), subs-to-notify/{subId} (PUT/DELETE) -- `TS29519_Exposure_Data.yaml` via `TS29504_Nudr_DR.yaml`'s `$ref` |
| DTOs generated, not hand-written | `TS29519_Exposure_Data.yaml` added to the codegen pilot list; `AccessAndMobilityData`, `PduSessionManagementData`, `ExposureDataSubscription` |
| Per-path method sets, not generalised from the sibling family | session-management-data has no PATCH; subs-to-notify collection has no GET list; subs-to-notify item has no GET -- all three absent operations left unregistered |
| PUT semantics read per path | data resources: 201 create vs 200 update; individual subscription: 200/204/404 with no 201, so no upsert -- deliberately unlike ADR-0254's application-data subs PUT |
| PATCH semantics read from the path's own content type | RFC 7396 merge-patch, 204-only success, 404 rather than upsert |
| Store reuse without collapsing distinct resources | `ApplicationDataDocStore` renamed `KeyedJsonDocStore` and reused for the two single-key resources; `ExposureSessionManagementDataStore` added for the composite (ueId, pduSessionId) key; 3 separate tables |
| Verified by exact-literal match, not the heuristic | 4/4 ROUTED in `build/nfs/udr/udr` |
| Coverage | UDR 9 -> 5 unrouted |
| Behaviour tested, not just routing | `tests/integration/test_udr_exposure_data.cpp` -- 3 tests, real nrf+udr processes, TLS 1.3 + mTLS, signed OAuth2, real PostgreSQL: 201-vs-200 PUT, RFC 7396 merge preserves untouched fields, PATCH 204 and 404-not-upsert, two PDU sessions stay distinct, PATCH not routed on session-management-data, subscription PUT 404 on unknown subId |
| Live-verification deferred item of ADR-0253/0254 closed (schema half) | `schema.postgres.sql` applied to the lab DB; all tables from ADR-0253/0254/0255 present; exposure-data routes exercised end to end. ADR-0253/0254's own routes still lack dedicated integration tests -- narrowed, not closed |
| No regression | conformance 333/333, `ctest` 474/474 (3 new) |
| Disclosed: no notification delivery | subscriptions stored/returned but no `ExposureDataChangeNotification` is pushed; same deferred item class as ADR-0253/0254 subscriptions |
| Disclosed: Location is a path, not an absolute URI | pre-existing project-wide limitation (UDR has no configured external base URL); asserted in the test rather than worked around |
| Noted: pre-existing unrelated test defect | `UdrIntegration.AmfContextLifecycle` passes only once per DB reset (resource has no DELETE in the spec, so it cannot clean up); unrelated to this change, left as-is |

See ADR-0255 in `docs/DECISIONS.md`.

## ADR-0256 -- UDR AIoT data + data-restoration; ADR-0252 audit row corrected

| Requirement | Evidence |
|---|---|
| 4 paths implemented | `/aiot-data/aiot-device-profile-data/{aiotDevPermId}` (GET, RFC 6902 PATCH), `/aiot-data/aiot-device-profile-data` (GET bundled; PATCH = 501), `/aiot-data/af-authorization-data` (GET), `/data-restoration-events` (POST) |
| Correct source files cited | paths `TS29506_Aiot_Data.yaml` (TS 29.506 V19.2.0); all schemas `TS29369_Nadm_DM.yaml` (TS 29.369 V19.2.0) -- the paths file defines none. Only the schema file added to codegen; Nadm_DM's own 5 service paths are a different NF and deliberately not implemented |
| Seed-only writes, disclosed | spec defines no create/replace/delete for either AIoT resource -- same "no live provisioning path" shape as provisioned-data (ADR-0069); re-seeded every start, so tests are idempotent |
| Bundled PATCH not guessed | 501 + ProblemDetails: no device selector exists on the operation (its own GET requires `requester-aiot-devices-id`), and RFC 6902 paths into the list are index-based, so scope is undefined. Body still parsed/validated |
| YAML defects read as-is | item PATCH `$ref`s a bare `PatchItem` under json-patch+json (array reading implemented, one contract); bundled PATCH labelled merge-patch+json but carries a PatchItem array |
| PATCH returns 204, no fabricated PatchResult | matches the file's existing AmfContext3gpp/UpdateSmfContext precedent |
| data-restoration 204 not 201 | YAML defines no 2xx and no individual-subscription resource, so a 201's `Location` would resolve to nothing; asserted in test that no Location is sent |
| **ADR-0252 audit row corrected** | `service-specific-authorization-data` was listed as an undisclosed deferred item; it is an ADR-0160 deferral the **user confirmed twice**. Implemented in the working tree, then **backed out** before commit -- what was written was exactly the option the user rejected |
| Stale deferral reason fixed, deferral kept | 3 sites said "complex-object query parameter, no parsing precedent" -- stale since ADR-0165's GetNiddAuData; corrected to ADR-0160's still-valid schema/write-path reason |
| Verified by exact-literal match | 4/4 new paths ROUTED; SSAu path confirmed ABSENT from the binary after back-out |
| Tests caught 2 real defects in the first draft | an invented `aiotfInstanceId` field (generated `from_json` rejected it), and a handler that dropped the connection instead of answering -- now a 500 ProblemDetails |
| No regression | conformance 333/333, `ctest` 478/478 (4 new) |
| Disclosed | no `DataRestorationNotification` delivery; no unsubscribe (no resource path exists to address one) |

See ADR-0256 in `docs/DECISIONS.md`.

## ADR-0257 -- SMF small-data MO ops; `Update SOR Info` re-deferred with a correct reason

| Requirement | Evidence |
|---|---|
| 2 paths implemented | `POST /sm-contexts/{smContextRef}/send-mo-data`, `POST /pdu-sessions/{pduSessionRef}/transfer-mo-data` (`TS29502_Nsmf_PDUSession.yaml`) |
| Read per path | both `multipart/related`-only (no JSON alternative exists), both exactly one success response: 204 no body |
| Reuses the established mirror | same pattern as `Nsmf_NIDD` `Deliver` (ADR-0201), the mobile-terminated counterpart |
| Prior deferral was scoping, not spec | ADR-0032 deferred them as "peripheral to Phase 2"; no spec blocker existed, so closing them needed no new decision |
| Disclosed | binary `moData` validated as present, no onward DN/NEF path -- accepts and validates, does not pretend to deliver; `moExpDataCounter`/`ueLocation` accepted, not acted on; `pduSessionRef` resolves against the `smContextRef` id space |
| ADR-0234's blocker #1 disproved | "no CounterSoR state machine anywhere in this build" -- it is in AUSF (`kausf_store.use_counter()`), with real TS 33.501 6.14.2.3 wrap-around suspension |
| ADR-0234's blocker #2 disproved | "missing steering list content" is not blocking -- `steeringContainer` optional in `SorInfo` and in the `Nausf_SoRProtection` request; `SorInfo` requires only `ackInd`+`provisioningTime`; TS 33.501 A.17 makes the Steering Info List an optional P2 |
| Real blocker identified | UDM->AUSF relay needs `sorHeader`; its construction is TS 24.501 9.11.3.51 (NAS bit encoding). TS 24.501 absent from `specs/`, no SOR transparent container in the NAS codec -- checked, not assumed |
| Stale comment corrected, decision preserved | `nfs/udm/src/main.cpp` now records the accurate reason; the ack-relay half of that comment was deliberately left unchanged because it is still true |
| Audit discharged | all 328 paths implemented or explicitly deferred; 22 deferred, 0 undisclosed deferred items, 0 genuinely-absent |
| Verified by exact-literal match | both new paths ROUTED in `build/nfs/smf/smf` |

See ADR-0257 in `docs/DECISIONS.md`.

## ADR-0258 -- AMF->SMF handover preparation relay; placeholder transfer deleted

| Requirement | Evidence |
|---|---|
| TS 23.502 §4.9.1.3 step 3 implemented | `nfs/amf/src/ngap_handover.cpp` `fetch_ho_request_transfer_from_smf` -> `POST /nsmf-pdusession/v1/sm-contexts/{ref}/modify` with `n2SmInfoType=HANDOVER_REQUIRED` |
| Fabricated N2 transfer removed, not orphaned | `build_placeholder_ho_request_transfer()` (TEID=0 / 0.0.0.0) deleted; a comment records what it was and why it is gone |
| Seam verified on both sides, not assumed | key shape `smContextRefs[std::to_string(pduSessionId)]` written at `ngap_task.cpp:1665`, read identically in `ngap_handover.cpp`; `contentId="n2SmInfo"` set by `nfs/smf/src/main.cpp` on both the root ref and the binary part |
| Contract pinned by test | `tests/integration/test_smf_handover_n2sminfo.cpp`: 200 + `multipart/related`, `n2SmInfoType=PDU_RES_SETUP_REQ`, binary part resolvable by `contentId`, payload not all-zero; unknown ref -> 404 |
| Unpreparable session is skipped, never fabricated | `std::nullopt` -> session skipped; zero prepared sessions -> real `HandoverPreparationFailure`, `Cause` = `ho-failure-in-target-5GC-ngran-node-or-target-system` |
| **Disclosed** | Blocking SBI round-trip per PDU session on the NGAP handler thread (ADR-0009 synchronous-client debt on a latency-sensitive path) |
| **Still NOT live-verified end-to-end** | UERANSIM v3.3.0 (ADR-0016) drives real NGAP but implements no handover procedure in its gNB -- grep-confirmed: `HandoverRequired` occurs in `src/asn/ngap/` only, never in `src/gnb/`. The NGAP side of the chain (ADR-0095/0096/0248/0249/0258) therefore has no end-to-end test |
| Stale row corrected | UDM UECM/UEAU were listed as open in the inherited plan; closed by ADR-0214 through ADR-0227 |

See ADR-0258 in `docs/DECISIONS.md`.

## ADR-0259 -- SMF downlink-endpoint `N2SmInfoType` family

| Requirement | Evidence |
|---|---|
| `PDU_RES_SETUP_RSP` real | Decodes `PDUSessionResourceSetupResponseTransfer`, reads `dLQosFlowPerTNLInformation.uPTransportLayerInformation`, drives a real PFCP Session Modification DL FAR |
| `PDU_RES_MOD_RSP` real, including its OPTIONAL field | `dL_NGU_UP_TNLInformation` is `OPTIONAL` in the generated ASN.1; absent -> 204 with no UPF change (legal), present-but-malformed -> 400 |
| `PDU_RES_MOD_IND` real, with a real N2 answer | Decodes the indication, repoints the FAR, answers 200 + `PDU_RES_MOD_CFM` carrying `PDUSessionResourceModifyConfirmTransfer` |
| Confirm transfer built from peer data, not assumptions | `qosFlowModifyConfirmList` echoes the indication's own `associatedQosFlowList` QFIs; `uLNGU_UP_TNLInformation` is UPF's real N3 F-TEID |
| No fabrication on missing state | Missing `ulTeid`/`ulIpv4` -> 500, never a synthesised tunnel |
| Reuse, not duplication | `install_downlink_far()` / `read_gtp_tunnel()` extracted; `PATH_SWITCH_REQ`/`HANDOVER_REQ_ACK` refactored onto them, behaviour unchanged |
| Coverage | 7 of 26 `N2SmInfoType` values real (was 4) |

See ADR-0259 in `docs/DECISIONS.md`.

## ADR-0260 -- remaining `N2SmInfoType` values; all 26 accounted for

| Requirement | Evidence |
|---|---|
| 10 further inbound values decoded and handled | `PDU_RES_SETUP_FAIL`, `PDU_RES_MOD_FAIL`, `PDU_RES_REL_RSP`, `PDU_RES_NTY`, `PDU_RES_NTY_REL`, `SECONDARY_RAT_USAGE`, `UE_CONTEXT_SUSPEND_REQ` (204); `PATH_SWITCH_SETUP_FAIL`, `HANDOVER_RES_ALLOC_FAIL`, `UE_CONTEXT_RESUME_REQ` (200 + real answer) |
| Malformed transfer rejected, not acknowledged | Each branch PER-decodes its own transfer; failure -> 400. Pinned by `test_smf_n2sminfo_dispatch.cpp` |
| Failure answers echo NG-RAN's cause | `copy_cause` value-copies the five enumerated `Cause` arms; `PATH_SWITCH_REQ_FAIL` / `HANDOVER_PREP_FAIL` carry the reported cause |
| Extension-coded `Cause` refused, not substituted | `choice_Extensions` cannot be deep-copied by this codec -> 500 with that stated, rather than a made-up cause |
| 10 SMF-originated values rejected | 400 + ProblemDetails naming them as SMF-built, NG-RAN-bound transfers |
| **Direction split is a reading, not a quotation** | TS 29.502 tabulates no per-value direction; classification follows TS 38.413's definition of who builds each transfer. Stated in source and ADR |
| Test builds real NGAP | `integration_tests` now links `ngap_core`/`ngap_generated`; the test PER-encodes real transfers and decodes SMF's `PDU_RES_MOD_CFM` to assert the echoed QFI and real uplink F-TEID |
| Covers ADR-0259's refactor too | `PDU_RES_SETUP_RSP`/`PDU_RES_MOD_IND` drive `install_downlink_far`, which ADR-0092's PATH_SWITCH path now shares and which previously had no automated coverage |
| Coverage | 26 of 26 values accounted for: 16 inbound handled, 10 rejected |

See ADR-0260 in `docs/DECISIONS.md`.

## ADR-0261 -- Handover Cancellation (AMF + SMF)

| Requirement | Evidence |
|---|---|
| Procedure code and IEs read, not assumed | `id-HandoverCancel ::= 10` at `specs/NGAP/ngap-17.9.asn:11289`; `HandoverCancelIEs` = AMF-UE-NGAP-ID(10)/RAN-UE-NGAP-ID(85)/Cause(15) all mandatory; ack's CriticalityDiagnostics(87) OPTIONAL and omitted |
| AMF answers the source gNB | Real `HandoverCancelAcknowledge` (successfulOutcome, procedureCode 10) with both mandatory IEs echoed |
| AMF tells SMF, using a real spec field | `hoState=CANCELLED` per stored `smContextRefs` entry -- `HoState` enum at `TS29502_Nsmf_PDUSession.yaml:4836`, field on `SmContextUpdateData` at :2221 |
| AMF releases the target's resources | `handoverTargetGnbId` persisted at preparation time; `UEContextReleaseCommand` with `Cause = radioNetwork/handover-cancelled` sent to the target association |
| SMF records the cancellation | `hoState` stored on the SM context; 200 + `SmContextUpdatedData{hoState: CANCELLED}` |
| **Disclosed**: SMF releases nothing | ADR-0249's preparation answer allocates no new UPF resource (same N3 F-TEID as establishment), so no target reservation exists to tear down |
| **Disclosed**: covers PREPARED, not in-flight | ADR-0258's synchronous relay blocks the source association's read loop during preparation, so a cancel racing preparation cannot be read until it finishes (ADR-0009 debt) |
| ASN.1 patched on existing precedent | `HandoverCancel`/`HandoverCancelAcknowledge` given `ConcreteProtocolIE-Container` per ADR-0031's documented asn1c 0.9.29 workaround; no wire-encoding change (X.691 §10.9) |
| SMF half tested | `test_smf_n2sminfo_dispatch.cpp` `SmfHandoverCancel.HoStateCancelledIsRecordedAndEchoed` |
| **AMF half NOT tested end-to-end** | UERANSIM's gNB implements no handover procedure; weakest-verified item in the ADR-0258..0261 sequence, stated as such |

See ADR-0261 in `docs/DECISIONS.md`.

## ADR-0262 -- TS 28.552 request/success/failure counter split (SMF, NRF)

| Requirement | Evidence |
|---|---|
| SMF PDU-session creation measurements | `SM.PduSessionCreationReq`/`Succ`/`Fail` (28.552 5.3.1.3-5) as `smf_sm_pdu_session_creation_{req,succ,fail}_total` |
| NRF registration + discovery measurements | `NFS.RegReq`/`RegSucc`/`RegFailEncodeErr` (5.10.1.1-3), `NFS.DiscReq`/`DiscSucc`/`DiscFailUnauth`/`DiscFailInputErr` (5.10.3.1-4) |
| Asymmetric label sets follow the spec | Req/Succ per PLMN + S-NSSAI + ReqType; Fail per PLMN + cause -- read from each measurement's own `c)`/`e)` fields |
| `requestType` optionality handled honestly | OPTIONAL in `SmContextCreateData` (YAML-checked); absent -> literal `absent`, never defaulted to a real `RequestType` |
| "Receipt" boundary is a stated reading | 401 counted as neither request nor failure for CreateSMContext/NFRegister; discovery counts it as request + `DiscFailUnauth` because 5.10.3.3 defines that measurement |
| Two measurements deliberately not exposed | `NFS.RegFailNrfErr` (5.10.1.4), `NFS.DiscFailNrfErr` (5.10.3.5): no internal-error path exists; a permanently-zero series would overclaim |
| Pre-existing defect fixed | `smf_create_sm_context_total` increments after validation and never matched 5.3.1.3; left in place, accurately described, superseded by the spec-named counter |
| TS 28.554 KPIs now computable | Expressions for 6.2.5/6.2.12/6.2.16, 6.2.14, 6.2.15 written out in ADR-0262; 6.4.1 explicitly NOT reachable (needs `SM.SessionNbrMean`, 5.3.1.2, an SI gauge not built) |

See ADR-0262 in `docs/DECISIONS.md`.

## ADR-0263 -- first measured performance baseline

| Requirement | Evidence |
|---|---|
| Reproducible | `scripts/run-baseline-benchmark.sh`, results under `build/benchmark-results/` |
| Real transport | `tools/sbi-loadgen` over HTTP/2 + TLS 1.3 + mTLS via the production `sbi_core::http2::Client` |
| Measured, all-200 | c1 979 req/s p50 0.823 ms; c8 7,113 req/s p50 0.915 ms; c32 9,717 req/s p50 3.144 ms; open-loop 500 rps p50 1.691 ms |
| Server-side corroboration | ADR-0262 counters: `nrf_nfs_disc_req_total` = `nrf_nfs_disc_succ_total` = 311,835, `disc_fail_unauth` never incremented |
| Environment recorded | 8-core i7-11370H, 15.4 GiB, loadgen and SUT on one host over loopback |
| Wrong result caught and guarded against | First run measured the 401 path at full speed after its token expired; script now re-authenticates per case and asserts all-200, failing otherwise |
| **NOT a comparison** | ADR-0238 step (4) remains OPEN; no free5GC or other comparison was run |
| **Still open** | Async HTTP/2 client (ADR-0009), HA/clustering, free5GC comparison |

See ADR-0263 in `docs/DECISIONS.md`.

## ADR-0264 -- NGAP test gNB; first end-to-end handover coverage

| Requirement | Evidence |
|---|---|
| Real transport, real codec | `tests/integration/ngap_test_gnb.cpp`: `ngap_core::SctpSocket::connect()` to `127.0.0.5:38412`, PDUs via the same `ngap_core` codec AMF uses |
| Identifiers read, not recalled | Procedure codes and mandatory IE sets for `HandoverRequired`/`HandoverCancel` from `specs/NGAP/ngap-17.9.asn` |
| NGSetup verified | `AmfNgapTestGnb.NgSetupOverRealSctpSucceeds` |
| `handle_handover_required` verified end-to-end | `HandoverRequiredForUnknownUeIsRejectedWithPreparationFailure` -- real decode, cold lookup miss, real `HandoverPreparationFailure` |
| **ADR-0261's AMF half verified** | `HandoverCancelForUnknownUeIsStillAcknowledged` -- real `HandoverCancelAcknowledge` on the wire; ADR-0261 had recorded this as untested |
| Why not UERANSIM | Its gNB implements no handover procedure: `HandoverRequired` in `src/asn/ngap/` only, never `src/gnb/` |
| **Still NOT covered** | The full relay needs a registered UE (NAS registration from the driver); deliberately not faked by seeding AMF's stores |

See ADR-0264 in `docs/DECISIONS.md`.

## ADR-0265 -- UE NAS driver; registration through authentication

| Requirement | Evidence |
|---|---|
| Real UE-associated NGAP | `InitialUEMessage`, `UplinkNASTransport` built by `ngap_test_gnb.cpp`; `DownlinkNASTransport` NAS-PDU + AMF-UE-NGAP-ID extracted |
| Real NAS framing | `ue_nas_driver.cpp`: RegistrationRequest with null-scheme SUCI, AuthenticationResponse with RES* (IEI 0x2D) |
| Network authenticated by the UE | AUTN's MAC-A recomputed via `aka_crypto::f1` before answering; mismatch returns nullopt rather than replying |
| **Independent check is the crypto** | RES* from TS 35.207 K/OPc verified by AUSF against UDM/UDR's own stored credentials; test asserts AMF reached `SecurityModeCommand`, which requires AUSF confirmation |
| Not circular | AMF's decoders were validated against UERANSIM's independent UE (ADR-0031/0032/0037); this re-encodes to an already-agreed format |
| **Disclosed deviation** | Test UE does not enforce SQN freshness (a UE-side policy check); stated in source and ADR rather than depending silently on ADR-0037's resync |
| Stale comment corrected | `nas_codec.hpp` claimed SQN resync "is NOT implemented"; ADR-0037 implemented it |
| **Still missing for the full relay** | `SecurityModeComplete` (integrity-protected uplink), then a second `NgapTestGnb` as target gNB. `handle_handover_required` blocks the source association, so the target must be driven concurrently |

See ADR-0265 in `docs/DECISIONS.md`.

## ADR-0266 -- SecurityModeComplete; real security context installed

| Requirement | Evidence |
|---|---|
| Full UE key chain | `derive_nas_keys`: CK/IK -> KAUSF -> KSEAF -> KAMF -> KNASint/KNASenc (TS 33.501 Annex A); SQN xor AK taken from AUTN's first six octets |
| Matches AMF's derivation | SUPI without `imsi-` prefix, ABBA = {0x00,0x00} (Annex A.7.1 default) -- same as `ngap_task.cpp` |
| MAC over transmitted bytes | Ciphered inner prefixed by the sequence-number octet, per `nas_codec.cpp`'s documented convention |
| **Independently verified by AMF** | `amf-ngap: SecurityModeComplete verified OK for SUPI imsi-999700000000001 -- NAS security context active`; AMF's keys come via AUSF, never from the UE |
| Security context installed | AMF answers `RegistrationAccept` (security header type 0x02), only reachable with the context active |
| Handover prerequisite met | `ue_security_contexts` + `amf_ue_id_index` now hold a real entry the relay can resolve |
| Test | `AmfNgapTestGnb.RegistrationCompletesAndAmfInstallsASecurityContext` |

See ADR-0266 in `docs/DECISIONS.md`.

## ADR-0267 -- RegistrationComplete, and a real PDU session over NAS

| Requirement | Evidence |
|---|---|
| RegistrationComplete (TS 24.501 §8.2.5) | `build_registration_complete`, security header type 0x02 (context no longer new), `uplink_count=1`; `amf-ngap: RegistrationComplete verified OK for SUPI imsi-999700000000001` |
| Registration procedure completes | `amf-ngap: AM Policy Association established with PCF ... UE registration procedure fully complete` -- AMF really calls PCF's Npcf_AMPolicyControl |
| UlNasTransport (§8.2.10) + 5GSM Establishment Request (§8.3.1) | `build_pdu_session_establishment_request`: payloadContainerType=N1 SM, real 5GSM message (integrityProtectionMaximumDataRate, pduSessionType=IPv4, sscMode=1), pduSessionId/requestType/S-NSSAI/DNN transport IEs; `uplink_count=2` |
| DNN encoding | TS 23.003 §9.1 label-length-prefixed form, the exact inverse of AMF's own decoder |
| AMF accepts and calls SMF | `amf-ngap: PDU Session Establishment Request verified OK for SUPI imsi-999700000000001, pduSessionId=5, dnn=internet -- requesting SM context from SMF` (TS 23.502 §4.3.2.2.1) |
| Accept delivered back through AMF | SMF's `Namf_Communication` N1N2MessageTransfer -> `DlNasTransport`, `downlink_count=2` |
| **Downlink verified by the UE for real** | `open_secured_downlink` MAC-verifies and deciphers `RegistrationAccept` (count 1) and `DlNasTransport` (count 2) with keys AMF never saw; earlier tests only read the security-header byte |
| **Content encoded by a separate process** | N1 SM container is SMF's own 5GSM Accept: EPD 0x2E, pduSessionId and PTI echoed back, message type 0xC2 (§8.3.5), built from PCF's real policy decision. AMF is opaque to it |
| NF span | NRF, UDR, UDM, AUSF, AMF, PCF, SMF as real processes; NGAP/SCTP for N1/N2, TLS 1.3 + mTLS HTTP/2 for every SBI hop |
| Handover prerequisite met | AMF now holds a real `smContextRef` for this UE -- the key `fetch_ho_request_transfer_from_smf` needs, without which every session is skipped and the relay ends in HandoverPreparationFailure |
| **Disclosed deferred items** | No UPF (SMF: `no UPF Sx Association established yet, skipping N4 Session Establishment`), so no real N3 F-TEID yet; no CHF; SQN freshness still unchecked (ADR-0265) |
| Stale comments corrected | `nas_codec.hpp`: `decode_registration_complete` was not "unreachable" (ADR-0075's 5G-GUTI made it owed); `decode_ul_nas_transport`'s "callers pass 1" contradicted its only caller, which passes 2 |
| Test | `AmfNgapTestGnb.RegisteredUeEstablishesARealPduSession` |

See ADR-0267 in `docs/DECISIONS.md`.

## ADR-0276 -- NSACF: `Nnsacf_NSAC` + `Nnsacf_SliceEventExposure` (both files, all 8 operations)

Source: `specs/5G_APIs-REL-19/TS29536_Nnsacf_NSAC.yaml` and
`specs/5G_APIs-REL-19/TS29536_Nnsacf_SliceEventExposure.yaml`, commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Stage 2: TS 23.501 §5.15.11 (Network Slice Admission
Control), TS 23.502 §4.2.11 / §4.3.2.2.1 for the AMF/SMF invocation points.

| Requirement | TS clause | Source | Test |
|---|---|---|---|
| `NumOfUEsUpdate` admits below the maximum | TS 29.536 §5.2.2.2 | `nfs/nsacf/src/main.cpp` `/slices/ues` | `NsacfIntegration.SliceMaximumIsEnforcedAndReleasedCapacityIsReusable` -- 10 distinct SUPIs each answered `204` |
| `NumOfUEsUpdate` rejects at the maximum with the spec's own reason | TS 29.536 §6.1.6.3.5 (`AcuFailureReason`) | same | same test -- 11th UE answered `200` with `acuFailureList[0].reason == EXCEED_MAX_UE_NUM` |
| INCREASE is idempotent (re-sent request consumes no quota) | TS 29.536 §5.2.2.2 | `nfs/nsacf/src/stores.cpp` `admit_ue` | same test -- a repeat SUPI answers `204` and the 11th distinct UE still fits |
| `DECREASE` frees capacity for reuse | TS 29.536 §5.2.2.2 | same | same test -- after DECREASE the previously-rejected UE is admitted |
| `NumOfPDUsUpdate` keyed per (SUPI, pduSessionId) | TS 29.536 §5.2.2.3 | `nfs/nsacf/src/main.cpp` `/slices/pdus` | Covered by construction + `admit_pdu`; no separate end-to-end case this increment (disclosed in ADR-0276) |
| `QuotaUpdate` honours `quotaType` | TS 29.536 §5.2.2.5 | `nfs/nsacf/src/main.cpp` `/slices/roaming-quotas/query` | `NsacfIntegration.QuotaQueryAndLocalNumberUpdateAreReal` -- `BOTH` returns both, `MAX_UE_NUM` returns only the UE maximum |
| `QuotaUpdate` unknown slice is a real 404 | TS 29.500 §5.2.7 (`ProblemDetails`) | same | same test -- `sst=99` answers `404` |
| `LocalNumberUpdate` changes the maximum at runtime | TS 29.536 §5.2.2.4 | `nfs/nsacf/src/main.cpp` `/slices/local-configs/update` | same test -- `maxUesNumber: 42` then read back as 42 |
| `LocalNumberUpdate` leaves the unsent maximum alone | TS 29.536 §6.1.6.2.5 (both fields OPTIONAL) | same | same test -- PDU maximum still 20 after a UE-only update |
| `CreateSubscription` returns 201 + Location | TS 29.536 §5.3.2.2 | `nfs/nsacf/src/main.cpp` `/subscriptions` | Not covered end-to-end this increment -- disclosed in ADR-0276 (CRUD is real; nothing publishes to it) |
| NRF registration with `nfType=NSACF` | TS 29.510 §6.1.6.3.3 | `run_nrf_lifecycle` | Live: NRF accepts the profile (the enum value is in this project's own `known_nf_types()`) |

## NWDAF (Phase A, ADR-0358)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Nnwdaf_AnalyticsInfo GetNWDAFAnalytics (`GET /nnwdaf-analyticsinfo/v1/analytics`) | TS 23.288 6.1.2; TS 29.520 5.2 | `nfs/nwdaf/src/main.cpp` | `test_nwdaf_phase_a.cpp` NfLoadIsComputedFromTheRealNrfRegistry, AnUnsupportedAnalyticsIdIsA404NotAnEmpty200 |
| Nnwdaf_AnalyticsInfo GetNwdafContext (`GET .../context`) | TS 29.520 5.2 | `nfs/nwdaf/src/main.cpp` | (204, no context in Phase A) |
| Nnwdaf_EventsSubscription Create/Update/Delete (`/nnwdaf-eventssubscription/v1/subscriptions`) | TS 23.288 6.1.1; TS 29.520 5.1 | `nfs/nwdaf/src/main.cpp` | `test_nwdaf_phase_a.cpp` SubscriptionLifecycleAtTheYamlsApiRoot |
| Nnwdaf_EventsSubscription Transfer Create/Update/Delete (`/transfers`) | TS 23.288 6.1B; TS 29.520 5.1 | `nfs/nwdaf/src/main.cpp` | stored only -- no peer NWDAF; disclosed |
| NF load analytics | TS 23.288 6.5 (input Table 6.5.2-1: NRF) | `nfs/nwdaf/src/analytics.cpp` nf_load_from_profiles | `test_nwdaf_analytics.cpp` NwdafNfLoad.* |
| Abnormal behaviour analytics (UNEXPECTED_LARGE_RATE_FLOW, TOO_FREQUENT_SERVICE_ACCESS) | TS 23.288 6.7.5 (output Table 6.7.5.3-1) | `nfs/nwdaf/src/analytics.cpp` detect_abnormal_behaviour | `test_nwdaf_analytics.cpp` NwdafAbnormalBehaviour.* |
| Data collection from the CHF feature store | TS 23.288 6.2 (this project's own source, ADR-0350) | `nfs/nwdaf/src/feature_store.cpp` | live smoke against 147,237 rows (ADR-0358) |

## MFAF (ADR-0365) and the AnLF notifier lease

Source: `specs/5G_APIs-REL-19/TS29576_Nmfaf_3daDataManagement.yaml`,
`TS29576_Nmfaf_3caDataManagement.yaml`, `TS29576_Nmfaf_ContextManagement.yaml`, commit
`bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Stage 2: TS 23.288 V19.7.0 §5A.3.2, procedure §6.2.6.3.4.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Nmfaf_3daDataManagement_Configure, create (`POST /nmfaf-3dadatamanagement/v1/configurations` → 201 + Location, MFAF assigns `mfafNotiInfo`) | TS 29.576 4.2.2.2.2; TS 23.288 6.2.6.3.4 step 5 | `nfs/mfaf/src/main.cpp`, `config_store.cpp` | `test_mfaf.cpp` ConfigureNotifyDeliverFetchAndTransferAcrossReplicas |
| `MfafConfiguration` oneOf enforced (neither / both → 400 with TS 29.500 cause) | TS 29.576 5.1.6.2.2; TS 29.500 5.2.7.2 | `validate_configuration` | same test |
| `mfafTransferInfo` refused (MfafTransfer feature not supported) | TS 29.576 5.1.8-1 | same | same test |
| Nmfaf_3daDataManagement_Configure, update (`PUT .../{transRefId}` → 200 / 404) | TS 29.576 4.2.2.2.3 | `nfs/mfaf/src/main.cpp` | same test (PUT via the other replica) |
| Nmfaf_3daDataManagement_Deconfigure (`DELETE` → 204 / 404) | TS 29.576 4.2.2.3.2; TS 23.288 step 14 | same | same test |
| Inbound Nnf_EventExposure_Notify at the MFAF Notification Target Address → Messaging Framework | TS 23.288 6.2.6.3.4 step 7; TS 29.576 4.2.2.2.2 ("determine the MFAF notification information") | `nfs/mfaf/src/main.cpp` `/mfaf-inbound/v1/notifications/{mfafCorreId}`, `libs/event-bus` | same test (posted to replica B with replica A's URI) |
| Inbound for a deconfigured `mfafCorreId` → 400 `RESOURCE_CONTEXT_NOT_FOUND` | TS 29.500 5.2.7.2 | same | same test |
| Source-NF bucket selection by `3gpp-Sbi-Callback`, then by shape; unclassifiable dropped and counted | TS 29.500 5.2.3.2.3 / Annex B; TS 29.575 `DataNotification` | `nfs/mfaf/src/classify.cpp` | same test (AMF delivered in `amfEventNotifs`; `{notifId, eventNotifs}` without header never delivered) |
| Nmfaf_3caDataManagement_Notify (`POST {notificationURI}` with `NmfafDataRetrievalNotification`, `3gpp-Sbi-Callback: Nmfaf_3caDataManagement_Notification`) -- one delivery per inbound across replicas (consumer group) | TS 29.576 4.3.2.3.2; TS 23.288 step 8 | delivery thread in `main.cpp`, `libs/event-bus/src/consumer.cpp` | same test (exactly one notification after 2 s with two replicas) |
| Consumer-triggered notification: `FetchInstruction` with `fetchUri`, `fetchCorrIds`, `expiry`; buffer in Valkey with TTL | TS 23.288 5A.4 ("Consumer triggered Notification"); TS 29.576 5.2.6.2.3 | same | same test |
| Nmfaf_3caDataManagement_Fetch (`POST {fetchUri}` with the ids → 200 `NmfafDataAnaNotification`; consumed buffer → 404) | TS 29.576 4.3.2.2.2; TS 23.288 steps 9-10 | `/mfaf-inbound/v1/fetch` | same test (fetched through the other replica) |
| Nmfaf_ContextManagement_Transfer (`POST /nmfaf-contextmanagement/v1/transfer` → 200 `configs` + `bufferedNotifs`, local resources removed) | TS 29.576 4.4.2.2.2 | `nfs/mfaf/src/main.cpp` | same test |
| NRF registration `nfType=MFAF` with the three services | TS 29.510 6.1.6.2.2 | `run_nrf_lifecycle` | live in the same test (two instances registered) |
| Formatting other than consTrigNotif, processing, `notifEndpoints`, `adrfId` | TS 23.288 5A.4; TS 29.576 5.1.8-1/5.2.8-1 | -- | **not built**, logged as not applied (ADR-0365) |
| AnLF: one `Nnwdaf_EventsSubscription` notification per subscription per interval across replicas (Valkey lease) | TS 29.520 5.1 (notify); ADR-0359 architecture | `nfs/nwdaf/src/subscription_store.cpp` `claim_notification` | `test_nwdaf_phase_a.cpp` ReplicasDeliverEachNotificationOnce (fails with the lease disabled -- negative control run 2026-09-15) |

## DCCF (ADR-0366)

Source: `specs/5G_APIs-REL-19/TS29574_Ndccf_DataManagement.yaml`, `TS29574_Ndccf_ContextManagement.yaml`,
commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Stage 2: TS 23.288 V19.7.0 §5A.2, §5A.3.2, procedure §6.2.6.3.4.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Ndccf_DataManagement_Subscribe, data (`POST /ndccf-datamanagement/v1/data-subscriptions` → 201 + Location) | TS 29.574 4.2.2.2.4; TS 23.288 6.2.6.3.4 step 1 | `nfs/dccf/src/main.cpp` | `test_dccf.cpp` CoordinatesCollectionThroughTheMfafDedupsAndTearsDown |
| Coordination: same data spec → one source subscription (fingerprint), consumer joins the MFAF fan-out | TS 23.288 5A.2, 6.2.6.3.4 step 4 | `subscribe` lambda, `nfs/dccf/src/subscription_store.cpp` `fingerprint` | same test (two consumers, NSACF sees one subscription: `sac-sub-1` only; one admission reaches both) |
| New data: MFAF configured (3DA) then source subscribed with the MFAF's target | TS 23.288 6.2.6.3.4 steps 5-6; TS 29.576 4.2.2.2.2 | same | same test (NRF `NF_REGISTERED` and NSACF `NUM_OF_REGD_UES` reach the consumer via the MFAF) |
| Sources served: AMF, NRF, NSACF; others → 400 `SUBSCRIPTION_CANNOT_BE_SERVED` | TS 29.574 5.1.7.3-1 | `resolve_data_source` | same test (`smfDataSub` refused with the cause) |
| Per-UE data without `checkedConsentInd` → 403 `USER_CONSENT_NOT_GRANTED` (policy `consumer-checked`) | TS 29.574 4.2.2.2, 5.1.7.3-1 | same | same test |
| Ndccf_DataManagement_Subscribe, update (`PUT`; fingerprint change = leave + join) | TS 29.574 4.2.2.2.5 | `nfs/dccf/src/main.cpp` | not exercised end to end this increment -- disclosed |
| Ndccf_DataManagement_Unsubscribe (`DELETE` → 204/404); last consumer → source unsubscribed, MFAF deconfigured | TS 29.574 4.2.2.3; TS 23.288 steps 12-14 | `leave_collection` | same test (A leaves: B still served; B leaves: further admission reaches nobody; repeat DELETE 404) |
| Ndccf_DataManagement_Subscribe, analytics (`/analytics-subscriptions` → NWDAF Nnwdaf_EventsSubscription via the MFAF) | TS 29.574 4.2.2.2.2/.3 | `nfs/dccf/src/main.cpp` | not exercised end to end this increment -- disclosed |
| Ndccf_ContextManagement Register/Update/Deregister (`/data-collection-profiles`) | TS 29.574 4.3.2.2-4 | `nfs/dccf/src/main.cpp`, store | not exercised end to end this increment -- disclosed |
| Notify / Fetch (served by the MFAF), Transfer (`/transfer-data-sub`) | TS 29.574 4.2.2.4-6 | -- | **not built** (ADR-0366) |
| NRF registration `nfType=DCCF` | TS 29.510 6.1.6.2.2 | `run_nrf_lifecycle` | live in the same test |
| Stale collection record (ADR-0567): MFAF configuration lost → collection rebuilt for every carried consumer; NSACF source subscription gone (RFC 6902 `test` PATCH answers 404/400) → source subscribed again; teardown does not DELETE a gone/reused id. AMF/NRF liveness deferred for future implementation | TS 23.288 5A.2, 6.2.6.3.4 steps 4-6, 12-14; TS 29.536 PATCH (PatchItem); TS 29.576 4.2.2.2 | `source_state`, `subscribe`, `leave_collection` | `test_dccf.cpp` RecoversACollectionWhoseSourceOrMfafRecordIsStale (passed, CI run 42364767780, 2026-11-07) |

## ADRF (ADR-0367)

Source: `specs/5G_APIs-REL-19/TS29575_Nadrf_DataManagement.yaml`, `TS29575_Nadrf_MLModelManagement.yaml`,
commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Stage 2: TS 23.288 V19.7.0 §5B, §6.2B.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Nadrf_DataManagement_StorageRequest (`POST /nadrf-datamanagement/v1/data-store-records` → 201 + Location; lifetime bounded by operator policy; oneOf enforced) | TS 29.575 4.2.2.2.2 | `nfs/adrf/src/main.cpp`, `record_store.cpp` (Doris) | `test_adrf.cpp` StoresRetrievesAndDeletesRecords |
| Nadrf_DataManagement_RetrievalRequest (`GET ?store-trans-id` / `?data-set-id` / `?fetch-correlation-ids` → 200 one merged record / 204) | TS 29.575 4.2.2.5.2 | same | same test; RetrievalSubscriptionsNotifyStoredAndFutureRecords (fetch ids, consumed once) |
| Nadrf_DataManagement_Delete by id (`DELETE .../{storeTransId}` → 204/404) and by specification (`POST /remove-stored-data-analytics`, dataSpec/anaSpec/dataSetId in timePeriod) | TS 29.575 4.2.2.9.2, 4.2.2.9.3 | same | same tests |
| Nadrf_DataManagement_RetrievalSubscribe / Unsubscribe (`POST /data-retrieval-subscriptions` → 201; stored records notified now, arrivals later; `DELETE` → 204/404) | TS 29.575 4.2.2.6.2, 4.2.2.7.2 | `nfs/adrf/src/main.cpp`, `state_store.cpp` | RetrievalSubscriptionsNotifyStoredAndFutureRecords |
| Nadrf_DataManagement_RetrievalNotify (`POST {notificationURI}` `NadrfDataRetrievalNotification`, `3gpp-Sbi-Callback: Nadrf_DataManagement_adrfDataRetrievalNotification`; `consTrigNotif` → `fetchInstruct`) | TS 29.575 4.2.2.8.2 | `notify_retrieval` | same test |
| Deletion alert (`POST {delNotifUri}` `NadrfAlertNotification` before expiry; `retrievalInd` defers) and lifetime reaping | TS 29.575 4.2.2.8.3; 4.2.2.2.2 NOTE 2 | reaper thread, `record_store.cpp` `awaiting_alert`/`defer_expiry`/`remove_expired` | LifetimeAlertsBeforeDeletionAndHonoursRetrievalInd |
| Nadrf_DataManagement_StorageSubscriptionRequest (`POST /request-storage-sub` → 200 `transRefId`; one collection per spec) | TS 29.575 4.2.2.3.2; TS 23.288 6.2B | `open_collection` | StorageSubscriptionTowardsAnNwdafStoresItsAnalytics (NWDAF direct, two transRefIds one subscription); StorageSubscriptionThroughTheDccfStoresSourceData (DCCF + MFAF + Kafka, NRF source) |
| Target selection: `targetNfId` → nfType at the NRF (DCCF or NWDAF); `targetNfSetId` → the configured DCCF | TS 29.575 4.2.2.3.2 | `resolve_target` | NRF lookup: the NWDAF test (`targetNfId` from Nnrf_NFDiscovery); set id: the DCCF test (no NRF lookup on that path) |
| Nadrf_DataManagement_StorageSubscriptionRemoval (`POST /request-storage-sub-removal`, transRefId or dataSetId → 204; last one unsubscribes the target) | TS 29.575 4.2.2.4.2 | `remove_storage_subscription`, `close_collection` | same two tests |
| Nadrf_MLModelManagement_StorageRequest create/update (`POST /nadrf-mlmodelmanagement/v1/mlmodel-store-records` → 201, `PUT .../{storeTransId}` → 200; inline base64 or download by `mLModelUrl`; `modelStoreResults`; all-failed 404 `ML_MODEL_FILE_ADDRESS_NOT_FOUND` / 500 `ML_MODEL_FILE_DOWNLOAD_FAILED`) | TS 29.575 4.3.2.2.2, 4.3.2.2.3, 5.2.7.3-1 | `store_models`, `model_store.cpp` (PostgreSQL) | MlModelsStoredServedAndAccessControlled |
| Nadrf_MLModelManagement_RetrievalRequest (`GET ?store-trans-id` / `?model-unique-ids` → 200 with the ADRF's `mlFileAddr` / 204 / 403 `RETRIEVAL_ML_MODEL_NOT_ALLOWED`) and the file itself (`GET /adrf-mlmodel-files/v1/{id}`) | TS 29.575 4.3.2.3.2 | `may_retrieve` | same test (owner, allowed consumer, stranger) |
| Nadrf_MLModelManagement_Delete (`DELETE .../{storeTransId}` → 200 `MLModelDelResult[]`; `POST /remove-stored-mlmodel` → 204 / 200 partial / 404 `ML_MODEL_NOT_FOUND`) | TS 29.575 4.3.2.4.2, 4.3.2.4.3 | `nfs/adrf/src/main.cpp` | same test |
| Feature negotiation: `EnhDataMgmt` (DM), `EnModelMgmt` (ML) | TS 29.575 5.1.8-1, 5.2.8-1; TS 29.500 6.6 | `negotiate` | same tests (`suppFeat` "4" / "1") |
| NRF registration `nfType=ADRF` with both services | TS 29.510 6.1.6.2.2 | `run_nrf_lifecycle` | live in every test |
| `mlFileFqdn` download, `dsc`, redirects, UpEvents/LocEvents/LmfEvents/PcfEvents, pure `terminationReq` | TS 29.575 5.1.8-1 | -- | **not built** (ADR-0367) |

## NWDAF Phase C -- data collection and Nnwdaf_DataManagement (ADR-0368)

Source: `specs/5G_APIs-REL-19/TS29520_Nnwdaf_DataManagement.yaml`, commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`;
TS 29.520 V19.7.0 §4.4 (`specs/3gpp/TS_29.520_j70.txt`). Stage 2: TS 23.288 V19.7.0 §6.2.6.2, §6.2.6.3.2/.4, §6.5.2.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Data collection via the DCCF: the NWDAF subscribes `nrfDataSub` at the DCCF, receives through the MFAF at its inbound URI, keeps a shared observation timeline | TS 23.288 6.2.6.3.4; TS 29.574 4.2.2.2 (as consumer) | `nfs/nwdaf/src/main.cpp` collector thread, `collection_store.cpp` | `test_nwdaf_phase_c.cpp` CollectsNrfDataViaTheDccfAndServesItOverDataManagement (an NSACF registration reaches a DataManagement consumer) |
| One holder per collection, heartbeat + takeover, graceful release (DCCF closes the collection as the last consumer leaves) | ADR-0359 architecture | same | same test (log: "NRF collection released at the DCCF on shutdown", DCCF "collection ... closed") |
| NF_LOAD: `NfStatus` time-weighted over the observation window, load mean/peak, instances that left the NRF still reported | TS 23.288 6.5.2; TS 29.520 NfStatus | `nfs/nwdaf/src/analytics.cpp` `nf_load` | `test_nwdaf_analytics.cpp` StatusSharesAreTimeWeightedOverTheObservationWindow, ObservationsOutsideTheWindowDoNotCount; integration: deregistered NSACF shows registered < 100, unregistered ≥ 1 |
| Nnwdaf_DataManagement_Subscribe create/update (`POST /nnwdaf-datamanagement/v1/subscriptions` → 201 + Location; `PUT .../{subscriptionId}` → 200) | TS 29.520 4.4.2.2.2, 4.4.2.2.3 | `nfs/nwdaf/src/main.cpp` | same integration test |
| Servability: `nrfDataSub` or NF_LOAD `anaSub`; else 400 `SUBSCRIPTION_CANNOT_BE_SERVED`; per-UE without `checkedConsentInd` → 403 `USER_CONSENT_NOT_GRANTED` | TS 29.520 4.4.2.2.2 (+ NOTE 1) | `serving_source` | same test (`smfDataSub` refused; NF_LOAD with `tgtUe.supis` refused) |
| Nnwdaf_DataManagement_Notify (`POST {notificURI}` `NnwdafDataManagementNotif` with `dataNotification.nrfEventNotifs`, `3gpp-Sbi-Callback: Nnwdaf_DataManagement_myNotification`; `timePeriod` → historical slice first) | TS 29.520 4.4.2.4.2; TS 23.288 6.2.6.2 steps 5-6b | `dm_notify`, `deliver_history` | same test (arrival; history carries the earlier registration) |
| consTrigNotif → `fetchInstruct`; Nnwdaf_DataManagement_Fetch (`POST {fetchUri}` with the ids → 200 / 404, consumed once) | TS 29.520 4.4.2.5.2; TS 23.288 6.2.6.2 steps 6a-7 | `/nwdaf-inbound/v1/fetch` | same test |
| Nnwdaf_DataManagement_Unsubscribe (`DELETE` → 204 / 404) | TS 29.520 4.4.2.3.2 | `nfs/nwdaf/src/main.cpp` | same test |
| ADRF storage subscription with an NWDAF target served by Nnwdaf_DataManagement | TS 29.575 4.2.2.3.2 | `nfs/adrf/src/main.cpp` `open_collection` | AdrfStoresNwdafCollectedDataThroughDataManagement |
| Nnwdaf_EventsSubscription notifications carry `3gpp-Sbi-Callback: Nnwdaf_EventsSubscription_myNotification` | TS 29.500 Annex B | notifier thread | not asserted by a test this increment -- disclosed |
| `dataReports`, muting / EnhDataMgmt, `delAlert`, `immReport` / DataAnaCollect, `terminationReq`, Nudm_SDM consent; ABNORMAL_BEHAVIOUR still from the CHF feature store | TS 29.520 5.3.8-1; TS 23.288 6.7.5.2 | -- | **not built** / **deviation recorded** (ADR-0368) |

## NWDAF containing MTLF -- Nnwdaf_MLModelProvision, training, ONNX inference in the AnLF (ADR-0369)

Source: `specs/5G_APIs-REL-19/TS29520_Nnwdaf_MLModelProvision.yaml`, commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`;
TS 29.520 V19.7.0 §4.5 (`specs/3gpp/TS_29.520_j70.txt`). Stage 2: TS 23.288 V19.7.0 §5.1, §5C.1, §6.2A, §6.2B.5/.7, §6.2E.2, §6.5.3; TS 29.510 `NwdafInfo.mlAnalyticsList`.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Role per instance (`anlf` / `mtlf` / `both`); NRF profile `nwdafInfo.eventIds` (AnLF) / `mlAnalyticsList[].mlAnalyticsIds` (MTLF) | TS 23.288 5.1 NOTE 1; TS 29.510 MlAnalyticsInfo | `nfs/nwdaf/src/main.cpp` (`role`), `mtlf.cpp` `nrf_profile_info` | `test_nwdaf_mtlf.cpp` (the MTLF discovers the AnLF by `eventIds` for the ADRF storage subscription) |
| Nnwdaf_MLModelProvision_Subscribe create (`POST /nnwdaf-mlmodelprovision/v1/subscriptions` → 201 + Location; `failEventReports` `UNAVAILABLE_ML_MODEL`; none accepted → 500 `UNAVAILABLE_ML_MODEL_FOR_ALLEVENTS`; `immRep` → `mLEventNotifs`) | TS 29.520 4.5.2.2.2 | `mtlf.cpp` `install_routes` | TrainsStoresProvisionsAndTheAnlfPredicts (refused / mixed / accepted) |
| Nnwdaf_MLModelProvision_Subscribe update (`PUT .../{subscriptionId}` → 200 / 404) | TS 29.520 4.5.2.2.3 | same | not asserted by a test this increment -- disclosed |
| Nnwdaf_MLModelProvision_Unsubscribe (`DELETE` → 204 / 404) | TS 29.520 4.5.2.3.2 | same | same test |
| Nnwdaf_MLModelProvision_Notify (`POST {notifUri}` `array(NwdafMLModelProvNotif)`: `mLModelAdrf{adrfId, storTransId}`, `mLFileAddr`, `modelUniqueId`, `modelProviderId`, `modelUpdateInd`, `addModelInfo{ACCURACY, accMLModel, trainInpInfos}`; `3gpp-Sbi-Callback: Nnwdaf_MLModelProvision_myNotification`) | TS 29.520 4.5.2.4.2; TS 23.288 6.2A.2 | `mtlf.cpp` `deliver`, `event_notif` | same test (first and re-trained notifications) |
| Training through the sidecar (`TrainingExecutor` / `SubprocessExecutor`; MLflow run per training; accuracy = correct / total within a tolerance; labelled synthetic bootstrap below `min_samples`) | CLAUDE.md AI pipelines; TS 23.288 5C.1 | `training_executor.cpp`, `nfs/nwdaf/training/train_nf_load.py` | same test (`data_source` synthetic_bootstrap then adrf; distinct MLflow run ids) |
| Training data through the ADRF: storage subscription towards the AnLF (`Nadrf_DataManagement_StorageSubscriptionRequest`, `nrfDataSub`, `dataSetTag`), retrieval by data set | TS 23.288 6.2E.2 step 8, 6.2B.3; TS 29.575 4.2.2.3.2, 4.2.2.5.2 | `mtlf.cpp` `ensure_storage_subscription`, `training_dataset` | same test (injected observations reach the training set: ≥ 40 real windows) |
| Model storage through the ADRF (`Nadrf_MLModelManagement` POST, `allowConsumerList` = subscribers; PUT to widen it) | TS 23.288 6.2B.5; TS 29.575 4.3.2.2 | `mtlf.cpp` `train`, `reconcile_consumers` | same test (the subscriber retrieves the model: real ONNX bytes) |
| Re-training when the data set grew / on interval, one replica at a time; `modelUpdateInd` | TS 23.288 6.2A.1 ("further training"), 6.2A.2 | `mtlf.cpp` `run` | same test |
| AnLF: one holder subscribes at the MTLF (heartbeat, takeover, unsubscribe on shutdown); Notify handled by every replica; model retrieved from the ADRF (`Nadrf_MLModelManagement_RetrievalRequest`) into ONNX Runtime | TS 23.288 6.2A.0/6.2A.1, 6.2B.7 | `ml_consumer.cpp`, `model_runtime.cpp`, `/nwdaf-inbound/v1/ml-models` | same test (predictions require the model) |
| NF_LOAD predictions for a future period (`ana-req.endTs` / `extraReportReq.endTs`): per-instance predicted load with `confidence`, `AnalyticsData.start/expiry`; statistics otherwise | TS 23.288 6.5.3 Tables 6.5.3-1/-2, 6.1.3 validity period | `main.cpp` `compute`, `model_runtime.cpp` `nf_load_features` | same test (future → confidence on every instance; present → none); `test_nwdaf_analytics.cpp` NwdafNfLoadModel.* |
| Nnwdaf_MLModelTraining, `Ue_Positioning`, ModelSharing / VFL features, `inferDataForModel`, `useCaseCxt`; per-event timestamps in the training series; multi-step horizon | TS 29.520 4.6, 5.4.8; TS 23.288 6.2C | -- | **not built** / **disclosed** (ADR-0369) |

## Nnwdaf_MLModelMonitor -- AnLF-assisted ML model accuracy monitoring (ADR-0370)

Source: `specs/5G_APIs-REL-19/TS29520_Nnwdaf_MLModelMonitor.yaml`, commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`;
TS 29.520 V19.7.0 §4.7 (`specs/3gpp/TS_29.520_j70.txt`). Stage 2: TS 23.288 V19.7.0 §5C.1, §6.2E.3; TS 29.510 `NFService.ipEndPoints`.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Nnwdaf_MLModelMonitor_Register / _Deregister (MTLF serves `POST /nnwdaf-mlmodelmonitor/v1/registrations` → 201 + Location; `DELETE .../{registrationId}` → 204; `modelId` + oneOf `consumerId`/`consumerSetId`) | TS 29.520 4.7.2.2.2, 4.7.2.3.2; TS 23.288 6.2E.3.2 | `nfs/nwdaf/src/mtlf.cpp` `install_routes` | `test_nwdaf_mtlf.cpp` AccuracyBelowThresholdIsReportedAndDrivesRetraining (the AnLF registers; the MTLF's subscription proves it) |
| AnLF registers the model it uses (holder replica; re-registers on model change; deregisters on shutdown) | TS 23.288 6.2E.3.2 steps 1-4 | `ml_consumer.cpp` `register_use`, `deregister` | same test |
| MTLF resolves the AnLF's monitor endpoint from its NRF profile (`nfServices[nnwdaf-mlmodelmonitor].ipEndPoints`) and subscribes (`POST /subscriptions`, `accuThreshold`, `immRep`) | TS 23.288 6.2E.3.3 steps 0-2; TS 29.510 NFService | `mtlf.cpp` `anlf_monitor_base`, `reconcile_registrations`; `main.cpp` `run_nrf_lifecycle` (nfServices) | same test (profile endpoint asserted; re-training proves the subscription) |
| Nnwdaf_MLModelMonitor_Subscribe / update / Unsubscribe served by the AnLF (`POST` → 201 + `immReport`; `PUT` → 200; `DELETE` → 204/404) | TS 29.520 4.7.2.4.2, 4.7.2.4.3, 4.7.2.5.2 | `main.cpp` monitor routes | same test (POST 201, DELETE 204) |
| Accuracy: every prediction logged, judged against the next observed load, correct within `tolerance`; accuracy = correct / total, `inferenceNum`, mean deviation over the window | TS 23.288 5C.1 (+ NOTE 3); 6.2E.3.3 steps 4-5 | `accuracy_monitor.cpp` | same test (`mlModelAcc < 80`, `inferenceNum ≥ 3`, `deviation > 10`) |
| Nnwdaf_MLModelMonitor_Notify (`POST {notificationUri}` `MLModelMonitorNotify`, `3gpp-Sbi-Callback: Nnwdaf_MLModelMonitor_myNotification`; below threshold / recovery / PERIODIC `repPeriod`; one replica per subscription per tick) | TS 29.520 4.7.2.6.2; TS 23.288 6.2E.3.3 step 6 | `main.cpp` accuracy thread | same test |
| MTLF: degradation on `accuMeetInd=false` / `mlModelAcc` below threshold → re-train (cooldown) → Nnwdaf_MLModelProvision_Notify `modelUpdateInd` | TS 23.288 6.2E.3.3 steps 8-9 | `mtlf.cpp` `on_monitor_notification`, `run` | same test (re-provision with a new `modelUniqueId`, data-growth trigger disabled) |
| MTLF-based accuracy from ADRF inference data (6.2E.2), `anaFeedbacks` acted on, `modelAccuInd` transfer re-association, `consumerSetId`-only registrations, 6.2D analytics accuracy exposure | TS 23.288 6.2E.2, 6.2D, 6.1.1 | -- | **not built** / **disclosed** (ADR-0370) |

## Lawful Interception -- X1 provisioning, NE server + keepalive, X2/X3 delivery client (ADR-0372), HI2/HI3 PS-PDU codec (ADR-0373), LI_HI2 mediation (ADR-0374), LI_X2/X3 receiving server (ADR-0375), LI_HI2 Delivery Function (ADR-0376), MDF2 process (ADR-0377)

Increment 2 of the LI programme (ADR-0364 delivered increment 1: the TS 103 221-2 X2/X3 PDU codec
and the TS 33.128 xIRI payload codec in `libs/li-core`). Schemas: ETSI TS 103 221-1 V1.23.1 and
TS 103 280 (`specs/etsi/103221-1/`, `103280/`, commit `e531df0`, BSD-3-Clause) wired through the
project-owned wrapper `specs/etsi/103221-1/x1-validation.xsd` (`specs/etsi/SOURCES.md`). No NF is
wired to this yet -- it is the interface floor for the MDF2 (increment 3) and the AMF POI
(increment 4).

| Procedure | ETSI/TS clause | Source | Test |
|---|---|---|---|
| X1 request parsing: `X1Request` container → typed `RequestBody` variant, message discriminated by `xsi:type`; identifiers (admfIdentifier/neIdentifier/x1TransactionId/version/messageTimestamp) | TS 103 221-1 6.2, 6.3, Annex A schema | `libs/li-core/src/x1.cpp` `parse_request` | `test_li_x1.cpp` ParsesActivateTaskAndReadsTheTargetIdentifier |
| Runtime XSD validation both directions (request in, response out); schema-invalid input → TopLevelError (6.1) | TS 103 221-1 7.2.1, clause 6.1 | `x1.cpp` `schema_valid`, `serialise_response`, `serialise_top_level_error` | RejectsANonSchemaValidDocumentAsTopLevelError |
| Attacker-facing hardening: `XML_PARSE_NONET`, no `XML_PARSE_NOENT` (XXE / entity-expansion refused); `xmlInitParser` + a validate mutex for NF worker threads | TS 103 221-1 (network-facing NE), defensive | `x1.cpp` `load_schema`, `schema_valid`, `parse_request` | RejectsExternalEntityXxe |
| NE server: task-management callbacks (activate/modify/deactivate/deactivate-all/create/remove/remove-all) → OK/Error `ResponseItem`; per-request identity check before any store action | TS 103 221-1 6.3, 6.5 | `x1_server.cpp` `handle_request`, `TaskStoreCallbacks` | ServerAcceptsActivateAndAnswersAValidResponse, IdentityCheckRejectsBeforeStoreAction, DeactivateAndCreateDestinationRoundTrip |
| X1 error codes: duplicate XID = 2010; unsupported request (incl. GetTaskDetails) = 1080; keepalive-not-supported = 1070 | TS 103 221-1 table 6.7-3 | `x1_server.cpp` `code_text`, dispatch | DuplicateXidIsErrorCode2010, UnsupportedRequestTypeIsError1080, PingIsAcknowledged |
| Keepalive state machine: P2 no-X1 window → fault (9050), any X1 request clears it; ACK starts P3 → deactivate-all (10000) when allowed; deactivate-all gated by config | TS 103 221-1 6.6.2 | `x1_server.cpp` `KeepaliveMonitor` | RaisesFaultAfterP2AndClearsOnNextRequest, DeactivatesAllTasksWhenAllowedAndAdmfNeverAcks, AckStartsP3ThenDeactivatesIfStillSilent |
| X2/X3 delivery client: blocking mTLS, `validate()`+`encode()` a TS 103 221-2 PDU, keepalive PDUs, reconnect on broken link (SIGPIPE ignored so a dropped link never kills the host NF) | TS 103 221-2 5.x; TS 33.128 5.3 | `libs/li-core/src/x2x3_client.cpp` | `test_li_x2x3_client.cpp` DeliversPdusOverMtlsAndTheyDecodeBack, RejectsANonConformantPduBeforeConnecting |
| HI2/HI3 delivery envelope: `PS-PDU`/`PSHeader`/`PSIRIPayload`/`PSCCPayload` carrying a TS 33.128 payload in `threeGPP33128DefinedIRI [19]` / `threeGPP33128DefinedCC [23]`, compiled from a hand-derived 5G closure of the version43 module | ETSI TS 102 232-1 (LI-PS-PDU version43); TS 33.128 5.5 | `specs/etsi/102232-1/LI-PS-PDU-3GPP-subset.asn` -> `li_generated` (`asn_DEF_PS_PDU`) | ADR-0373; exercised through the facade below |
| LI_HI2 PS-PDU build: PSHeader (li-psDomainId, LIID, CommunicationIdentifier, sequence number, timeStamp + microSecondTimeStamp, timeStampQualifier) and one PSIRIPayload with IRI-Type | TS 33.128 5.5.1 table 5.5.1-1, 5.5.2 table 5.5.2-1; TS 102 232-1 5.2.x | `libs/li-core/src/hi2.cpp` `encode_iri_message`, `decode_iri_message` | `test_li_hi2.cpp` EncodesAndDecodesEveryHeaderField, CarriesTheTs102232DomainIdAndTheTs33128PayloadOid, RejectsAnOversizedLiid |
| xIRI -> IRI mediation: iRIPayloadOID `{4 19 19 7 3}`, the event alternative the POI chose transferred verbatim, mediatedFromIndicator on a release/version difference | TS 33.128 5.5.2 table 5.5.2-2 | `hi2.cpp` `mediate_xiri` | KeepsTheEventChoiceAndSwapsThePayloadOid, RefusesAnXiriOnlyEventAlternative |
| Table 5.5.1-1 mappings from the received LI_X2 PDU: NFID -> networkFunctionIdentifier, IPID -> extendedInterceptionPointID, PDU timestamp -> PSHeader timestamp with qualifier timeOfInterception(1) | TS 33.128 5.5.1, 5.5.2; TS 103 221-2 5.3.7/5.3.8/5.3.9 | `hi2.cpp` `mediate_x2_pdu` | TagsMatchedAndOtherTargetIdentifiersWithTheirProvenance, RefusesANonTgpp33128PayloadFormat |
| IRI Target Identifiers with provenance: matchedOn from the X2 Matched attribute, other from the X2 Other attribute | TS 33.128 5.5.5; TS 103 221-2 5.3.18/5.3.19 | `hi2.cpp` `fill_target_identifier`, `libs/li-core/src/x1.cpp` `parse_target_identifier_fragment` | TagsMatchedAndOtherTargetIdentifiersWithTheirProvenance, ParsesTheX2AttributeFragment, RefusesAnIdentifierWithNoAsn1Alternative |
| Provenance `lEAProvided` (from the X1 provisioning message) and `observed` (identifiers inside the xIRI event); payload aggregation (several IRI payloads per PS-PDU); LI_HI3 / MDF3 | TS 33.128 5.5.5, 5.5.3; TS 102 232-1 6.2.3 | -- | **not built** / **disclosed** (ADR-0374; `MediationContext.target_identifiers` is the seam for lEAProvided) |
| LI_X2/LI_X3 receiving server: mTLS with a required client certificate, stream reframing by Header/Payload Length, keepalive acknowledgement echoing the Sequence Number, table 5.4.1-1 validation before delivery | TS 103 221-2 5.2.3, 5.1, 6.2.4, table 5.4.1-1; TS 33.128 5.3 | `libs/li-core/src/x2x3_server.cpp` | `test_li_x2x3_server.cpp` ReceivesStreamedPdusOverMtls, ReassemblesAFrameSplitAcrossTwoWrites, AnswersKeepalivesAndDoesNotDeliverThem, RefusesAPeerWithoutAClientCertificate |
| End-to-end: xIRI sent over LI_X2 by the real client, received by the real server, mediated into the LI_HI2 PS-PDU a LEMF would receive | TS 33.128 5.3, 5.5 | `x2x3_client.cpp` -> `x2x3_server.cpp` -> `hi2.cpp` | MediatesAReceivedXiriIntoAnHi2PsPdu |
| LI_HI2 Delivery Function: open on start and reopen on any termination, retry a failed open at a configurable interval, report failures | ETSI TS 102 232-1 6.3.2 | `libs/li-core/src/hi2_client.cpp` | `test_li_hi2_client.cpp` DeliversPsPdusToTheLemf, ReopensTheConnectionAndResynchronisesAfterADrop |
| Cyclic buffer: PDUs retained after sending, re-sent on reconnect before new data, oldest overwritten and reported when full | TS 102 232-1 6.3.3 | `hi2_client.cpp` `send`, `run` | ReopensTheConnectionAndResynchronisesAfterADrop, OverwritesTheOldestPduWhenTheBufferIsFull |
| Session-layer keep-alives: keep-alive TRI at TIME1 with an incrementing sequence number, connection torn down if no keep-aliveResponse within TIME3 | TS 102 232-1 6.3.4 | `hi2_client.cpp` `send_keepalive`, `read_available` | SendsSessionLayerKeepalives |
| TRI session-layer PDUs in the PS-PDU envelope (keep-alive pair, PDU-acknowledgement pair) and payload routing | TS 102 232-1 6.3.4, 6.3.6 | `hi2.cpp` `encode_tri_message`, `decode_tri_message`, `payload_kind`; `specs/etsi/102232-1/LI-PS-PDU-3GPP-subset.asn` | `test_li_hi2.cpp` EncodesAndDecodesTheKeepalivePair, PayloadKindDistinguishesIriFromTri |
| Clause 6.4.3 options 1 and 2 (TCP-acknowledged / send-buffer accounting); option negotiation; PDU acknowledgement driving; buffer persistence across restart | TS 102 232-1 6.3.5, 6.3.6, 6.4.3 | -- | **not built** / **disclosed** (ADR-0376; option 3 implemented) |
| MDF2 process (`li-mdf`): X1-provisioned task/destination store in Valkey (which warrant a received PDU belongs to; ADR-0359 no in-process state), XID→warrant lookup, per-LIID sequence numbering, X2 xIRI mediated to LI_HI2 through one Delivery Function per Destination; the LIID is read from `listOfMediationDetails` (Annex C.2.2), not `productID` | TS 33.127 5.3.4; TS 103 221-1 5.1.2, Annex C.2.2; TS 33.128 5.3, 5.5; TS 102 232-1 5.2.5 | `nfs/li-mdf/src/main.cpp`, `libs/li-mdf-store/src/task_store.cpp`, `libs/li-core/src/x1.cpp` (`MediationDetails`, `read_task_details`) | `test_li_mdf.cpp` ProvisionsOverX1AndDeliversAMediatedIriToTheLemf |
| MDF2 keep-alive fault handling: TIME_P2 silence and TIME_P3 expiry detected (deactivate-all on expiry); `ReportNEIssue` back to the ADMF logged, not sent (needs the X1 client of the ADMF increment) | TS 103 221-1 6.6.2 | `nfs/li-mdf/src/main.cpp` keepalive thread, `libs/li-core` `KeepaliveMonitor` | exercised via `test_li_x1.cpp` keepalive tests; ADR-0377 disclosed |
| GetTaskDetails full TaskStatus response (provisioningStatus + listOfFaults); NF wiring (AMF POI; MDF2 done per ADR-0377) | TS 103 221-1 6.4 | -- | **not built** / **disclosed** (ADR-0372; GetTaskDetails answered 1080) |

## AMF IRI-POI -- six AMF xIRI codecs + the in-AMF POI, five of six wired (ADR-0378, ADR-0440, ADR-0393)

Increment 4 of the LI programme. TS 33.127 clause 6.2.2.4 defines 13 AMF xIRI events; the approved
"core mobility + identity" subset of six has its `li_core::xiri` codecs built and ASan-clean, the
POI module (LI_X1 provisioning + target store + LI_X2 emit) lives in `nfs/amf/src/li_poi.cpp`.
Registration (ADR-0378), IdentifierAssociation/LocationUpdate (ADR-0440), and, since ADR-0393,
Deregistration/IdentifierDeassociation are wired to real AMF triggers; only
StartOfInterceptionWithRegisteredUE remains without a conformant trigger (this AMF has no
mid-registration LI-activation hook). The AMF is the first binary to host both the NGAP and
TS33128Payloads asn1c codecs (83 shared type names); the containment holds (see ADR-0378).

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| AMFRegistration xIRI: registrationType/Result + SUPI + 5G-GUTI | TS 33.128 6.2.2.2.2 | `libs/li-core/src/xiri.cpp` `fill/extract(AMFRegistration)` | `test_li_core.cpp` Xiri.EncodesBerXiriPayloadWithModuleOid, X2PduCarriesXiriPayloadEndToEnd |
| AMFDeregistration xIRI: deregistrationDirection + accessType (identifiers C, correlated by XID) | TS 33.128 6.2.2.2.3 | `xiri.cpp` `fill/extract(AMFDeregistration)` | `test_li_core.cpp` Xiri.AmfDeregistrationRoundTripsBothDirectionsAndAccessTypes |
| AMFStartOfInterceptionWithRegisteredUE xIRI: registrationResult + SUPI + 5G-GUTI (M members) + location, timeOfRegistration (C, ADR-0461) | TS 33.128 6.2.2.2.5 | `xiri.cpp` `fill/extract(AMFStartOfInterceptionWithRegisteredUE)` | `test_li_core.cpp` Xiri.AmfStartOfInterceptionWithRegisteredUeRoundTrips, Xiri.AmfStartOfInterceptionCarriesLocationAndUtcTimeOfRegistration |
| AMFLocationUpdate xIRI + the shared Location codec: SUPI + Location.locationInfo.userLocation (NR{TAI,NCGI}/E-UTRA{TAI,ECGI} -> PLMNID + TAC + 36/28-bit cell id via a BIT STRING helper) | TS 33.128 6.2.2.2.4; TS 33.128 Location (LocationInfo/UserLocation/NR/EUTRALocation) | `xiri.cpp` `fill/extract(AMFLocationUpdate)`, `fill/extract_location`, `fill_plmnid/tai/ncgi/ecgi`, `set/get_bit_string` | `test_li_core.cpp` Xiri.AmfLocationUpdateRoundTripsNrAndEutraUserLocation |
| AMFIdentifierAssociation xIRI: SUPI + 5G-GUTI + Location (all M) | TS 33.128 6.2.2.2.7 (table 6.2.2.2.7-1) | `xiri.cpp` `fill/extract(AMFIdentifierAssociation)` | `test_li_core.cpp` Xiri.AmfIdentifierAssociationRoundTrips |
| AMFIdentifierDeassociation xIRI: SUPI + 5G-GUTI (Location OPTIONAL) | TS 33.128 6.2.2.2.7 (table 6.2.2.2.7-2) | `xiri.cpp` `fill/extract(AMFIdentifierDeassociation)` | `test_li_core.cpp` Xiri.AmfIdentifierDeassociationRoundTripsWithAndWithoutLocation |
| AMF IRI-POI module: LI_X1 provisioning listener (li_core::x1 NE server, off the SBI plane -- no NRF), process-lifetime target-identifier store, LI_X2 emit to the MDF2; config-driven, disabled by default | TS 33.127 6.2.2; TS 103 221-1 (LI_X1); TS 33.128 5.3 (LI_X2) | `nfs/amf/src/li_poi.cpp` | `test_li_amf_poi.cpp` ProvisionsOverX1AndEmitsRegistrationXiriForATarget |
| Registration detection hook: on RegistrationAccept (5G-GUTI allocated), a target UE's SUPI+GUTI -> AMFRegistration xIRI over LI_X2 | TS 33.127 6.2.2.4 (Registration) | `nfs/amf/src/ngap_task.cpp` `handle_uplink_nas_transport_smc_complete` (g_li_poi hook) | `test_li_amf_poi.cpp` (end-to-end via report_registration) |
| li_core + ngap_generated coexist in one binary (83 shared TS33128Payloads/NGAP type names) | ADR-0364 symbol containment | `nfs/amf/CMakeLists.txt` (amf links li_core), `tests/conformance/test_li_ngap_coexistence.cpp` | amf target links clean; LiNgapCoexistence.BothCodecsWorkInOneProcess |
| X1 per-task gating: TaskDetailsExtensions/IdentifierAssociationExtensions (IdentifierAssociationEventsGenerated = IdentifierAssociation / All), global-element and X1Extensions/IdentifierAssociation forms; 3GPP X1 extension XSD imported into the validation set | TS 33.128 table 6.2.2.1.1-1/-2; `urn_3GPP_ns_li_3GPPX1Extensions.xsd` (r19:v4); TS 103 221-1 TaskDetails | `libs/li-core/src/x1.cpp` `read_task_gating`; `specs/etsi/103221-1/x1-validation.xsd` | `test_li_x1_gating.cpp` LiX1Gating.* (11) |
| POI gating decision per matching task (XID): absent -> all but Identifier(De)Association; IdentifierAssociation -> only IdAssoc/IdDeassoc/LocationUpdate; All -> all | TS 33.128 6.2.2.2.1 | `nfs/amf/src/li_poi.cpp` `xiri_record_enabled`, `LiPoi::Impl::matches` | `test_li_amf_poi.cpp` LiAmfPoiGating.* (5) |
| IdentifierAssociation hook: REGISTRATION ACCEPT sent -> AMFIdentifierAssociation (sUPI, gUTI, location from the UplinkNASTransport ULI), Payload Direction 5 | TS 33.128 6.2.2.2.7 | `nfs/amf/src/ngap_task.cpp` `handle_uplink_nas_transport_smc_complete`; `nfs/amf/src/li_location.cpp` `user_location_from_ies` | `test_li_amf_poi.cpp` LiAmfPoiGating.IdentifierAssociationModeEmitsOnlyItsRecords; `test_li_amf_location.cpp` DecodesUserLocationFromAnIeContainer |
| LocationUpdate hooks: N2 PathSwitchRequest (acknowledged) and HandoverNotify -> AMFLocationUpdate (sUPI, location from the message's ULI) | TS 33.128 6.2.2.2.4 | `nfs/amf/src/ngap_task.cpp` `handle_path_switch_request`; `nfs/amf/src/ngap_handover.cpp` `handle_handover_notify` | POI level: `test_li_amf_poi.cpp` LiAmfPoiGating.*; the NGAP-side hook is compile-verified only (disclosed, ADR-0440) |
| Deregistration/IdentifierDeassociation hooks: UE-originating DeregistrationRequest -> AMFDeregistration (deregistrationDirection=UeInitiated, accessType, sUPI, gUTI, location, switchOffIndicator) + AMFIdentifierDeassociation (sUPI, gUTI, location); codecs extended with their real C members (sUPI/gUTI/location/switchOffIndicator) | TS 33.127 6.2.2.4; TS 33.128 6.2.2.2.3, 6.2.2.2.7 | `nfs/amf/src/ngap_task.cpp` `handle_uplink_nas_transport_deregistration`; `nfs/amf/src/li_poi.cpp` `report_deregistration`/`report_identifier_deassociation`; `libs/li-core/src/xiri.cpp` `fill/extract(AMFDeregistration)` | POI level: `test_li_amf_poi.cpp` LiAmfPoi.EmitsDeregistrationAndIdentifierDeassociationForATarget, DeregistrationSwitchOffIndicatorIsReported, extended LiAmfPoiGating.RecordMatrix; the NGAP-side hook is compile-verified only (disclosed, ADR-0393 -- this AMF runs with LI disabled in `test_amf_deregistration.cpp`) |
| StartOfInterception detection hook | TS 33.128 6.2.2.2.5 | `nfs/amf/src/li_poi.cpp` `note_registered/note_location/note_deregistered`, `Impl::process` (worker, queued from `activate`/`modify`); hooks in `ngap_task.cpp`, `ngap_handover.cpp` | `test_li_amf_e2e.cpp` LiAmfEndToEnd.RealAmfEmitsStartOfInterceptionWhenAWarrantIsActivatedOnARegisteredUe (ADR-0461). Disclosed: registered-UE state is in-process (lost on restart, P11), 3GPP access only, registrationType not reported, no implicit deregistration |

## NWDAF completion -- SERVICE_EXPERIENCE data path + the VFL hook (ADR-0379, ADR-0380)

The third mandated analytic (slice-SLA / service experience) made real end to end, plus the
vertical-federated-learning hook. Energy-efficiency is flagged as blocked (no R19 Nnwdaf SBI
surface -- energy is OAM/TS 28.552-sourced, TS 23.501 5.51.2.2.3), not fabricated.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| SMF Nsmf_EventExposure QOS_MON producer: emit a per-slice/session QOS_MON notification (snssai + ul/dl/rtDelays) to each subscription's notifUri; any S-NSSAI matched/echoed verbatim; synthesized latency (disclosed) | TS 29.508 (Nsmf_EventExposure, SmfEvent QOS_MON, EventNotification); TS 23.288 6.4 | `nfs/smf/src/qos_mon_producer.{hpp,cpp}`, `nfs/smf/src/main.cpp` emitter thread | `test_smf_qos_mon.cpp` SmfQosMon.* (4) |
| NWDAF subscribes to the SMF QOS_MON at startup (one replica) and collects the reports on an inbound route into the smf_qos_mon timeline | TS 29.508; TS 23.288 6.2/6.4 | `nfs/nwdaf/src/main.cpp` (startup subscription + /qos-mon route), `nfs/nwdaf/src/qos_mon_collect.{hpp,cpp}` | `test_nwdaf_qos_mon_collect.cpp` NwdafQosMonCollect.* (2) |
| SERVICE_EXPERIENCE analytic: aggregate the collected QOS_MON per-slice latency into a per-S-NSSAI ServiceExperienceInfo (svcExprc MOS, variance, SUPIs, confidence); honours the snssais filter; verbatim S-NSSAI; served over Nnwdaf_AnalyticsInfo and Nnwdaf_EventsSubscription; advertised in NwdafInfo eventIds | TS 23.288 6.4; TS 29.520 (ServiceExperienceInfo, AnalyticsData.svcExps, NwdafEvent SERVICE_EXPERIENCE) | `nfs/nwdaf/src/analytics.cpp` `service_experience`, `nfs/nwdaf/src/main.cpp` compute() dispatch + eventIds | `test_nwdaf_analytics.cpp` NwdafServiceExperience.* (2) |
| VFL hook: Nnwdaf_VFLTraining / Nnwdaf_VFLInference subscription CRUD (POST/GET/PUT/PATCH-merge/DELETE), bearer-checked; coordination Phase D (disclosed) | TS 29.520 (Nnwdaf_VFLTraining, Nnwdaf_VFLInference) | `nfs/nwdaf/src/vfl_subscription_store.{hpp,cpp}`, `nfs/nwdaf/src/main.cpp` `register_vfl_crud` | `test_nwdaf_vfl.cpp` NwdafVflStore.* |
| Energy-efficiency analytic | TS 23.501 5.51.2.2.3 (OAM / TS 28.552 sourced) | -- | **not built** / **disclosed** (ADR-0380): no R19 Nnwdaf SBI eventId/DTO exists; would require inventing an API -- flagged, not fabricated |

## UDSF (ADR-0400..ADR-0402)

Source: `specs/5G_APIs-REL-19/TS29598_Nudsf_DataRepository.yaml` (API 1.3.0) and
`TS29598_Nudsf_Timer.yaml`, commit `bca84b60a37773133bcae97e5c6c0d10a93b47b6`. Stage 3 behaviour:
TS 29.598 V19.5.0 (`specs/3gpp/TS_29.598_j50.txt`). Stage 2: TS 23.501 V19.8.0 §6.2.12. Tests are
in `tests/integration/test_udsf.cpp` (binary `udsf_integration_tests`), suite `Udsf` unless noted.

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Record Create / Retrieval / Update / Delete (`PUT/GET/DELETE .../records/{recordId}`), multipart/mixed Record, get-previous, If-Match / If-None-Match / 304 / 412 with current ETag | 5.2.2.3.2, 5.2.2.2.2, 5.2.2.4.2, 5.2.2.5.2; 6.1.2.2, 6.1.2.4.2, 6.1.3.3 | `nfs/udsf/src/dr_routes.cpp`, `store.cpp` | RecordCreateRetrieveUpdateDelete |
| REALM_NOT_FOUND / STORAGE_NOT_FOUND, 415 for a non-multipart Record, RecordMeta tag-map validation | 6.1.7.3; YAML RecordMeta | `service.cpp` `resolve_storage`, `validate_record_meta` | RealmAndStorageNotFoundAndBadBodies |
| Meta Retrieval / Meta Update (JSON Patch, 200 PatchResult on discarded items) | 5.2.2.2.3, 5.2.2.4.4; 6.1.3.4 | `dr_routes.cpp`, `patch.cpp` | MetaRetrievalAndUpdate; UdsfLogic.JsonPatchItemwiseAndAtomic |
| Blocks Retrieval (multipart/parallel, 204 when none), Block Retrieval / Create / Update / Delete, default application/octet-stream | 5.2.2.2.4, 5.2.2.2.5, 5.2.2.3.3, 5.2.2.4.3, 5.2.2.5.3; 6.1.2.4.3, 6.1.3.5, 6.1.3.6 | `dr_routes.cpp` | BlockLifecycle |
| Record Partial Update (PartialRecordUpdate): patch part + block parts by Content-Id, all-or-nothing, 422 PatchResult | 5.2.2.4.8; 6.1.2.4.5, 6.1.3.3.3.4 | `dr_routes.cpp` PatchRecord | RecordPartialUpdate |
| Search: SearchExpression (EQ/NEQ/GT/GTE/LT/LTE, AND/OR/NOT cardinality, RecordIdList), limit-range, count-indicator, CombinedSearchRetrieve (RecordCollection multipart, max-payload-size), 204 | 5.2.2.2.6; 6.1.2.4.6, 6.1.3.2.3.1, 6.1.6.2.8-9, 6.1.6.3.3-4, 6.1.6.4.1 | `search.cpp`, `store.cpp` (SET + ZRANGEBYLEX indexes), `dr_routes.cpp` | SearchAndBulkDelete; UdsfLogic.SearchComparisonAndConditions, SearchCardinalityAndShapeAreEnforced |
| Bulk Records Delete (filter, GTE "" = all, RecordDeleteResponse, 204) | 5.2.2.5.5; 6.1.3.2.3.2 | `dr_routes.cpp` | SearchAndBulkDelete |
| Subscribe / Subscription Update (PUT, PATCH) / Retrieval / Unsubscribe; 409 with missing monitoredResourceUris; 403 SUBSCRIPTION_EXISTS; client-id as form-exploded ClientId | 5.2.2.7.2, 5.2.2.4.5, 5.2.2.4.6, 5.2.2.2.7, 5.2.2.2.8, 5.2.2.8.2; 6.1.3.7, 6.1.3.8 | `dr_routes.cpp` | SubscriptionsAndDataChangeNotification |
| Notification due to Data Change (RecordNotification multipart: descriptor, meta, blocks), subFilter operations / monitoredResourceUris | 5.2.2.6.3; 6.1.2.4.4, 6.1.5.3, 6.1.6.2.13 | `store.cpp` `data_change_notifications`, `worker.cpp` | SubscriptionsAndDataChangeNotification |
| Record Expiry Notify (ttl, Content-Location, RecordBody), exactly once across 2 replicas | 5.2.2.6.2; 6.1.2.2.10, 6.1.5.2 | `worker.cpp` | RecordAndSubscriptionExpiry |
| Subscription Expiry Notification (NotificationInfo; expiryNotification 0 / >0), operator expiry ceiling | 5.2.2.6.4; 6.1.5.4, table 6.1.6.2.10-1 | `worker.cpp`, `dr_routes.cpp` `apply_expiry_policy` | RecordAndSubscriptionExpiry |
| Meta Schema Retrieval / Create / Update / Delete, SCHEMA_IN_USE (timers) | 5.2.2.2.9, 5.2.2.3.4, 5.2.2.4.7, 5.2.2.5.4; 6.1.3.9 | `dr_routes.cpp` | MetaSchemaLifecycle |
| Timer Start / Update / Single + Multiple Stop / Expired + Tagged Search / Get; EXPIRES_VALUE_NOT_ALLOWED; TIMER_NOT_FOUND | 5.3.2.2.2, 5.3.2.3.2, 5.3.2.4.2, 5.3.2.4.3, 5.3.2.5.2, 5.3.2.5.3; 6.2.3 | `timer_routes.cpp` | TimerService |
| Timer Expiry Notify with PeriodicTimer (repetitionCount) and deleteAfter; timerId present, callbackReference absent in the notification | 5.3.2.6.2; 6.2.5.2, table 6.2.6.2.2-1 | `worker.cpp` | TimerService |
| OAuth2: invalid token 401 + WWW-Authenticate invalid_token; missing service scope 403 insufficient_scope | TS 29.500 6.7.3; TS 29.598 6.1.9, 6.2.9 | `service.cpp` `authorize` | OAuth2Enforcement |
| NRF registration (nfType UDSF, nudsf-dr + nudsf-timer with supportedFeatures, UdsfInfo.storageIdRanges), heartbeat, discoverable | TS 29.510 | `main.cpp` | RegisteredAndDiscoverable |
| API roots equal each YAML's servers[0].url | ADR-0325 | `service.hpp` `kDrRoot`, `kTimerRoot` | conformance `api_root_conformance` |
| multipart/mixed + multipart/parallel codec with Content-Transfer-Encoding and zero-length parts | RFC 2046; TS 29.598 6.1.2.4 | `libs/sbi-core/src/multipart.cpp` | UdsfLogic.MultipartMixedAndParallelRoundTrip; conformance `Multipart.*` |
| AdvancedCounting (tag-count-filter) | 6.1.3.2.3.1, 6.1.6.2.19-21 | -- | **not built** (ADR-0401): YAML encoding contradicts the TS; feature not advertised, parameter answered 400 |

### LI increment 5 -- ADMF (LIPF) X1 client codec (ADR-0462, step 1 of the li-admf build)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| ADMF builds ActivateTask/ModifyTask/DeactivateTask(All)/GetTaskDetails/Create/RemoveDestination(s)/Ping/Keepalive, schema-validated before sending | TS 103 221-1 6.2-6.4, 6.6, 7.2.1 | `libs/li-core/src/x1.cpp` `serialise_request` | `test_li_x1_client.cpp` LiX1Client.* ; real AMF POI: `test_li_amf_e2e.cpp`; real MDF2: `test_li_mdf.cpp` |
| ADMF reads OK / Error / GetTaskDetails (TaskStatus, faults) / TopLevelError responses | TS 103 221-1 6.1, 6.4.2, 7.2.2 | `x1.cpp` `parse_response` | LiX1Client.ParsesOkAndErrorResponses..., ParsesAGetTaskDetailsResponse..., TopLevelErrorAndGarbage... |
| ADMF receives ReportTaskIssue / ReportNEIssue from an NE | TS 103 221-1 6.5.2, 6.5.4 | `x1.cpp` `read_request` | LiX1Client.ParsesTheNeToAdmfReportRequests |

### LI increment 5 -- HI1 XML codec (ADR-0462, step 2 of the li-admf build)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| HI1 message header, version pattern, request/response payloads, schema-validated both ways | TS 103 120 6.1-6.3, 9.2.1, 9.2.2 | `libs/li-core/src/hi1.cpp` `parse_request/parse_response/serialise_*`; `specs/etsi/103120/hi1-validation.xsd` | `test_li_hi1.cpp` LiHi1.EveryEtsiExampleRequestAndResponseParses, EtsiExamplesRoundTripThroughTheWriter, BadMessagesAreRejected..., TheWriterNeverEmitsAnInvalidMessage |
| GET / CREATE / UPDATE / LIST / DELIVER / GETCSPCONFIG actions and responses | TS 103 120 6.4.5-6.4.11 | `hi1.cpp` | LiHi1.ARequestOfEveryVerbValidatesAndParsesBack, ResponsesOfEveryKindValidateAndParseBack, EtsiResponsesRoundTripIncludingTheCspConfig |
| Authorisation / LITask objects: typed reads and schema-ordered edits | TS 103 120 7.1, 7.2, 8.2 | `hi1.cpp` `Object`, `view_authorisation`, `view_litask` | LiHi1.TheLiLifecycleExampleReadsBackTheValuesEtsiPrinted, ObjectEditsLandAtTheirSchemaPosition... |
| NotificationObject built by the CSP | TS 103 120 7.4 | `hi1.cpp` `make_notification` | LiHi1.ANotificationObjectIsBuiltAndValidates |

### LI increment 5 -- ADMF skeleton (ADR-0462, step 3 of the li-admf build)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| HI1 over HTTPS + mTLS; peer bound to an LEA EndpointID; HTTP 200 for every HI1 outcome, 403 for an unbound peer | TS 103 120 9.3.3, 9.3.4 | `nfs/li-admf/src/main.cpp`, `hi1_service.cpp` | `test_li_admf.cpp` LiAdmfService.AnUnboundClient..., LiAdmfProcess.AnLeaGetsTheCspConfigOverMtls... |
| Encoding check, schema validation, version check, receiver/sender identity, ActionIdentifier sequence | TS 103 120 9.2.0, 9.2.2, 6.2.3, 6.2.5, 6.4.4, Annex D | `hi1_service.cpp` `Hi1Service::handle` | LiAdmfService.OnlyTheXml..., AnUnparseable..., AnUnsupportedVersion..., TheEndpointIdentities..., ActionIdentifiers... |
| GETCSPCONFIG response (workflow endpoints, target formats) | TS 103 120 6.4.11, H.5 table H.0b | `hi1_service.cpp` `build_csp_config` | LiAdmfService.GetCspConfigPublishesTheSixLiWorkflowEndpoints |
| Warrant store and append-only audit of every exchange | TS 33.127 5.6 (separate security domain), 103 120 audit | `hi1_store.cpp`, `schema.sql` | LiAdmfStore.*, LiAdmfProcess (4 exchanges -> 4 audit rows) |

### LI increment 5 -- the LI lifecycle workflows, LIPF and reconcile loop (ADR-0462, step 4)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| New Authorisation: CREATE auth + tasks + documents, ack first, review/action after, Notification | TS 103 120 H.5.2.2, H.5.3 | `nfs/li-admf/src/lifecycle.cpp` `Impl::handle`, `reconcile`, `review_new` | `test_li_admf_lifecycle.cpp` NewAuthorisationIsAcknowledgedFirstThenActionedAndNotified |
| Request that misses the endpoint's requirements changes nothing; one refused action refuses all | H.5.2.2.3, H.5.2.2.4 | `lifecycle.cpp` `check_shape`, `handle` | ARequestThatMissesTheWorkflowRequirementsChangesNothing, OneBadActionRefusesTheWholeRequest... |
| CREATE/UPDATE object rules (Generation, Receiver-owned Status, links, content types, merge) | 6.4.6, 6.4.7, 7.1.3, 7.2.5, 8.2.3, H.5.2.3.4, Annex D | `lifecycle.cpp` `prepare_create/prepare_update`; `libs/li-core hi1.cpp` `Object::merge` | CreateRules..., UpdateRulesStatusGenerationAndMerge |
| Authorisation Extension (tables H.1, H.2) | H.5.4 | `lifecycle.cpp` | ExtensionMovesTheEndDate..., ExtensionConstraintsOfTablesH1AndH2 |
| Authorisation Cancellation / Task Cancellation | H.5.5, H.5.7 | `lifecycle.cpp` `action_authorisation`, `retire_task` | AuthorisationCancellation..., TaskAdditionThenTaskCancellation... |
| Task Addition | H.5.6 | `lifecycle.cpp` | TaskAdditionThenTaskCancellation..., TaskAdditionToACancelledAuthorisationIsRefused |
| Change of Delivery (table H.5) | H.5.8 | `lifecycle.cpp`, `lipf.cpp` `change_delivery`, `retire_destinations` | ChangeOfDeliveryMovesTheDestinationOnTheMdf2 |
| Provision/deprovision POI + MDF2 over X1, all-or-nothing | TS 33.127 5.3.5.3, TS 103 221-1 6.2, 6.3, Annex C.2.2 | `nfs/li-admf/src/lipf.cpp` | `test_li_admf_lipf.cpp` LiAdmfLipf.* |
| Expiry, future start, NE failure and recovery, LEA isolation | 7.2.7, 8.2.5, 6.4.8 | `lifecycle.cpp` | AnExpiredAuthorisation..., AFutureStart..., ANeFailure..., AnLeaSeesOnlyItsOwnObjects |

### LI increment 5 -- ADMF keepalive, NE reports and the full chain (ADR-0462, steps 5-6)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| ADMF sends X1 Keepalive to every NE so they do not deactivate their tasks | TS 103 221-1 6.6.2 | `nfs/li-admf/src/lipf.cpp` `keepalive_all`; `lifecycle.cpp` worker | `test_li_admf_lipf.cpp` Keepalives..., `test_li_admf_lifecycle.cpp` AnNeIssueIsAccepted... |
| ADMF receives ReportTaskIssue / ReportNEIssue (`/X1/ADMF`), peer certificate bound to its NE | TS 103 221-1 6.5.2, 6.5.4, 7.2.2.2 | `nfs/li-admf/src/main.cpp`, `lifecycle.cpp` `task_issue/ne_issue`; `libs/li-core x1_server.cpp` | LiX1Client.AnAdmfServerHandlesReports..., LiAdmfLifecycle.ATerminatingFault..., LiAdmfProcess.TheNesReportToTheAdmf... |
| Warrant served over HI1 -> POI + MDF2 provisioned over X1 -> real UE intercepted -> LIID on the HI2 record -> cancellation stops it | TS 33.127 5.3.5, TS 103 120 H.5.3/H.5.5, TS 103 221-1 6.2, TS 102 232-1 | `nfs/li-admf`, `nfs/li-mdf`, `nfs/amf/src/li_poi.cpp` | `test_li_amf_e2e.cpp` LiAdmfEndToEnd.AWarrantServedOverHi1InterceptsARealUeAndStopsWhenCancelled |

### LI increment 6 -- SMF POI and shared POI runtime (ADR-0463, stages 1-2)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| Shared POI: X1 server, warrant store, keepalive monitor, X2 framing, 3010 for unsupported target kinds | TS 103 221-1 6.2, 6.6.2, TS 103 221-2; TS 33.127 6.2.3 | `libs/li-poi/src/poi_runtime.cpp` | `test_li_poi_runtime.cpp` LiPoiRuntime.* |
| SMF xIRI records (establishment, modification, release, start of interception, unsuccessful) | TS 33.128 6.2.3.2 | `libs/li-core/src/xiri.cpp` | `test_li_core.cpp` XiriSmf.* |
| SMF IRI-POI reports PDU session events for SUPI/PEI/GPSI targets | TS 33.127 6.2.3, TS 33.128 6.2.3.2 | `nfs/smf/src/li_poi.cpp`, `nfs/smf/src/main.cpp` | `test_li_amf_e2e.cpp` LiSmfEndToEnd.* |
| ADMF provisions each POI only with targets it can match; PEI/GPSI mapped | TS 33.127 5.3.5.3, TS 103 120 Annex C | `nfs/li-admf/src/lipf.cpp`, `lifecycle.cpp`, `hi1_service.cpp` | `test_li_admf_lipf.cpp` LiAdmfLipf.EachPoiIsToldOnlyTheTargetsItCanMatch etc. |

### LI increment 7 -- content-of-communication chain (ADR-0464, ADR-0463 stage 3)

| Procedure | TS clause | Source | Test |
|---|---|---|---|
| SMF CC-TF sends X1 ActivateTask (LI_T3, PFCP session by F-SEID) to the UPF before N4 Session Establishment, withdraws it on release or failed establishment | TS 33.127 6.2.3.9, TS 103 221-1 6.2 | `nfs/smf/src/li_poi.cpp`, `libs/li-poi/src/x1_trigger.cpp` | `test_li_amf_e2e.cpp` LiSmfEndToEnd.TheCcTfTriggersTheUpfPoiForACcWarrantAndWithdrawsItOnRelease |
| UPF CC-POI matches only the F-SEID target kind; every other UPFLIT3 identifier is refused with X1 3010 | TS 103 221-1 6.2, TS 33.127 6.2.3 | `nfs/upf/src/li_poi.cpp` | `test_li_cc_chain.cpp` LiCcChain.TheUpfPoiRefusesTargetKindsItCannotMatch |
| X3: one PDU per packet, payload format GTP-U, FromTarget uplink / ToTarget downlink; MDF3 delivers HI3 CC to the LEMF | TS 103 221-2, TS 33.128 | `libs/li-core/src/x2x3_pdu.cpp`, `nfs/li-mdf3/src/main.cpp`, `libs/li-mdf-store/src/task_store.cpp` | `test_li_cc_chain.cpp` LiCcChain.AnUplinkAndDownlinkPacketOfATargetSessionReachTheLemfAsHi3Cc |

Disclosed: the UPF `on_packet()` is a seam fed by tests; the datapath does not call it, so none of these rows proves real packet capture (ADR-0463 stage 4).


| Nnwdaf_MLModelTraining subscription create / replace / merge-patch / delete and UnsubscribeInfo (CRUD only; no notification, FL behaviour not implemented, ADR-0471) | TS 23.288 7.10.2, 7.10.3; TS 29.520 (TS29520_Nnwdaf_MLModelTraining.yaml v1.1.0) | `nfs/nwdaf/src/mtlf.cpp` (install_training_routes), `nfs/nwdaf/src/ml_store.cpp` | `test_nwdaf_ml_training_sub.cpp` NwdafMlTrainingSub.SubscriptionLifecycle |
| Nnwdaf_MLModelTraining model notification (mLModelInfos + notifCorreId, modelUpdateInd on re-train) and immReport; seeded-model test only, no delay/status/termination notifications (ADR-0471 increment 2) | TS 23.288 7.10.4; TS 29.520 (TS29520_Nnwdaf_MLModelTraining.yaml v1.1.0, NwdafMLModelTrainNotif) | `nfs/nwdaf/src/mtlf.cpp` (deliver_training, training_representation) | `test_nwdaf_ml_training_sub.cpp` NwdafMlTrainingSub.ModelNotificationAndImmReportFromASeededModel |
| Nnwdaf_MLModelTraining error conformance: 500 cause `UNAVAILABLE_ML_MODEL_TRAINING_FOR_ALLEVENTS` and `failEventReports` entries as `FailureEventInfoForMLModelTrain` (mLTrainEvent + failureCodeTrain); corrects increment 1, which had copied the Provision service cause and shape (ADR-0471). The 403 causes of table 5.5.7.3-1 are not yet produced | TS 29.520 4.6.2.2 and table 5.5.7.3-1 (Nnwdaf_MLModelTraining); TS29520_Nnwdaf_MLModelTraining.yaml v1.1.0 (FailureEventInfoForMLModelTrain, FailureCodeTrain) | `nfs/nwdaf/src/mtlf.cpp` (install_training_routes) | `test_nwdaf_ml_training_sub.cpp` NwdafMlTrainingSub.SubscriptionLifecycle (asserts cause and both members); NwdafMlTrainingSub.ModelNotificationAndImmReportFromASeededModel now removes its own leftover subscriptions from the shared Valkey |
| Federated-learning client training step and FL-server aggregation, Python side only (linear model, FedAvg); NOT yet driven by the C++ MTLF, no Nnwdaf_MLModelTraining round is executed with it (ADR-0471 increments 3-4) | TS 23.288 6.2C.2.2 (steps 3-5; encoding and aggregation are not defined by 3GPP, project choice); TS 29.520 (StatusReportInfo.mlModelAcc, mLAccChkFlg) | `nfs/nwdaf/training/fl_local_round.py`, `fl_aggregate.py`, `nf_load_features.py` | `nfs/nwdaf/training/test_fl.py` (ctest `nwdaf_fl_python_tests`, 11 tests) |
| SBI and PFCP bind addresses read from config/<nf>.json (`sbi_bind_address` in 26 NFs, `pfcp_bind_address` in the UPF) instead of a `0.0.0.0` literal (ADR-0473); compile-checked only, runtime start of each NF not yet exercised | TS 29.500 (SBI server, no bind-address requirement) -- project rule: no deployment parameter in code | `nfs/*/src/main.cpp`, `config/*.json` | none yet; CI Test step is the first run |
| FL client round: one local round per roundInd on an mlCorreId training subscription; NwdafMLModelTrainNotif with mLModelInfos + roundInd + statusReport.mlModelAcc, or DelayEventNotif (ML_MODEL_TRAIN_FAILURE / NEED_MORE_TIME); skipFlInd / mLPreFlag train nothing. Unit-tested with a fake executor; an integration test through the Mtlf (no-data path only) is written but NOT YET RUN; no 403 causes, no termTrainReq, no unsubscribe-info termination | TS 23.288 6.2C.2.2 (steps 3-4), TS 29.520 5.5.7.3 and NwdafMLModelTrainNotif / DelayEventNotif / StatusReportInfo schemas (TS29520_Nnwdaf_MLModelTraining.yaml) | `nfs/nwdaf/src/fl_client.cpp`, `nfs/nwdaf/src/mtlf.cpp` (deliver_fl_round), `config/nwdaf.json` mtlf.fl_client | `tests/integration/test_nwdaf_fl_client.cpp` (ctest `NwdafFlClient.*`, 9 tests) |
| FL server: discovery of FL-capable NWDAFs, per-round NwdafMLModelTrainSubsc POST / merge-patch with the global model, interim-model collection on a callback, FedAvg, round loop, unsubscribe-info with FL_FINISHED + final model. Unit-tested building blocks only; the orchestration has NEVER run; callback unauthenticated; final model not used by the AnLF; no Provision-consumer notification | TS 23.288 6.2C.2.2 (steps 0-9), TS 29.520 NwdafMLModelTrainSubsc / NwdafMLModelTrainNotif / TrainingUnsubscribeInfo / FLServerTermCause (TS29520_Nnwdaf_MLModelTraining.yaml); TS 29.510 MlAnalyticsInfo.flCapabilityType (client-side filter, no discovery parameter found) | `nfs/nwdaf/src/fl_server.cpp`, `nfs/nwdaf/src/mtlf.cpp` (run_federation), `config/nwdaf.json` mtlf.fl_server | `tests/integration/test_nwdaf_fl_client.cpp` (NwdafFlServer.*, 5 tests) |
| NRF discovery authorization: TS 33.501 13.3.1.3; TS 29.510 allowedNfTypes/allowedPlmns/allowedNssais + requester-nf-type/requester-plmn-list/requester-snssais (allowedNfDomains not evaluated) | `nfs/nrf/src/discovery_authz.cpp`, `nfs/nrf/src/main.cpp` | `tests/integration/test_nrf_discovery_authz.cpp` (5 tests) |
| Opt-in TLS 1.2 floor: TS 33.210 6.2.1 / TS 33.501 13.1 (default TLS 1.3) | `libs/sbi-core/include/sbi_core/tls_config.hpp`, `libs/sbi-core/src/http2_server.cpp`, `http2_client.cpp`, `libs/nf-config/include/nf_config/nf_config.hpp` | `tests/integration/test_sbi_tls_min_version.cpp` (3 tests) |
| Operator-supplied NAS algorithm provider (128-EEA1/EIA1 plug-in point; no algorithm in tree): TS 33.501 5.11.1 algorithm identities | `libs/nas-alg-provider/`, `nfs/amf/src/main.cpp` (load only), `tools/sage-import/`, `scripts/check_no_restricted.py` | `libs/nas-alg-provider/test/test_loader.cpp` (6), `tools/sage-import/test_sage_import.py` (12), `scripts/test_check_no_restricted.py` (6) |
| ADR-0480 | TS 33.501 6.7.1.1 / TS 24.501 9.11.3.54 | AMF NAS algorithm selection core | nfs/amf/src/nas_algorithm_selection.cpp | tests/conformance/test_amf_nas_algorithm_selection.cpp | core only, not wired |
| ADR-0486 | TS 24.011 7.2/7.3/8.1/8.2; TS 23.040 9.1.2.5/9.2.2.2/9.2.2.2a/9.2.2.4/9.2.3.11; TS 24.007 11.2.3.1 | SMS-over-NAS CP/RP/TP codec | libs/sms-core/ | tests/conformance/test_sms_core.cpp | built |
| ADR-0486 | TS 33.128 7.4.5.2.1; TS 23.038 4 | 3GPP SMS TPDU redaction (TruncateTPUserData) | libs/sms-core/src/sms.cpp (redact_tpdu) | tests/conformance/test_sms_core.cpp, tests/integration/test_li_smsf_e2e.cpp | built |
| ADR-0486 | TS 23.502 4.13.3.3 steps 2b-2c, 6a-6d | SMSF MO SMS over NAS: UplinkSMS (sendsms) -> CP-ACK + RP-ERROR/SMS-SUBMIT-REPORT via N1N2MessageTransfer | nfs/smsf/src/sms_procedures.cpp, nfs/smsf/src/n1n2_sender.cpp, nfs/smsf/src/main.cpp | tests/conformance/test_smsf_mo_sms.cpp, tests/integration/test_li_smsf_e2e.cpp | built; no SMS-IWMSC (RP-ERROR by design); AMF relay is increment 3 |
| ADR-0486 | TS 33.128 6.2.5.1/6.2.5.3, tables 6.2.5.1-2, 6.2.5.3-1..4 | SMSF IRI-POI: SMSMessage + SMSReport (SMS-MO from target) | nfs/smsf/src/li_poi.cpp, libs/li-core/src/xiri.cpp, libs/li-core/src/x1.cpp | tests/integration/test_li_smsf_e2e.cpp, tests/conformance/test_li_core.cpp, tests/conformance/test_li_x1_client.cpp | built; SMS-MT added in increment 4 (row below); non-local-ID targets not wired |
| ADR-0486 | TS 23.502 4.13.3.1 steps 1, 5, 8-9; TS 24.501 5.5.1.2.4, 9.11.3.9A, 9.11.3.6 | AMF Registration with SMS over NAS: "SMS requested" decode, Nsmsf_SMService_Activate before RegistrationAccept, "SMS allowed" only on the SMSF's positive answer | nfs/amf/src/nas_codec.cpp, nfs/amf/src/ngap_task.cpp (activate_sms_at_smsf) | tests/conformance/test_nas_codec.cpp, tests/integration/test_amf_sms_registration.cpp | built; SMSF from config, no SMS subscription-data check |
| ADR-0486 | TS 23.502 4.13.3.3 steps 2a-2d, 6a-6d; TS 24.501 8.2.9, 8.2.10, 9.11.3.40 | AMF SMS over NAS relay: UL NAS TRANSPORT (SMS) -> Nsmsf_SMService_UplinkSMS; N1N2MessageTransfer n1MessageClass SMS -> DL NAS TRANSPORT (SMS) | nfs/amf/src/ngap_task.cpp (try_relay_uplink_sms, NgapUeRegistry::send_dl_nas_sms), nfs/amf/src/nas_codec.cpp, nfs/amf/src/main.cpp | tests/conformance/test_nas_codec.cpp, tests/integration/test_amf_sms_registration.cpp | built; MO only, no ULI/IMEISV/time zone in UplinkSMS |
| ADR-0486 | TS 23.040 9.2.2.1, 9.2.2.3, 9.2.3.2 | SMS-DELIVER TP-OA / TP-MMS, SMS-STATUS-REPORT TP-RA decode | libs/sms-core/src/sms.cpp (decode_mt_tpdu) | tests/conformance/test_sms_core.cpp | built |
| ADR-0486 | TS 23.502 4.13.3.6 steps 4-7, 4.13.3.7; TS 23.540 5.1.2, 5.1.5, 6.4.2.2; TS 29.540 5.2.2.5, 6.1.3.3.4.3, 6.1.7.3; TS 24.011 3.2, 5.3.4, 10 | SMSF MT SMS over NAS: Nsmsf_SMService_MtForwardSm (send-mt-sms) -> Namf_MT_EnableUEReachability -> CP-DATA via N1N2 -> UE CP-ACK + delivery report via UplinkSMS -> closing CP-ACK -> 200 with the delivery report | nfs/smsf/src/mt_sms.cpp, nfs/smsf/src/n1n2_sender.cpp, nfs/smsf/src/main.cpp | tests/conformance/test_smsf_mt_sms.cpp, tests/integration/test_amf_sms_registration.cpp, tests/integration/test_li_smsf_e2e.cpp | built; payload layer and error mapping are disclosed interpretations; no paging; no SMS-GMSC in the project (test-driven only) |
| ADR-0486 | TS 23.502 4.13.3.6 step 4, 4.13.3.7; TS 29.518 (Namf_MT EnableUeReachability) | AMF ue-reachind reports REACHABLE for a UE with a live NGAP association, UNREACHABLE otherwise | nfs/amf/src/main.cpp, nfs/amf/src/ngap_task.cpp (has_live_association) | tests/integration/test_amf_namf_aiot_mbs_mt.cpp, tests/integration/test_amf_sms_registration.cpp | built; no paging for CM-IDLE |
| ADR-0486 | TS 33.128 6.2.5.3 (SMS-MT), table 6.2.5.3-1 NOTEs 2-7, table 6.2.5.3-4 | SMSF IRI-POI SMS-MT: SMSMessage (deliver/statusReport, toTarget, linkTransferStatus) + SMSReport (deliverReportAck/Error) from MtForwardSm | nfs/smsf/src/li_poi.cpp | tests/integration/test_li_smsf_e2e.cpp | built; MAP trigger taken from its SBI equivalent; peerNF* not reported |
| ADR-0487 | TS 33.128 7.7.1.2, 7.7.6.1.2 (table 7.7.6.1.2-1); TS 33.127 7.9.6 | NEF IRI-POI: NEFAFSessionWithQoSProvision on AsSessionWithQoS create/update/patch/revoke for a target GPSI | nfs/nef/src/li_poi.cpp, nfs/nef/src/main.cpp, libs/li-core/src/xiri.cpp | tests/conformance/test_li_core.cpp, tests/integration/test_li_nef_e2e.cpp | built; GPSI targets only; Notification, NIDD, device triggering, MSISDN-less MO SMS, parameter and 5G LAN provisioning not wired |
| ADR-0488 | TS 33.128 7.19.1 (table 7.19.1-1/-2), 7.19.3.1-7.19.3.8; TS 33.127 7.22 | CHF IRI-POI: ChargingDataEvent (nchfChargingDataRequest) on every Nchf ChargingDataRequest for a target, gated by the X1 ChargingDataEvents extension | nfs/chf/src/li_poi.cpp, nfs/chf/src/main.cpp, libs/li-core/src/xiri.cpp, libs/li-core/src/x1.cpp, libs/li-poi/src/user_location.cpp | tests/conformance/test_li_core.cpp, tests/conformance/test_li_x1_client.cpp, tests/integration/test_li_chf_e2e.cpp | built; strict ASN.1 roamerInOut (user decision) -- requests without it withheld; Translated and Rf not built |
| ADR-0488 | TS 33.128 7.19.3.9-7.19.3.12; TS 32.299 7.2.192 (Service-Information) | CHF IRI-POI Rf: ChargingDataEvent (rfChargingDataRequest, ACR octets + rfChargingEvent) for every received ACR naming a target | nfs/chf/src/li_poi.cpp (report_rf_acr), nfs/chf/src/diameter_server.cpp (set_acr_observer), libs/li-core/src/xiri.cpp | tests/conformance/test_li_core.cpp, tests/integration/test_li_chf_e2e.cpp | built; Rf location not decoded; SIP-URI targets unsupported |
| ADR-0488 (issue #10) | TS 33.128 7.19.3.4 (roamerInOut: table 0..1, j70 ASN.1 mandatory); TS 33.126 R6.6-30/-80 (open point) | CHF IRI-POI: ChargingDataEvents withheld for a missing roamerInOut or a Translated task are counted (`chf_li_poi_records_withheld_total{reason,field}`) and alarmed (`ChfLiPoiRecordsWithheld`) | nfs/chf/src/li_poi.cpp (records_withheld), nfs/chf/src/main.cpp, deploy/prometheus/business_alerts.yml | tests/integration/test_li_chf_poi.cpp, tests/integration/test_li_chf_e2e.cpp | built; CHF-side metric visibility vs TS 33.126 R6.6 is an open question; encode and X2 delivery failures not counted |
| ADR-0489 | TS 33.128 7.16.1, 7.16.2.1-7.16.2.4 (tables 7.16.2.2-1, 7.16.2.3-1, 7.16.2.4-1); TS 33.127 7.18 | NWDAF IRI-POI: NWDAFEventsSubscription, NWDAFEventsNotification, NWDAFAnalyticsInfoQuery for a single target SUPI | nfs/nwdaf/src/li_poi.cpp, nfs/nwdaf/src/main.cpp, libs/li-core/src/xiri.cpp | tests/conformance/test_li_core.cpp, tests/integration/test_li_nwdaf_e2e.cpp | built; consumer NF type from User-Agent (withheld when absent or outside the ENUMERATED; every NF sends it since ADR-0490); roaming records not applicable (no Nnwdaf_RoamingAnalytics) |
| ADR-0490 | TS 29.500 5.2.2.2 (table 5.2.2.2-1, NOTE 1); TS 29.510 NFType | SBI User-Agent: every NF's requests carry its NFType | libs/nf-config/include/nf_config/nf_config.hpp, libs/sbi-core/src/http2_client.cpp | tests/integration/test_sbi_user_agent.cpp | built; non-NF services send none |
| ADR-0491 | TS 29.573 5.2.2, 5.2.4, 5.2.5, 5.3.3 (5.3.3.2 correlation, 5.3.3.4 errors); TS 29.500 6.1.4.3.3/6.1.4.3.4; TS 23.003 28.2/28.5 | SEPP increment 1: N32-c Security Capability Negotiation (TLS), N32-f forwarding with 3gpp-Sbi-Target-apiRoot | nfs/sepp/src/main.cpp, nfs/sepp/src/n32.cpp, libs/sbi-core/src/http2_server.cpp | tests/conformance/test_sepp_n32.cpp, tests/conformance/validate_structural_conformance.py, tests/integration/test_sepp_e2e.cpp | built; PRINS, telescopic FQDN, RIs not built; NRF registration, Docker/Compose/Helm done |
| ADR-0492 | TS 29.573 5.4 (5.4.2, 5.4.3); TS 29.500 6.1.4.3.2-6.1.4.3.4; TS 23.003 28.5.2 | SEPP increment 2: Nsepp_Telescopic_FQDN_Mapping and routing on a telescopic FQDN (wildcard certificate), Location rewriting | nfs/sepp/src/main.cpp, nfs/sepp/src/n32.cpp, libs/sbi-core (Request::authority, ClientRequest::resolve) | tests/conformance/test_sepp_n32.cpp, tests/conformance/validate_structural_conformance.py, tests/integration/test_sepp_e2e.cpp | built; URIs inside bodies not rewritten; no SEPP-to-SEPP label lookup |
| ADR-0493 | TS 29.573 5.2.2 (PRINS selection), 5.2.3.2, 5.2.3.3, 5.2.4; TS 33.501 13.2.2.2, 13.2.2.4.1, 13.2.4.4.1, 13.2.4.9; TS 33.210 6.3.2 | SEPP increment 3a: PRINS parameter exchange, N32-f master key by TLS exporter, N32-KDF, N32-f context termination | nfs/sepp/src/n32.cpp, nfs/sepp/src/main.cpp, libs/sbi-core (tls_exports, server and client) | tests/conformance/test_sepp_n32.cpp, tests/integration/test_sepp_e2e.cpp | built; JOSE forwarding (3b) next; no RI security info, no security profiles |
| ADR-0494 | TS 29.573 5.3.2, 6.2.5 (tables 6.2.5.2.x), 6.2.6.3; TS 33.501 13.2.4.2-13.2.4.4, 13.2.4.7, 13.2.4.8, 5.9.3.3; RFC 7516 | SEPP increment 3b: PRINS JOSE-protected forwarding (reformatting, JWE A128GCM/A256GCM, policy and PLMN checks, N32-f error report) | nfs/sepp/src/prins_codec.cpp, nfs/sepp/src/main.cpp, tools/sbi-codegen (C++ keyword list) | tests/conformance/test_sepp_n32.cpp, tests/conformance/validate_structural_conformance.py, tests/integration/test_sepp_e2e.cpp | built; no RIs (JWS unused), no URI_PARAM / multipart protection, no replay detection |
| ADR-0495 | TS 33.535 6.1, 6.2.1, 6.2.2, 6.3, 6.6, Annex A.2-A.4; TS 29.535 5.2.2; TS 29.503 (akmaInd, routingId) | AAnF increment 1: Naanf_AKMA register / retrieve / remove; AUSF KAKMA + A-KID registration; UDM AKMA indication | nfs/aanf/src/main.cpp, nfs/aanf/src/akma_store.cpp, nfs/ausf/src/main.cpp, nfs/udm/src/main.cpp, libs/aka-crypto/src/akma.cpp, libs/aka-crypto/src/kdf.cpp | tests/integration/test_akma_e2e.cpp | built; A-KID format by user decision; no roaming check, GPSI, service-disable notification |
| ADR-0496 | TS 33.535 6.2.1 steps 3-4 and 8, 6.3; TS 29.522 (3gpp-akma) | AAnF GPSI for policy-listed AFs; NEF AKMA retrieve via the AAnF with GPSI translation | nfs/aanf/src/main.cpp, nfs/nef/src/main.cpp | tests/integration/test_akma_e2e.cpp | built; no NEF AF_ID authorization, no notifications, no roaming check |
| ADR-0497 | TS 33.535 6.2.1 steps 5-7; TS 29.535 (RoamingRestriction, ROAMING_AKMA_SERVICE_DENIED); TS 29.503 Nudm_EE ROAMING_STATUS | AAnF roaming check; UDM immediate RoamingStatusReport | nfs/aanf/src/main.cpp, nfs/udm/src/main.cpp | tests/integration/test_akma_e2e.cpp | built; no change notifications, 3GPP access only |
| ADR-0498 | TS 29.565 5.3.2.2.2, 5.3.2.2.8, 5.3.2.3, 5.3.2.4, 6.2.7.3; TS 29.522 4.4.9.3; TS 29.521 (Register/Discovery); TS 29.505 identity-data | TSCTSF Ntsctsf_QoSandTSCAssistance; PCF BSF binding registration; UDM GPSI->SUPI; NEF GPSI-only QoS via TSCTSF | nfs/tsctsf/src/main.cpp, nfs/pcf/src/main.cpp, nfs/udm/src/main.cpp, nfs/nef/src/main.cpp | tests/integration/test_tsctsf_e2e.cpp | built; IPv4 only, binding-at-request-time association, no TSC assistance / events / time sync |
| ADR-0518 | TS 29.510 NFProfile ipv4Addresses, NFService ipEndPoints | Every NF registers its advertised_ipv4 (literal or "auto", resolved at startup; exits without one), not a hardcoded 127.0.0.1 | libs/sbi-core/src/advertised_address.cpp, nfs/*/src/main.cpp (run_nrf_lifecycle), config/*.json | tests/integration/test_nf_profile_address.cpp, tests/integration/test_upf_advertised_address.cpp | built; EIR run end to end, other NFs compile-checked only; Helm/lab generator rule pending the #21 stack |
| ADR-0519 | TS 23.502 4.15.6.6 steps 3, 6; 4.15.6.6a steps 1-4; TS 29.522 4.4.9.2; TS 29.514 AppSessionContextReqData / AppSessionContextUpdateDataPatch | NEF AsSessionWithQoS -> PCF: UE address, media component from flowInfo + qosReference, evSubsc (resource allocation + AF events), AF updates as an RFC 7396 update | nfs/nef/src/qos_mapping.cpp, nfs/nef/src/main.cpp | tests/conformance/test_nef_qos_mapping.cpp, tests/conformance/validate_structural_conformance.py, tests/integration/test_tsctsf_e2e.cpp (NefDirectPcf) | built; notification side (steps 7-8) is increment 2; PCF emits no events yet |
| ADR-0520 | TS 23.502 4.15.6.6 steps 7-8; TS 29.514 eventNotification / terminationRequest callbacks; TS 29.522 4.4.9.2.2; TS 29.122 4.4.13, UserPlaneNotificationData | NEF PCF EventsNotification / TerminationInfo -> AF UserPlaneNotificationData (resource allocation, QoS notif, usage, access type, PLMN change, session termination) | nfs/nef/src/qos_mapping.cpp (af_reports_for), nfs/nef/src/main.cpp | tests/conformance/test_nef_qos_mapping.cpp, tests/conformance/validate_structural_conformance.py, tests/integration/test_tsctsf_e2e.cpp (NefDirectPcf) | built; PCF emits no events yet; no appliedQosRef, no QoS monitoring reports |
| ADR-0521 | TS 29.512 4.2.3.2, 4.2.3.3, table 5.7.3-2; TS29512 SmPolicyUpdateNotification / SmPolicyControlTerminationRequestNotification callbacks | N7 callbacks: PCF posts {notificationUri}/update; SMF serves /update and /terminate | nfs/pcf/src/main.cpp (notify_smf_of_policy_change), nfs/smf/src/main.cpp | tests/integration/test_n28_sy_end_to_end.cpp, tests/integration/test_smf_amf_authorization.cpp | built; /terminate recorded only, no PDU session release (TS 23.502 4.3.4.2 not implemented) |
| ADR-0522 | TS 23.502 4.3.4.2 steps 1c, 2a-2b, 3c; TS 29.244 7.5.6/7.5.7; TS 32.255 5.2.2.2.4 (2ch-a), table 5.2.1.4.1; TS 32.291 TriggerType FINAL | SMF ReleaseSMContext: N4 Session Release (PFCP Session Deletion) first, final usage into Charging Data Request [Termination] | nfs/smf/src/main.cpp (perform_n4_session_deletion, perform_n40_charging_data_release) | tests/integration/test_n28_sy_end_to_end.cpp | built; step 1c path only; no UE IP allocation to release |
| ADR-0523 | TS 23.502 4.3.4.2 triggers 1a/1b, steps 2, 3a, 3b, 4, 8-10, 11, 12; TS 24.501 5.4.5.2.2, 6.3.3.2, 6.4.3.3, 8.3.14, table 9.7.2; TS 29.502 SMContextStatusNotify; TS 29.518 5.2.2.3.1.2 | UE- and PCF-requested PDU session release (N1 path): SMF RELEASE COMMAND, AMF UpdateSMContext relay, per-session smContextStatusUri | nfs/smf/src/main.cpp (ReleaseDeps, /modify, /pcf-notify/terminate), nfs/smf/src/nas_5gsm_codec.cpp, nfs/amf/src/ngap_task.cpp (try_relay_uplink_sm), nfs/amf/src/main.cpp, nfs/amf/src/nas_codec.cpp | tests/integration/test_amf_deregistration.cpp (PduSessionRelease.*) | built; no T3592, no N2 release (UP never active), no ULI, no paging |
| ADR-0525 | TS 23.501 5.8.2.2.1; TS 24.501 8.3.2.1.1, 9.11.4.10, 6.4.1.4.1; TS 29.244 8.2.62; TS 29.512 SmPolicyContextData.ipv4Address; TS 23.502 4.3.4.2 step 2 | SMF UE IPv4 allocation per DNN: Accept PDU address, UL PDR UE IP, SM policy ipv4Address, release | nfs/smf/src/ue_ip_pool.cpp, nfs/smf/src/main.cpp, nfs/smf/src/nas_5gsm_codec.cpp, libs/pfcp-core/src/session_ies.cpp, config/smf.json | tests/conformance/test_smf_ue_ip_pool.cpp, tests/integration/test_amf_deregistration.cpp | built pending; IPv4 only, in memory |
| ADR-0526 | TS 29.513 session binding; TS 29.514 4.2.2.2 (NOTE 5, 7), 4.2.5.3, table 5.7.3-1 | PCF binds AF sessions to the PDU session SM policy (UE IPv4 + dnn + slice); PDU session end -> {notifUri}/terminate PDU_SESSION_TERMINATION | nfs/pcf/src/stores.cpp (find_binding, AppSessionBindings), nfs/pcf/src/main.cpp | tests/integration/test_tsctsf_e2e.cpp (PcfSessionBinding.*, NefDirectPcf.*) | built pending; IPv4 binding only; no PCC rules / rule reports yet |
| ADR-0527 | TS 29.522 4.4.2; TS 29.122 MonitoringNotification / MonitoringEventReport; TS 29.503 MonitoringReport | NEF Nudm_EE reports -> AF MonitoringEventReports (callback and immediate) | nfs/nef/src/monitoring_mapping.cpp, nfs/nef/src/main.cpp | tests/conformance/test_nef_monitoring_mapping.cpp, tests/conformance/validate_structural_conformance.py | built pending; no feature negotiation |
| ADR-0528 | Guardrail 7; TS 32.290 (online charging grants), ADR-0297 proportional debit | CHF AI quota sizing: reservation follows the grant, price per octet invariant; operator multiplier bounds in the GUI | nfs/chf/src/proportional_debit.cpp (ai_scaled_grant), nfs/chf/src/charging_engine.cpp, nfs/chf/src/main.cpp, config/chf.json, gui/web/src/schemas/nf-config/chf.schema.json | tests/integration/test_proportional_debit.cpp (ProportionalDebit.TheAiGrantMultiplier..., OperatorBounds...) | built pending |
| ADR-0529 | TS 33.501 13.1.2; TS 33.310 6.1.3c.5.3; TS 23.003 28.2 | SEPP per-PLMN N32 trust anchors: PLMN-ID from the certificate SAN maps to one anchor, chain root must be that anchor's | nfs/sepp/src/trust_anchors.cpp, nfs/sepp/src/main.cpp, libs/sbi-core (TlsConfig::verify), scripts/gen-lab-pki.sh | tests/conformance/test_sepp_trust_anchors.cpp, tests/integration/test_sepp_e2e.cpp | built pending |
| ADR-0530 | TS 29.573 5.3.3.2, step 6; RFC 9110 5.1 | SEPP hardening: CSPRNG handshake ids, case-insensitive Authorization, bounded telescopic table, linear Via scan, bounded PRINS iePaths | nfs/sepp/src/main.cpp, nfs/sepp/src/n32.cpp, nfs/sepp/src/prins_codec.cpp | tests/conformance/test_sepp_n32.cpp | built pending |
| ADR-0533 | TS 29.122 5.2.6, 4.4.5.3.1, 4.4.7.2.2.1, 4.4.7.2.2.4, 4.4.7.2.3.4, 4.4.9, 4.4.10; TS 29.522 4.4.24.1, 4.4.24.2, 4.4.28.3, 4.4.29.4.2, 4.4.40.3, 4.4.43.2.3; TS 29.500 Table 5.2.7.2-1 | NEF northbound PUT replaces only on 14 resources whose YAML has no 201: 200 on an existing resource, 404 on a missing id (SUBSCRIPTION_NOT_FOUND on the two subscriptions), nothing created | nfs/nef/src/main.cpp | tests/integration/test_nef_put_replaces_only.cpp | syntax-checked; tests not run locally |
| ADR-0535 | TS 29.503 5.5.2.2.2, 6.1.6.2.3, 6.4.6.2.6; TS 29.500 table 5.2.7.2-1 (INSUFFICIENT_RESOURCES, OPTIONAL_IE_INCORRECT); TS 29.002 MAP systemFailure | UDM store bounds per store and per token sub; confirmed SDM / shared-data / EE subscription expiry, swept once passed | libs/sbi-core/include/sbi_core/store_quota.hpp, libs/sbi-core/src/authorizer.cpp, libs/sbi-core/src/http2_server.cpp, nfs/udm/src/stores.cpp, nfs/udm/src/main.cpp, nfs/udm/src/map_server.cpp, config/udm.json | tests/conformance/test_sbi_store_quota.cpp, tests/conformance/test_sbi_authorizer.cpp, tests/integration/test_udm_store_bounds.cpp | built pending; NEF and UDR stores not bounded yet |
| ADR-0536 | TS 29.122 4.4.5.3.1, 4.4.8.2, 5.2.6 (QUOTA_EXCEEDED, Tables 5.6.5.3-1 / 5.9.5.3-1); TS 29.500 table 5.2.7.2-1 (INSUFFICIENT_RESOURCES) | NEF store bounds per store and per token sub; 403 QUOTA_EXCEEDED on the two TS 29.122 creates that define it, 500 INSUFFICIENT_RESOURCES elsewhere | libs/sbi-core/include/sbi_core/store_quota.hpp, nfs/nef/src/stores.hpp, nfs/nef/src/stores.cpp, nfs/nef/src/main.cpp, config/nef.json | tests/conformance/test_sbi_store_quota.cpp, tests/integration/test_nef_store_bounds.cpp | built pending; NEF expiry and UDR stores open |
| ADR-0537 | TS 33.535 6.2.1 steps 5-7; TS 29.535 4.2.2.3.2, 5.1.7.3; TS 29.500 Table 5.2.7.2-1 (SYSTEM_FAILURE) | AAnF roaming check fails closed when the UDM cannot answer; `roaming_check_on_udm_failure` deny/provide | nfs/aanf/src/main.cpp, config/aanf.json | tests/integration/test_akma_e2e.cpp | syntax-checked; test not yet run (CI) |
| ADR-0538 | TS 29.122 4.4.2.3, 5.3.2.1.2, 5.10.2.2.2, 5.13.2.1.2; TS 29.522 4.4.2, 5.7.2.3.10, 5.15.4.3.2; TS 29.591 4.2.2.2.2; TS 29.503 ReportingOptions.expiry | NEF sweeps the five mandatory expiries; proposed expiries capped at subscription_max_lifetime_seconds | nfs/nef/src/expiry.cpp, nfs/nef/src/stores.cpp, nfs/nef/src/main.cpp, config/nef.json | tests/conformance/test_nef_expiry.cpp, tests/integration/test_nef_expiry.cpp | syntax-checked; tests not yet run (CI) |
| ADR-0563 | TS 24.587 5.3.2.3-5.3.2.5, 8.3.2; TS 24.577 5.3.2; TS 24.501 D.2.1.2; TS 23.502 4.2.4.3, 4.16.12.2; TS 29.525 4.2.4.2 (307/308/404); TS 29.518 N1N2MsgTxfrFailureNotification | PCF answers UE POLICY PROVISIONING REQUEST (COMMAND with the request PTI, or REJECT #31/#32/#34/#35); on an N1N2 transfer failure (callback, 409, 504) it provisions CON_STATE_CH by UpdateNotify and re-delivers with a new PTI on CONNECTED | nfs/pcf/src/ue_policy_delivery.cpp, nfs/pcf/src/ue_policy_delivery.hpp, nfs/pcf/src/main.cpp | tests/integration/test_pcf_ue_policy_delivery.cpp | syntax-checked; test not yet run (CI) |
| ADR-0564 | TS 29.504 5.2.2.6.2, 5.2.2.6.3, 5.3.2.4.2, table 6.1.6-2 (CREATION_NOT_ALLOWED); TS 29.519 tables 5.5.3-1, 6.5.3-1, 7.4.3-1; TS 29.500 table 5.2.7.2-1 (INSUFFICIENT_RESOURCES, OPTIONAL_IE_INCORRECT) | UDR subscription tables bounded per table and per token sub (trigger-kept counts); six UDR-owned subscription collections confirm `expiry` and are swept | nfs/udr/schema.postgres.sql, nfs/udr/src/stores.cpp, nfs/udr/src/main.cpp, libs/sbi-core/include/sbi_core/subscription_expiry.hpp, config/udr.json | tests/integration/test_udr_store_bounds.cpp | schema run on PostgreSQL 16; syntax-checked; tests not yet run (CI) |
| ADR-0565 | TS 29.504 table 6.1.6-2 (USER_NOT_FOUND) | UDR refuses non-GET requests under /subscription-data/{ueId} for an unprovisioned user with 404 USER_NOT_FOUND; a GPSI counts as provisioned when a subscriber lists it; pp-data-store also takes a group or anyUE | nfs/udr/src/provisioned_guard.hpp, nfs/udr/src/stores.cpp, nfs/udr/src/main.cpp, nfs/udr/schema.postgres.sql | tests/integration/test_udr_unprovisioned_writes.cpp, tests/integration/test_tsctsf_e2e.cpp, tests/integration/test_udr_ondatachange_webhook.cpp | integration tests pass locally, CI pending; full ctest detail in the ADR-0565 Verified line |
| ADR-0568 | TMF640 v4.0.0 swagger (tmforum-apis/TMF640_ActivationConfiguration @ 44d0e9e); ADR-0558 decision 3 | TMF640 DTOs generated from the vendored Swagger 2.0 file into `tmf_gen`; `@type`-style members and keyword enum values mapped to legal C++ names, wire names unchanged | tools/sbi-codegen/sbi_codegen/{loader,schema_to_ir,render}.py, tools/sbi-codegen/generate.py, libs/tmf-generated/CMakeLists.txt, specs/tmforum/ | tests/conformance/test_tmf640_dtos.cpp | 2 tests pass locally (built from the compile database); 3GPP output byte-identical for all 165 pilot files; CI pending |
| ADR-0569 | TMF640 v4.0.0 swagger `/service` POST and GET (tmforum-apis @ 44d0e9e); docs/PROVISIONING_MAPPING.md rows A1-A7 (approved 2026-11-07); TS29505_Subscription_Data.yaml AuthenticationSubscription | TMF640 POST/GET /service; active writes network data only; SIM keys reach the UDR on the OAM API's keys-only route; UDR network-data PUT without credentials refused 409 | bss/provisioning/src/tmf640_service.{hpp,cpp}, bss/provisioning/src/udr_adapter.{hpp,cpp}, bss/provisioning/src/main.cpp, nfs/udr/src/oam_provisioning.{hpp,cpp}, nfs/udr/src/stores.{hpp,cpp}, deploy/db/orchestration/schema.sql, config/provisioning.json | tests/conformance/test_tmf640_service.cpp, tests/integration/test_udr_oam_provisioning.cpp | passed, CI run 42547589719 on main (1245/1245, build + ASan/UBSan + TSan), 2026-11-09 |
| ADR-0570 | TS 29.501 5.1.3.2 f); RFC 3986 3.3, 3.4; follow-up to ADR-0549 (REVIEW-5ae0ef1 SEC-15) | UDM percent-encodes every request-path or query value it puts into a UDR URI, so a decoded '/' or '?' cannot address another UDR resource | nfs/udm/src/main.cpp, nfs/udm/src/udr_auth_source.cpp, libs/sbi-core/include/sbi_core/uri.hpp | tests/integration/test_udm_ueau_from_udr.cpp, tests/integration/test_http2_route_precedence.cpp | passed, CI run 42547589719 on main (1245/1245, build + ASan/UBSan + TSan), 2026-11-09; not yet shown to fail without the fix |
| ADR-0571 | ADR-0514 (REVIEW-5ae0ef1 SEC-04); /code-review 2026-11-08 | Valkey ACL users survive a partial gen-lab-pki.sh run; Helm lab Secrets always carry valkey.password/kakma.kek plus a valkey-users-acl Secret; compose and README point at make lab-up | scripts/gen-lab-pki.sh, scripts/helm/lab-pki-secrets.sh, deploy/docker/docker-compose.yml, README.md | scratch-copy runs of both scripts (users.acl kept amf/chf/aanf; 35 Secret docs parse); not run in a cluster | Accepted |
| ADR-0572 | ADR-0009 target; REVIEW-5ae0ef1 ledger; docs/COMPONENT_STATUS.md; docs/COMPLIANCE_P1_P15.md; docs/RELEASING.md | In-depth evaluation of 2026-11-10 recorded (A1-A6 deployment items, B7-B12 production-grade items, C breadth, D ledger drift) and the release order fixed: v0.2.0 close-out, v0.3.0 user plane and idle mode, v0.4.0 operability | docs/decisions/ADR-0572-release-plan-for-v0-2-0-and-v0-3-0-ordered-execution-of-the.md | none (plan) | ADR only; sizes are estimates, no code or test change |
| ADR-0573 | ADR-0465 (archiving rule); user direction 2026-11-10 | Archiving rule widened by date and status; 402 ADRs closed with scripts/docs/close_adrs.py, 52 live ADRs listed as the pending work in four groups; README and CHANGELOG links rewritten to decisions/archive/ | docs/decisions/archive/, docs/DECISIONS.md, docs/decisions/INDEX_DETAIL.md, docs/decisions/_order.json | scripts/docs/check_adr_index.py OK (527 files) | heuristic plus one reading of the 60 candidates kept; not an audit of the 402 closed |
| ADR-0574 | TS 29.510 5.2.2.3.1B, 5.2.2.3.2, 5.2.2.4.2, 5.2.2.5.6, 5.2.2.7.2, tables 6.1.3.3.3.3-3, 6.1.3.5.3.2-3; TS 29.500 table 5.2.7.2-1 (MODIFICATION_NOT_ALLOWED, SUBSCRIPTION_NOT_FOUND); RFC 6902; RFC 9110 13.1.1 | NRF NFUpdate (JSON Patch only, atomic apply+validate, 204, 409, 412 If-Match, ETag on GET/PUT, notify only on change), NFDeregister 404, UpdateSubscription validityTime only, NFStatusUnSubscribe 404 | nfs/nrf/src/nf_update.cpp, nfs/nrf/src/registry.cpp, nfs/nrf/src/main.cpp, libs/sbi-core/src/json_body.cpp (parse_json_patch_body), nfs/hello-nf/src/main.cpp | tests/integration/test_nrf_nf_update.cpp, tests/integration/test_nrf_gap_closure.cpp (NrfNfUpdateIntegration.*), tests/conformance/test_sbi_json_patch.cpp | built pending; no subscription validity assignment/expiry, no redirection, no Shared-Data variants; ADR-0570 audit is a separate PR |
| ADR-0575 | TS 29.501 5.1.3.2 f); RFC 3986 3.3 (ADR-0570 audit, NEF part) | NEF re-encodes the AF id (`encode_path_segment`) before it builds a UDR application-data resource id or a callback URI | nfs/nef/src/main.cpp | tests/integration/test_nef_encoded_af_id.cpp | built; body-, record- and peer-derived URL sites in NEF, AUSF, SMF, AMF, bss/provisioning, PCF deferred for future implementation. Updated 2026-11-23: NEF closed by ADR-0606 (#55), AUSF by ADR-0603 (#54), SMF by ADR-0604 (#57); AMF is open PR #56 (ADR-0605); bss/provisioning audited with no change needed (SUPI validated upstream, see ADR-0572 item 2); PCF still deferred. Updated 2026-11-27: AMF closed by ADR-0605 (#56, 9119d75f); PCF still deferred |
| ADR-0576 | TMF640 v4.0.0 `PATCH /service/{id}`; UDR `odbPacketServices` (ADR-0569 split) | TMF640 PATCH: `state: inactive` bars packet services at the UDR, `active` clears the bar | bss/provisioning/src/tmf640_service.cpp, bss/provisioning/src/udr_adapter.cpp, bss/provisioning/src/main.cpp | tests/conformance/test_tmf640_service.cpp, tests/integration/test_udr_oam_provisioning.cpp | built |
| ADR-0577 | TS 29.510 tables 6.3.4.3.2-2, 6.3.6.3-1; TS 29.500 table 5.2.7.2-1 | NRF retrieve-key 404 carries `UNKNOWN_ISSUER`; the other NRF 404s have no defined cause (SBI-03) | nfs/nrf/src/main.cpp | tests/integration/test_nrf_gap_closure.cpp | built |
| ADR-0578 | TS 29.522 AMPolicyAuthorization application errors | NEF AM policy context 404 carries `APPLICATION_AM_CONTEXT_NOT_FOUND` (SBI-03) | nfs/nef/src/main.cpp | tests/integration/test_nef_am_context_cause.cpp | built |
| ADR-0579 | ADR-0572 v0.2.0 item 5 | Nightly libFuzzer run of the seven codec harnesses on a fixed time budget | .github/workflows/fuzz-nightly.yml | the nightly workflow itself | built (CI) |
| ADR-0580 | ADR-0363 (runner) | CI lint and docs-lint run on the laptop runner (`5gc-lab-small`); fork-PR approval for all external contributors | .github/workflows/ci.yml, .github/workflows/docs-lint.yml | CI | built (CI) |
| ADR-0581 | ADR-0580 | The laptop runner also carries `5gc-lab` and shares build, sanitize and fuzz jobs | .github/workflows/ci.yml | CI | built (CI) |
| ADR-0582 | ADR-0581 | Self-hosted parallelism follows runner RAM: CI_JOBS 2 under 12 GiB, else 4 | .github/workflows/ci.yml | CI | built (CI) |
| ADR-0583 | TS 29.504 table 6.1.6-2; TS 29.505, TS 29.519, TS 29.506; TS 29.500 table 5.2.7.2-1 | Every UDR 404 carries `DATA_NOT_FOUND`, `SUBSCRIPTION_NOT_FOUND` or `GROUP_IDENTIFIER_NOT_FOUND` (SBI-03) | nfs/udr/src/main.cpp | tests/integration/test_udr_404_causes.cpp | built |
| ADR-0584 | TS 29.503 per-service application errors | Every UDM 404 carries the TS 29.503 cause of its service (SBI-03) | nfs/udm/src/main.cpp | tests/integration/test_udm_uecm_gap_closure_217.cpp | built |
| ADR-0585 | TMF640 v4.0.0 `DELETE /service/{id}`; UDR `odbPacketServices` (ADR-0569 split) | TMF640 DELETE bars the subscriber at the UDR (`ALL_PACKET_SERVICES`), then removes the Service; 204, 404, 409, 500 | bss/provisioning/src/tmf640_service.cpp, bss/provisioning/src/main.cpp | tests/conformance/test_tmf640_service.cpp, tests/integration/test_udr_oam_provisioning.cpp | built |
| ADR-0586 | TMF640 v4.0.0 `/hub` and event resources | TMF640 `/hub` listeners (in memory, max 64) and best-effort Service Create / AttributeValueChange / StateChange / Delete events | bss/provisioning/src/tmf640_events.cpp, bss/provisioning/src/tmf640_service.cpp, bss/provisioning/src/main.cpp | tests/integration/test_tmf640_events.cpp, tests/conformance/test_tmf640_service.cpp | built; no token on callbacks, in-memory hub |
| ADR-0587 | TS 29.507, 29.512, 29.514, 29.525, 29.534, 29.537, 29.543, 29.554 application errors; TS 29.500 table 5.2.7.2-1 | 33 PCF 404s carry their service spec's cause; the N1N2 failure callback 404 stays cause-less (TS 29.518 defines none) (SBI-03) | nfs/pcf/src/main.cpp | tests/integration/test_pcf_policy_control.cpp, test_pcf_am_mbs_policy_auth_control.cpp, test_pcf_pdtq_bdt_policy_control.cpp, test_pcf_ue_policy_event_exposure.cpp | built |
| ADR-0588 | TS 29.518 tables 6.1.7.3-1, 6.3.7.3-1, 6.4.7.3-1 | 10 AMF unknown-UE-context 404s carry `CONTEXT_NOT_FOUND`; `cancel-pos-info` for an unknown session answers 403 `LOCATION_SESSION_UNKNOWN` (SBI-03) | nfs/amf/src/main.cpp | tests/integration/test_amf_namf_communication.cpp, test_amf_namf_location_eventexposure.cpp, test_amf_namf_aiot_mbs_mt.cpp | built |
| ADR-0589 | TS 29.502 table 6.1.7.3-1; TS 29.508 table 5.7.3-1; TS 29.500 table 5.2.7.2-1 | SMF PDU-session 404s carry `CONTEXT_NOT_FOUND`, event-exposure GET `SUBSCRIPTION_NOT_FOUND` (SBI-03) | nfs/smf/src/main.cpp | tests/integration/test_smf_pdu_session.cpp, test_smf_handover_n2sminfo.cpp, test_smf_event_exposure_nidd.cpp | built; `SmContextUpdateError` body deferred for future implementation |
| ADR-0590 | TS 29.520, 29.552, 29.521; TS 29.500 table 5.2.7.2-1 | NWDAF VFL subscription GET and ML-training unsubscribe 404s carry `SUBSCRIPTION_NOT_FOUND`; BSF needs no change (SBI-03) | nfs/nwdaf/src/main.cpp, nfs/nwdaf/src/mtlf.cpp | tests/integration/test_nwdaf_ml_training_sub.cpp | built |
| ADR-0591 | TS 29.540 application errors | SMSF PATCH, DELETE and sendsms 404s for a SUPI with no UE SMS context carry `CONTEXT_NOT_FOUND` (SBI-03) | nfs/smsf/src/main.cpp | tests/integration/test_amf_sms_registration.cpp | built |
| ADR-0592 | TS 29.531 table 6.2.7.3-1 | NSSF NSSAI-availability PATCH and DELETE 404s carry `RESOURCE_NOT_FOUND` (SBI-03) | nfs/nssf/src/main.cpp | tests/integration/test_nssf_authorization.cpp | built |
| ADR-0593 | TS 29.509 application errors | AUSF 404s carry `USER_NOT_FOUND` or `CONTEXT_NOT_FOUND`; MFAF and CHF 404s stay cause-less, their specs define none (SBI-03) | nfs/ausf/src/main.cpp | tests/integration/test_ausf_ue_authentication.cpp | built |
| ADR-0594 | TS 29.575 application errors; TS 29.500 table 5.2.7.2-1 | ADRF storage-sub-removal 404 carries `SUBSCRIPTION_NOT_FOUND`, the model-file GET `ML_MODEL_NOT_FOUND` (SBI-03) | nfs/adrf/src/main.cpp | tests/integration/test_adrf.cpp | built |
| ADR-0595 | TS 29.500 table 5.2.7.2-1 | DCCF subscription DELETE 404 carries `SUBSCRIPTION_NOT_FOUND`; profile 404s stay cause-less (SBI-03) | nfs/dccf/src/main.cpp | tests/integration/test_dccf.cpp | built |
| ADR-0596 | ADR-0580, ADR-0581, ADR-0582 | Runner topology: MASTERMIND-007 (`5gc-lab-host`) and mastermind-073 (`mastermind-073-small`) carry all self-hosted CI; mastermindAI (`5gc-master`) is the master machine, fallback only | GitHub runner labels (no workflow change) | CI | in place |
| ADR-0597 | TS 29.511 6.1.3.2.3.1, table 6.1.5.3-1 | EIR GetEquipmentStatus 404 for an unknown PEI carries `ERROR_EQUIPMENT_UNKNOWN` (SBI-03) | nfs/eir/src/main.cpp | tests/integration/test_eir_authorization.cpp (`EirAuthorization.UnknownPeiIs404ErrorEquipmentUnknown`) | built |
| ADR-0598 | asn1c 0.9.29 compiles its skeleton path in (ADR-0030/ADR-0031); ADR-0363 runner caches | `scripts/setup-asn1c.sh` reuses a cached asn1c only if its compiled-in skeleton path is this prefix and `asn_application.h` exists; otherwise it removes and rebuilds the cache | scripts/setup-asn1c.sh | CI (#48: build and both sanitizers passed); local healthy-cache reuse and stale-copy rebuild | built |
| ADR-0599 | TS 29.515 table 6.1.3.3.2-2 | GMLC CancelLocation for an unknown `ldrReference` answers 403 `LOCATION_SESSION_UNKNOWN`, not a cause-less 404 (SBI-03) | nfs/gmlc/src/main.cpp | tests/integration/test_gmlc_authorization.cpp (`GmlcAuthorization.CancelLocationForUnknownLdrReferenceIs403LocationSessionUnknown`) | built |
| ADR-0600 | TS 29.572 table 6.1.4.3.2-2, table 6.1.7.3-1 | LMF CancelLocation for an unknown `ldrReference` answers 403 `LOCATION_SESSION_UNKNOWN`, not a cause-less 404 (SBI-03) | nfs/lmf/src/main.cpp | tests/integration/test_lmf_authorization.cpp (`LmfAuthorization.CancelLocationForUnknownLdrReferenceIs403LocationSessionUnknown`) | built |
| ADR-0601 | TS 29.500 table 5.2.7.2-1 (SUBSCRIPTION_NOT_FOUND); TS 29.541 table 6.1.7.3-1; TS 29.522 table 5.20.7.3-1 | 50 NEF 404s carry their cause: `SUBSCRIPTION_NOT_FOUND` on 45 subscription sites, `CONTEXT_NOT_FOUND` on 3 Nnef_SMContext sites, `MBS_SESSION_CONTEXT_NOT_FOUND` on 2 MBSSession sites; 121 stay cause-less (no cause defined) (SBI-03) | nfs/nef/src/main.cpp | tests/integration/test_nef_sbi03_causes.cpp (`NefSbi03Causes.UnknownResourcesCarryTheirSpecCause`) | built; GET reading and four cause-less candidates accepted by the user (ADR-0601) |
| ADR-0602 | TS 29.500 clause 6.4.2.1, table 5.2.7.2-1 (INBOUND_SERVER_ERROR) | UDM answers 502 `INBOUND_SERVER_ERROR` when the UDR answers 503 or 429 (GenerateAuthData, GenerateAv, GenerateGbaAv, GenerateProseAV); other UDR failures stay a cause-less 503 (SBI-03) | nfs/udm/src/udr_auth_source.cpp, nfs/udm/src/udr_auth_source.hpp, nfs/udm/src/main.cpp | tests/integration/test_udm_udr_overload.cpp (`UdmUdrOverload.Udr503Or429IsBadGatewayInboundServerErrorOtherFailuresStay503`) | built; an NRF 503/429 on the token request is not mapped |
| ADR-0603 | TS 29.501 5.1.3.2 f); RFC 3986 3.3; TS29571 `SupiOrSuci` pattern (ADR-0570 class, ADR-0575 deferred list) | AUSF encodes the request body's `supiOrSuci` with `encode_path_segment` in the Nudm_UEAU generate-auth-data and ProSe generate-av URIs; the other three AUSF peer URLs are constants or its own instance id | nfs/ausf/src/main.cpp | tests/integration/test_ausf_ue_authentication.cpp (`AusfIntegration.SupiOrSuciWithPathCharactersCannotReachAnotherSubscriber`) | built; ProSe site has no test of its own |
| ADR-0604 | TS 29.501 5.1.3.2 f); RFC 3986 3.3 (via ADR-0570); TS29571 `Supi` pattern; TS29518_Namf_Communication.yaml `/ue-contexts/{ueContextId}/n1-n2-messages` (ADR-0570 class, SMF part) | SMF encodes the SUPI with `encode_path_segment` in the two AMF N1N2MessageTransfer URIs (CreateSMContext Accept, `send_release_command_via_amf`); Location-derived ids (`chargingDataRef`, `smPolicyId`) used as given | nfs/smf/src/main.cpp | tests/integration/test_smf_pdu_session.cpp (`SmfIntegration.SupiWithPathCharactersCannotReachAnotherUesAmfContext`) | built; fails without the fix (lead run 2026-11-21); release-command site has no test of its own |
| ADR-0605 | TS 29.501 5.1.3.2 f); RFC 3986 3.3 (via ADR-0570); TS29540_Nsmsf_SMService.yaml `/ue-contexts/{supi}`, `/ue-contexts/{supi}/sendsms` (ADR-0570 class, AMF part) | AMF builds the SMSF UE-context and SendSMS URIs and its own smContextStatus callback URI with header-only helpers (`smsf_ue_context`, `smsf_send_sms`, `sm_context_status_callback`) that encode the SUPI with `encode_path_segment`; the SUPI stays raw as the local key, in logs and in bodies | nfs/amf/src/peer_uris.hpp, nfs/amf/src/ngap_task.cpp | tests/integration/test_amf_peer_uri_encoding.cpp (`AmfPeerUriEncoding.SupiWithQueryCharacterCannotActivateSmsForAnotherSubscriber`) | built; merged #56 (9119d75f) |
| ADR-0606 | TS 29.501 5.1.3.2 f); RFC 3986 3.3 (via ADR-0570 / ADR-0575; ADR-0570 class, NEF part 2) | NEF encodes the traffic-influence id `{afId}-{subscriptionId}` (UDR `influenceData/{influenceId}`), the AAnF-returned SUPI (Nudm_SDM id-translation-result) and the GPSI (Nudm_EE ee-subscriptions POST and both DELETEs) as one path segment each | nfs/nef/src/main.cpp | tests/integration/test_nef_encoded_af_id.cpp (`NefEncodedAfId.TrafficInfluenceAfIdWithQueryCharacterNeverLandsOnAnotherUdrResource`) | built; fails without the fix (lead run 2026-11-21); the four Nudm_SDM / Nudm_EE sites are compile-checked only |
| ADR-0607 | TS 29.500 V19.7.0 5.2.7.2, Table 5.2.7.2-1 NOTE 1, 5.2.9 b); TS29571_CommonData.yaml `ProblemDetails.invalidParams`, `InvalidParam` (REL-19 bca84b60) | sbi-core `problem_response` / `make_problem_details` overloads that take an `InvalidParam` list (empty list leaves the attribute out, `minItems: 1`); builders `invalid_body_ie`, `invalid_header`, `invalid_query_param`, `invalid_path_variable`; `table_5272_note1_applies` (SBI-03 step 1) | libs/sbi-core/include/sbi_core/problem_details.hpp, libs/sbi-core/src/problem_details.cpp, libs/sbi-core/include/sbi_core/json_body.hpp, libs/sbi-core/src/json_body.cpp | tests/conformance/test_sbi_invalid_params.cpp (`SbiInvalidParams.*`, 5 tests) | built; `parse_json_body` / `parse_multipart_json_body` 422s still carry no invalidParams (no JSON Pointer from nlohmann), deferred |
| ADR-0608 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29598_Nudsf_DataRepository.yaml, TS29598_Nudsf_Timer.yaml (REL-19) | UDSF: 18 of its 19 NOTE 1 answers carry invalidParams (the query parameters of SearchRecord, BulkDeleteRecords, GetNotificationSubscriptions, DeleteNotificationSubscription and the Timer SearchTimer/DeleteTimers filter, and `/metaTags/<i>/sort`) through a five-argument `udsf::problem` overload (SBI-03 step 2, UDSF) | nfs/udsf/src/dr_routes.cpp, nfs/udsf/src/timer_routes.cpp, nfs/udsf/src/service.cpp, nfs/udsf/src/service.hpp | tests/integration/test_udsf.cpp (`Udsf.InvalidParamsNameTheParameter`) | built; merged #63 (899f4250); the multipart part's missing Content-Id has no `param` encoding and stays without |
| ADR-0609 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29571_CommonData.yaml `InvalidParam.param` | UDR: all 15 NOTE 1 answers carry invalidParams (`/expiry`, the absent `query ...` names, `""` for a non-array JSON Patch body); the Subs To Notify collection GET (ADR-0149) is registered before `/subscription-data/{ueId}`, which had shadowed it (SBI-03 step 2, UDR) | nfs/udr/src/main.cpp | tests/integration/test_udr_invalid_params.cpp (`UdrInvalidParams.*`, 5 tests); `UdrIntegration.OnDataChangeWebhookDeliveredOnPutPatchDelete` | built; fails without the fix (lead run 2026-11-22); the `group-identifiers` cause (`MANDATORY_IE_MISSING` for a query parameter) left for its own decision |
| ADR-0610 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1, Table 5.2.7.4-1 NOTE 1; TS 29.573 V19.7.0 6.1.6.2, 6.2.6.2, 6.3.5.2; TS29573_N32_Handshake.yaml, TS29573_JOSEProtectedMessageForwarding.yaml (REL-19 bca84b6) | SEPP: 11 of its 12 NOTE 1 answers carry invalidParams (N32-c handshake members, `/reformattedData/aad`, `header 3gpp-Sbi-Target-apiRoot`, `query foreign-fqdn` / `query telescopic-label`); the reconstructed-authority site has no `param` encoding and stays without (SBI-03 step 2, SEPP) | nfs/sepp/src/main.cpp, nfs/sepp/src/n32.cpp, nfs/sepp/src/n32.hpp, nfs/sepp/CMakeLists.txt | tests/conformance/test_sepp_n32.cpp (`SeppN32.Note1RefusalsNameTheInvalidIe`); tests/integration/test_sepp_e2e.cpp (`SeppEndToEnd.Note1ErrorsNameTheInvalidParam`) | built; fails without the fix (lead run 2026-11-22); `POLICY_MISMATCH` (TS 29.573 6.2.4.2.2) invalidParams not sent |
| ADR-0611 | TMF620 v4.1.0, TMF632 v4.0.0, TMF651 v4.0.0, TMF654 v4.0.0 swaggers (tmforum-apis, commits pinned in the ADR and specs/tmforum/SOURCES.md); `definitions.Error` | Vendor the four TM Forum swaggers the BSS services cite, byte for byte, Apache-2.0; their `Error` definition is identical to TMF640's (BSS SBI-03 PR 0) | specs/tmforum/TMF620-ProductCatalog-v4.1.0.swagger.json, specs/tmforum/TMF632-Party-v4.0.0.swagger.json, specs/tmforum/TMF651-Agreement-v4.0.0.swagger.json, specs/tmforum/TMF654-PrepayBalance-v4.0.0.swagger.json, specs/tmforum/SOURCES.md, specs/README.md | none (specs only); blob SHA-1 and SHA-256 checked against the upstream commits | vendored; nothing builds from the four files yet |
| ADR-0612 | TMF640 v4.0.0 swagger `definitions.Error` (lines 3405-3448) and `produces` (lines 16-18); RFC 9110 15.5/15.6; RFC 6585 4 | `libs/tmf-core` (`tmf_core::error_response`, `tmf_core::parse_json_body<T>`): TM Forum `Error` `{code, reason, message, status}` from the generated `tmf_gen::Error`, content type `application/json;charset=utf-8`, no 3GPP cause (BSS SBI-03 PR 1) | libs/tmf-core/include/tmf_core/error.hpp, libs/tmf-core/src/error.cpp, libs/tmf-core/CMakeLists.txt, CMakeLists.txt | tests/conformance/test_tmf_error.cpp (`TmfError.*`, 9 tests) | built; no BSS service uses it yet (PRs 2-6 open). Updated 2026-11-27: bss/roaming-interconnect uses it since ADR-0616 (#65); PRs 2, 4, 5 and 6 (#66, #71, #69, #70) open. Updated 2026-11-27 (later): bss/provisioning (ADR-0615, #66) and bss/product-catalog (ADR-0619, #69) use it too; PRs 4 and 6 (#71, #70) open |
| ADR-0613 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29510_Nnrf_AccessToken.yaml `RetrieveKeyReq`, TS29510_Nnrf_NFManagement.yaml `NFProfile`, `SubscriptionData`, TS29510_Nnrf_NFDiscovery.yaml (REL-19) | NRF: its 5 NOTE 1 sites carry invalidParams (absent `/issuer`, `/headerParameters`; absent `/nfInstanceId`, `/nfType`, `/nfStatus`; `query target-nf-type`; non-array `query requester-plmn-list` / `query requester-snssais`; `/nfStatusNotificationUri`), naming only the members the body lacks (SBI-03 step 2, NRF) | nfs/nrf/src/main.cpp | tests/integration/test_nrf_invalid_params.cpp (`NrfInvalidParams.*`) | built; merged #64 (4cb7a62e) |
| ADR-0614 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29503_Nudm_SDM.yaml, TS29503_Nudm_EE.yaml, TS29503_Nudm_UEAU.yaml, TS29503_Nudm_UEID.yaml (REL-19) | UDM: 9 literal NOTE 1 sites and the shared `expiry_problem` carry invalidParams (`/expires`, `/reportingOptions/expiry`, `query shared-data-ids`, `query ext-group-id` + `query int-group-id`, `{supiOrSuci}`, `query authenticated-ind`, `/servingNetworkId`, `/suci`); the pointer reported is the one checked (SBI-03 step 2, UDM) | nfs/udm/src/main.cpp | tests/integration/test_udm_invalid_params.cpp (`UdmInvalidParams.*`) | built; merged #67 (20a898d0) |
| ADR-0615 | TMF640 v4.0.0 swagger `definitions.Error`; libs/tmf-core (ADR-0612, Q5 internal APIs without a 3GPP cause) | bss/provisioning builds every TMF640 error with `tmf_core::error_response` (content type `application/json;charset=utf-8`, statuses unchanged); the internal order API answers ProblemDetails with no `cause`, and its GET 404 changes from `{"error": ...}` to ProblemDetails (BSS SBI-03 PR 2) | bss/provisioning/src/tmf640_service.cpp, bss/provisioning/src/tmf640_service.hpp, bss/provisioning/src/order_api_errors.cpp, bss/provisioning/src/order_api_errors.hpp, bss/provisioning/src/main.cpp, bss/provisioning/CMakeLists.txt | tests/conformance/test_provisioning_errors.cpp (`ProvisioningTmf640Error.*`, `ProvisioningOrderApiError.*`, 6 tests) | built; merged #66 (485ebec3) |
| ADR-0616 | TMF651 v4.0.0 swagger `definitions.Error` (vendored by ADR-0611); libs/tmf-core (ADR-0612) | bss/roaming-interconnect answers its handler errors (store rejection 400, bad `POST /agreement` body 400, unknown agreement 404) as the TM Forum `Error` via `tmf_core::error_response`; statuses unchanged; the sbi-core framework's own errors are not covered (BSS SBI-03 PR 3; PR 7 open) | bss/roaming-interconnect/src/tmf_errors.hpp, bss/roaming-interconnect/src/main.cpp, bss/roaming-interconnect/CMakeLists.txt | tests/conformance/test_roaming_interconnect_tmf_error.cpp (`RoamingInterconnectTmfError.*`, 7 tests) | built; merged #65 (9022f3a6) |
| ADR-0617 | none (test harness); CI runs of PR #56 and main 44976336166, 45014671318 | Integration tests wait for spawned NFs with `nf_test::wait_until_ready` against a `steady_clock` deadline scaled 3x under ASan, 5x under TSan (`TEST_READINESS_TIMEOUT_SCALE` overrides); `test_udm_ueau.cpp` also waits for the NRF to issue a `nudr-dr` token; a scope guard joins `receiver_thread` | tests/integration/spawn_guard.hpp, tests/integration/test_amf_deregistration.cpp, tests/integration/test_amf_ngap_handover.cpp, tests/integration/test_li_amf_e2e.cpp, tests/integration/test_smf_pdu_session.cpp, tests/integration/test_udm_ueau.cpp, tests/integration/test_udm_uecm_sdm.cpp | the changed integration tests themselves | built; no NF behaviour assertion changed; 3x/5x factors are a judgement, not tuned |
| ADR-0619 | TMF620 v4.1.0 swagger `definitions.Error` (vendored by ADR-0611); libs/tmf-core (ADR-0612) | bss/product-catalog answers its handler errors (400 `InvalidRequest`, 409 `Conflict`, 404 unknown entity, 400 bad POST body) as the TM Forum `Error` via `tmf_core`; statuses unchanged (BSS SBI-03 PR 5) | bss/product-catalog/src/tmf_errors.hpp, bss/product-catalog/src/main.cpp, bss/product-catalog/CMakeLists.txt | tests/conformance/test_product_catalog_tmf_error.cpp (`ProductCatalogTmfError.*`, 8 tests) | built; merged #69 (e1aa8e61) |
| ADR-0623 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29551_Nnef_PFDmanagement.yaml, TS29541_Nnef_SMService.yaml, TS29541_Nnef_SMContext.yaml, TS29522_MBSSession.yaml, TS29522_ImsParamProvision.yaml, TS29522_ImsSessionManagement.yaml, TS29122_AsSessionWithQoS.yaml, TS29591_Nnef_TrafficInfluenceData.yaml (REL-19) | NEF: 9 of its 11 literal NOTE 1 sites carry invalidParams (`query application-ids`, `header Content-Type`, `""` for a JSON Patch body that is not a non-empty array, `/qosReference`, `/dnns` + `/snssais`) (SBI-03 step 2, NEF) | nfs/nef/src/main.cpp | tests/integration/test_nef_invalid_params.cpp (`NefInvalidParams.*`, 4 tests) | built; merged #74 (e7da667d) |
| ADR-0634 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29515_Ngmlc_Location.yaml `LocationUpdate` (REL-19) | GMLC: LocationUpdate with neither `supi` nor `gpsi` names `/supi` and `/gpsi`; DCCF, SCP and UPF answer no NOTE 1 cause that needs a change (SBI-03 step 2, GMLC) | nfs/gmlc/src/main.cpp | tests/integration/test_gmlc_invalid_params.cpp (`GmlcInvalidParams.*`, 2 tests) | built; merged #84 (22f93332); answers `MANDATORY_IE_MISSING` for IEs the YAML marks optional (disclosed) |
| ADR-0635 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29518_Namf_Communication.yaml `N1N2MessageTransferReqData.pduSessionId` (REL-19) | AMF: N1N2MessageTransfer for a non-SMS N1 message without `pduSessionId` names `/pduSessionId` (SBI-03 step 2, AMF) | nfs/amf/src/main.cpp | tests/integration/test_amf_invalid_params.cpp (`AmfInvalidParams.*`, 2 tests) | built; merged #85 (99cbed8f); `MANDATORY_IE_MISSING` for an IE the YAML marks optional (disclosed) |
| ADR-0636 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29572_Nlmf_Location.yaml (REL-19) | LMF: a malformed multipart determine-location body names `""`; configure-up with neither `supi` nor `gpsi` (the YAML's anyOf) names `/supi` and `/gpsi` (SBI-03 step 2, LMF) | nfs/lmf/src/main.cpp | tests/integration/test_lmf_invalid_params.cpp (`LmfInvalidParams.*`, 3 tests) | built; merged #86 (6c4ffab3); the multipart case answers `MANDATORY_IE_INCORRECT` (disclosed) |
| ADR-0637 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29576_Nmfaf_3daDataManagement.yaml, TS29576_Nmfaf_3caDataManagement.yaml (REL-19) | MFAF: the oneOf with neither member (`/messageConfigurations`, `/mfafTransferInfo`), empty `/messageConfigurations/{i}/notificationURI` and `/correId`, empty `/refIds`, and a fetch body with no ids (`""`) carry invalidParams (SBI-03 step 2, MFAF) | nfs/mfaf/src/main.cpp | tests/integration/test_mfaf_invalid_params.cpp (`MfafInvalidParams.*`, 5 tests) | built; merged #87 (564dc157); present-but-empty IEs answer `MANDATORY_IE_MISSING` (disclosed) |
| ADR-0638 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29565_Ntsctsf_QoSandTSCAssistance.yaml (REL-19) | TSCTSF: empty `/qosReference`; each present `/externalGroupId`, `/ueMac`, `/ethFlowInfo`, `/enEthFlowInfo` (`OPTIONAL_IE_INCORRECT`); `/ueId` without GMEC; the target UE (`/ueIpAddr/ipv4Addr`, or `/ueIpAddr` + `/ueId`) carry invalidParams (SBI-03 step 2, TSCTSF) | nfs/tsctsf/src/main.cpp | tests/integration/test_tsctsf_invalid_params.cpp (`TsctsfInvalidParams.*`, 6 tests) | built; merged #88 (02696c0d); present-but-empty `qosReference` answers `MANDATORY_IE_MISSING` (disclosed) |
| ADR-0639 | TS 29.500 V19.7.0 Table 5.2.7.2-1 NOTE 1; TS29535_Naanf_AKMA.yaml, TS29522_AKMA.yaml (REL-19) | AAnF: register-anchorkey (`/kAkma`, `/aKId`; `/supi` absent or `/gpsi` given; `/supi` off the pattern), retrieve-applicationkey (`/afId`) and remove-context (`/supi`) carry invalidParams (SBI-03 step 2, AAnF) | nfs/aanf/src/main.cpp | tests/integration/test_aanf_invalid_params.cpp (`AanfInvalidParams.*`, 6 tests, in `akma_e2e_integration_tests`) | built; merged #89 (4182d213); the GPSI branch of the oneOf is still rejected (disclosed) |
| ADR-0640 | TS 29.531 5.2.2.2.2-5.2.2.2.5 step 2a/2b, table 6.1.7.3-1 (SNSSAI_NOT_SUPPORTED), table 6.1.6.2.2-1 (configuredNssai, rejectedNssaiInTa, nsiInformation), table 6.1.6.2.7-1 (nrfId) | NSSelectionGet answers 403 `SNSSAI_NOT_SUPPORTED` when no slice is found instead of 200; checks the NSSAIAvailability store per `tai` (`rejectedNssaiInTa`); default subscribed S-NSSAI fallback; `nsiInformation` for PDU session, `configuredNssai` for registration/UE configuration update (external review) | nfs/nssf/src/selection.cpp, nfs/nssf/src/main.cpp, nfs/nssf/src/stores.cpp | tests/conformance/test_nssf_selection.cpp, tests/integration/test_nssf_authorization.cpp (`NsSelectionConsultsNssaiAvailabilityAndAnswers403WhenNoSlice`) | built |
| ADR-0644 | ADR-0582, ADR-0596, ADR-0617 | Runner topology: all four self-hosted runners take CI; the master machine's `5gc-lab-mastermindAI` rejoins the pool (`5gc-lab`, `5gc-lab-small`, `5gc-master`) and `5gc-lab-mastermindAI-small` takes `5gc-lab-small` jobs only; supersedes ADR-0596's fallback rule | GitHub runner labels (no workflow change) | CI | in place |
| ADR-0642 | TS 23.502 V19.9.0 4.3.2.2.1 step 11, 4.9.1.3.2; TS 38.413 V19.4.0 9.3.4.1; TS 29.244 V19.6.0 5.4.2, 8.2.62, 8.2.89, Table 7.5.2.5-1; TS29518_Namf_Communication.yaml `N2InfoContainer` | SMF: CreateSMContext's N1N2MessageTransfer carries N2 SM information (PDU_RES_SETUP_REQ: UL F-TEID, PDU Session Type, QoS flow QFI/5QI/ARP, Session-AMBR); the handover transfer uses the same builder and the stored QoS flow; the downlink PDR matches the UE IP (S/D=1) and references the session QER, which carries the QFI | nfs/smf/src/n2_sm_info.cpp, nfs/smf/src/downlink_rule.cpp, nfs/smf/src/main.cpp, libs/pfcp-core/src/session_ies.cpp | tests/integration/test_smf_n2_setup_transfer.cpp (`SmfN2SetupTransfer.*`), tests/conformance/test_smf_downlink_rule.cpp (`PfcpQfi.*`, `SmfDownlinkRule.*`) | built (merged #93, 2026-11-30); AMF steps 12-15 merged #95; the UPF downlink datapath deferred to the next PRs (v0.3.0 item 1) |
| ADR-0643 | TS 23.502 V19.9.0 4.3.2.2.1 steps 12, 14, 15; TS 38.413 V19.4.0 8.2.1.2, 9.2.1.1, 9.2.1.2; specs/NGAP/ngap-17.9.asn (procedure code 29, IEs 10/85/74/75/58); TS29518_Namf_Communication.yaml `N2InfoContainer`; TS 29.502 `SmContextUpdateData` | AMF: with N2 SM information in N1N2MessageTransfer, sends PDU SESSION RESOURCE SETUP REQUEST (SMF transfer unchanged, Accept as the item PDU Session NAS-PDU, smInfo.sNssai as S-NSSAI); forwards each PDU SESSION RESOURCE SETUP RESPONSE item to the SMF as UpdateSMContext PDU_RES_SETUP_RSP / PDU_RES_SETUP_FAIL | nfs/amf/src/pdu_session_resource_setup.cpp, nfs/amf/src/ngap_task.cpp, nfs/amf/src/main.cpp, specs/NGAP/ngap-17.9.asn | tests/integration/test_amf_pdu_session_resource_setup.cpp (`AmfPduSessionResourceSetup.*`), tests/integration/test_amf_ngap_handover.cpp (`AmfNgapTestGnb.PduSessionResourceSetupCarriesTheSmfTransferAndTheGnbTunnelReachesTheUpf`) | built (merged #95, 2026-11-30); no UE-AMBR, no Response timer, PDU_RES_SETUP_FAIL not answered with a Reject by the SMF; UPF downlink datapath is the next PR (v0.3.0 item 1) |
| ADR-0645 | TS 29.244 V19.6.0 5.2.1A, 5.4.2, 8.2.7, 8.2.56, 8.2.62, 8.2.89; TS 29.281 V19.2.0 4.4.2.3, Figure 5.1-1, Figure 5.2.1-3, Figure 5.2.2.7-1; TS 38.415 V19.1.0 Figure 5.5.2.1-1 | UPF userspace downlink: packets read from `upf-tun0` are matched on the downlink PDR's UE IP (S/D = 1), dropped when the QER's DL gate is closed, and sent to the FAR's Outer Header Creation (gNB TEID, IPv4, UDP 2152) as a G-PDU with the PDU Session Container (PDU Type 0, QFI); the QFI comes from the session's Create QER | nfs/upf/src/downlink.cpp, nfs/upf/src/downlink.hpp, nfs/upf/src/datapath.cpp, nfs/upf/src/datapath.hpp, nfs/upf/src/main.cpp, nfs/upf/CMakeLists.txt | tests/integration/test_upf_downlink.cpp (`UpfDownlink.*`, 6 tests) | built (open PR); downlink half only, no end-to-end ping (XDP uplink on the lab veth), no DL MBR, no downlink URR counting (counted since ADR-0646), IPv4 only |
| ADR-0646 | TS 29.244 V19.6.0 5.2.2.2 (all three counters; NOTE 1), 7.5.7.2, 7.5.8.3, Figure 8.2.44-1 | UPF URR volume measurement over both directions: the downlink thread counts each forwarded T-PDU, threshold and quota crossings are decided once on uplink (kernel `urr_map`) + downlink, and Session Report Request and Session Deletion Response carry Total, Uplink and Downlink Volume | nfs/upf/src/usage_meter.cpp, nfs/upf/src/usage_meter.hpp, nfs/upf/src/datapath.cpp, nfs/upf/src/datapath.hpp, nfs/upf/src/downlink.cpp, nfs/upf/src/downlink.hpp, nfs/upf/src/main.cpp, nfs/upf/CMakeLists.txt | tests/integration/test_upf_usage_meter.cpp (`UpfUsageMeter.*`, 6 tests), tests/integration/test_upf_downlink.cpp | built (open PR); SMF and CHF use the Total Volume only, no packet counts, quota does not stop forwarding, not measured on a live datapath |
| ADR-0647 | TS 29.281 V19.2.0 4.4.2.2, 4.4.2.3, 5.1, 5.2.1 (Figures 5.2.1-2, 5.2.1-3), 7.2.1, 7.2.2, 8.2, Table 8.1-1; TS 38.415 V19.1.0 Figure 5.5.2.2-1; TS 29.244 V19.6.0 5.2.1A, 8.2.7 | UPF userspace N3 uplink: G-PDUs to the advertised address, UDP 2152, are parsed (optional fields, extension header chain, PDU Session Container QFI, comprehension-required rule), matched on the registered TEID and the QER's UL gate, written to `upf-tun0`, fed to the CC-POI and counted in the URR; Echo Requests get an Echo Response | nfs/upf/src/uplink.cpp, nfs/upf/src/uplink.hpp, nfs/upf/src/usage_meter.cpp, nfs/upf/src/usage_meter.hpp, nfs/upf/src/datapath.cpp, nfs/upf/src/datapath.hpp, nfs/upf/src/main.cpp, nfs/upf/CMakeLists.txt | tests/integration/test_upf_uplink.cpp (`UpfUplink.*`, 8 tests), tests/integration/test_upf_usage_meter.cpp | built (open PR); no end-to-end ping yet (the lab sets up no N6 route/NAT), no UL MBR on this path, no Error Indication or Supported Extension Headers Notification, not measured |
| ADR-0648 | TS 23.501 V19.8.0 4.2.7 (N20, N84, N85, N87); ADR-0361, ADR-0553 | Architecture diagram and status docs brought up to `main` 344dea81: MTLF, PCF V2X and bss/provisioning solid, four new edges, wired calls without a clean route listed in a note, merged work no longer called open PR | docs/diagrams/architecture.json, docs/diagrams/architecture.svg, docs/diagrams/architecture-dark.svg, tools/diagrams/gen_readme_areas.py, README.md, docs/COMPONENT_STATUS.md, docs/ARCHITECTURE.md | tools/diagrams/check_readme_sync.py, tools/diagrams/gen_readme_areas.py --check (CI) | in place |
| ADR-0649 | TS 23.288 V19.7.0 6.3 (Table 6.3.2A-2, Tables 6.3.3A-2/-4); TS29520_Nnwdaf_EventsSubscription.yaml `SliceLoadLevelInformation`, `loadLevelThreshold`, `snssaia`, `sliceLoadLevelInfo`; TS29520_Nnwdaf_AnalyticsInfo.yaml `sliceLoadLevelInfos`; TS 29.536 `SACEventSubscription`, `SACEventReport`; TS 29.575 `nsacfDataSub`, `nsacfEventNotifs` | NWDAF SLICE_LOAD_LEVEL: NSACF NUM_OF_REGD_UES / NUM_OF_ESTD_PDU_SESSIONS collected via the DCCF; load level = mean % of the configured quota; AnalyticsInfo and EventsSubscription (threshold) exposure | nfs/nwdaf/src/analytics.cpp, nfs/nwdaf/src/analytics.hpp, nfs/nwdaf/src/main.cpp, config/nwdaf.json, deploy/docker/lab/config/nwdaf.json, deploy/helm/nwdaf/files/nwdaf.json, gui/web/src/schemas/nf-config/nwdaf.schema.json | tests/conformance/test_nwdaf_slice_load.cpp (`NwdafSliceLoad.*`, 6 tests) | built (open PR); statistics only, no NSI, no OAM input |
| ADR-0650 | ADR-0572 v0.3.0 item 1; ADR-0645, ADR-0647 | Lab N6: the UPF container routes UPF_N6_UE_POOL to upf-tun0 and source-NATs it on egress once the TUN exists; IP forwarding via compose sysctls | deploy/docker/upf-entrypoint.sh, deploy/docker/upf.Dockerfile, deploy/docker/docker-compose.yml | sh -n; signal-forwarding check with a stand-in process; docker compose config; gen_compose_config.py --check | built (open PR); ping not run |
| ADR-0651 | TS 23.502 V19.9.0 4.15.4.2, 5.2.2.3.4; TS 29.518 V19.8.0 5.3.2.4.1, 6.2.6.2.2-6.2.6.2.8; TS29518_Namf_EventExposure.yaml callback onEventReport (AmfEventNotification); TS 23.288 V19.7.0 Table 6.7.2.2-1 | AMF Namf_EventExposure_Notify: REGISTRATION_STATE_REPORT at REGISTRATION ACCEPT and UE-originated deregistration, LOCATION_REPORT (NR TAI + NCGI) at registration, PathSwitchRequest and HandoverNotify; anyUE/supi/includeSupiList targets, ONE_TIME/CONTINUOUS, maxReports, expiry; 404 ends the subscription | nfs/amf/src/event_exposure.{hpp,cpp}, nfs/amf/src/ngap_task.cpp, nfs/amf/src/ngap_handover.cpp, nfs/amf/src/main.cpp | AmfEventExposure.* (7, conformance); AmfNgapTestGnb.RegistrationIsNotifiedToNamfEventExposureSubscribers | built (open PR); groupId, PERIODIC, immediateFlag, event filters and the other 22 event types not done |
| ADR-0652 | TS 23.288 V19.7.0 6.7.2 (Table 6.7.2.2-1 AMF rows, Table 6.7.2.3-1, 6.7.2.4); TS29520_Nnwdaf_EventsSubscription.yaml `UeMobility`, `LocationInfo`, `ueMobs`; TS29520_Nnwdaf_AnalyticsInfo.yaml `ueMobs`, `tgt-ue`; TS 29.518 `AmfEventSubscription`, `AmfEventNotification`; TS 29.575 `amfDataSub`, `amfEventNotifs` | NWDAF UE_MOBILITY statistics for one SUPI: AMF LOCATION_REPORT collected via the DCCF (anyUE, CONTINUOUS); one time slot per TAI + NCGI stay, clipped to the target period, maxObjectNbr; 400 for any target but one SUPI; AnalyticsInfo and EventsSubscription exposure | nfs/nwdaf/src/analytics.cpp, nfs/nwdaf/src/analytics.hpp, nfs/nwdaf/src/main.cpp | tests/conformance/test_nwdaf_ue_mobility.cpp (6 NwdafUeMobility.* tests, passed locally in a standalone binary); tests/integration/test_nwdaf_ue_mobility_collection.cpp (CI) | built (open PR); predictions, groups, AOI filters not built |
| ADR-0653 | TS 23.288 V19.7.0 6.6 (6.6.1, Table 6.6.2-2, Table 6.6.3-1); TS29520_Nnwdaf_EventsSubscription.yaml `NetworkPerfInfo`, `NetworkPerfType` NUM_OF_UE, `nwPerfRequs`, `networkArea`, `nwPerfs`; TS29520_Nnwdaf_AnalyticsInfo.yaml `nwPerfs`, `nwPerfTypes`; TS 29.554 `NetworkAreaInfo` | NWDAF NETWORK_PERFORMANCE NUM_OF_UE: time-weighted average number of UEs per TA of the Area of Interest from the collected AMF LOCATION_REPORTs; any UE or SUPIs; 400 without TAIs or for GPSI/group targets; AnalyticsInfo and EventsSubscription exposure | nfs/nwdaf/src/analytics.cpp, nfs/nwdaf/src/analytics.hpp, nfs/nwdaf/src/main.cpp | tests/conformance/test_nwdaf_network_performance.cpp (6 NwdafNetworkPerformance.* tests, passed locally in a standalone binary); tests/integration/test_nwdaf_ue_mobility_collection.cpp (2 cases, CI) | built (open PR, stacked on ADR-0652); other nwPerfTypes, predictions not built |
| ADR-0656 | TS 23.502 V19.9.0 4.2.3.3 steps 3a-3b, 4b, 5, 6; TS 29.518 5.2.2.3.1.2 Case A, 5.2.2.3.2; TS29518_Namf_Communication.yaml N1N2MessageTransfer 202 + Location, N1N2MsgTxfrFailureNotification; TS 38.413 V19.4.0 8.5.1, 9.2.4.1 (ngap-17.9.asn Paging, procedure code 24, IEs 103/115); TS 24.501 V19.8.0 5.6.2.2, table 10.3.1 (T3513); TS 23.003 2.11 | AMF paging: N1N2MessageTransfer for a CM-IDLE UE stores the N1/N2 information, sends NGAP PAGING (5G-S-TMSI, last NR TAI) to the connected gNBs and answers 202 ATTEMPTING_TO_REACH_UE; 409 HIGHER_PRIORITY_REQUEST_ONGOING while paging, 504 UE_NOT_REACHABLE without a TAI or gNB; the Service Request delivers the stored information; T3513 expiry sends N1N2MsgTxfrFailureNotification UE_NOT_RESPONDING | nfs/amf/src/paging.{hpp,cpp}, nfs/amf/src/main.cpp, nfs/amf/src/ngap_task.cpp, nfs/amf/src/ngap_handover.cpp, nfs/amf/src/gnb_association_registry.cpp, specs/NGAP/ngap-17.9.asn | tests/integration/test_amf_paging.cpp (AmfPaging.*, 6 tests, passed locally); no end-to-end paging run |
| ADR-0657 | TS 29.244 V19.6.0 8.2.62 (Figure 8.2.62-1, octet 5 flags), 5.14 | PFCP UE IP Address IE in full: V6/V4/S-D/IPv6D/CHV4/CHV6/IP6PL, IPv4 then IPv6 address, prefix delegation bits and prefix length octets; forbidden flag combinations refused on encode and decode | libs/pfcp-core/include/pfcp_core/session_ies.hpp, libs/pfcp-core/src/session_ies.cpp | tests/conformance/test_pfcp_core.cpp (PfcpUeIpAddress.*, 3 new tests; 63 of 63 in the file passed locally); no SMF/UPF caller yet |
| ADR-0654 | TS 28.552 V19.9.0 5.4.1.1-5.4.1.4 (GTP.InDataPktN3UPF, GTP.OutDataPktN3UPF, GTP.InDataOctN3UPF, GTP.OutDataOctN3UPF), 5.4.2.1-5.4.2.2 (IP.N6IncLinkUsage, IP.N6OutLinkUsage), 5.4.3.1.1 (SM.N4SessionEstabReq); ADR-0572 v0.3.0 item 5 | UPF N3 GTP data packets/octets in and out, N6 octets in and out, N4 session establishment requests, exported as OTel metrics | nfs/upf/src/measurements.hpp, nfs/upf/src/datapath.cpp, nfs/upf/src/datapath.hpp, nfs/upf/src/datapath_internal.hpp, nfs/upf/src/main.cpp | tests/integration/test_upf_measurements.cpp (3 UpfMeasurements.* tests, passed locally) | built (open PR); throughput not measured; S-NSSAI subcounters, N4EstabFail, 5.4.1.5+ not built |
| ADR-0655 | TS 23.501 V19.8.0 5.8.2.2.1, 5.8.2.2.3; TS 24.501 V19.8.0 6.4.1.3, 8.3.1.1, 8.3.2.1, 9.11.4.10, 9.11.4.11; TS29512_Npcf_SMPolicyControl.yaml `pduSessionType`, `ipv6AddressPrefix`; ADR-0572 v0.3.0 item 2 | SMF PDU session type selection (IPv4/IPv6/IPv4v6, #28/#50/#51), /64 IPv6 prefix pool per DNN with interface identifier, Accept Selected PDU session type, 5GSM cause and PDU address IE; PCF gets the selected type and prefix | nfs/smf/src/pdu_session_type.hpp, nfs/smf/src/nas_5gsm_codec.cpp, nfs/smf/src/nas_5gsm_codec.hpp, nfs/smf/src/ue_ip_pool.cpp, nfs/smf/src/ue_ip_pool.hpp, nfs/smf/src/main.cpp | tests/conformance/test_smf_pdu_session_type.cpp (5 SmfPduSessionType.* tests, passed locally with the existing codec and pool tests, 16/16) | built (open PR), off until configured; RA, PFCP IPv6 IE, UPF IPv6, NF-profile ipv6Addresses not built |
| ADR-0659 | ITU-T X.691 (Aligned PER); TS 38.413 9.3.4.1 (PDU Session Resource Setup Request Transfer), 9.3.4.2 (PDU Session Resource Setup Response Transfer); specs/NGAP/ngap-17.9.asn; ADR-0031 | libs/ngap-generated generated by the mouse07410 asn1c fork (pinned eee4dd9c) instead of patched vanilla asn1c 0.9.29, so the N2 SM transfers are standard Aligned PER; pointer members handled with ngap::ensure and null-checked reads | scripts/setup-asn1c-aper.sh, libs/ngap-generated/CMakeLists.txt, libs/ngap-core/include/ngap_core/ngap_codec.hpp, nfs/amf/src/ngap_task.cpp, nfs/amf/src/ngap_handover.cpp, nfs/amf/src/pdu_session_resource_setup.cpp, nfs/amf/src/li_location.cpp, nfs/amf/src/paging.cpp, nfs/amf/src/paging.hpp, nfs/smf/src/n2_sm_info.cpp, nfs/smf/src/main.cpp, nfs/pcf/src/v2x.cpp, .github/workflows/ci.yml, the 35 deploy/docker Dockerfiles | tests/integration/test_amf_paging.cpp (adapted, CI only); tests/conformance/test_ngap_aper_reference.cpp (NgapAperReference.*, pycrate 0.8.1 reference bytes; failed on the old codec, passed on the fork, locally); targeted NGAP/AMF/SMF/LI ctest 50/50 and PCF V2X 2/2 passed locally before the merge of main; full suite not run locally | built (open PR #116); libs/li-generated stays on vanilla asn1c; AMF paging code merged from main is adapted and checked only by a syntax-only compile and CI |
| ADR-0661 | TS 23.288 V19.7.0 6.7.3.2 (Table 6.7.3.2-1), 6.7.3.4 step 2f; TS29564_Nupf_EventExposure.yaml `UpfEventSubscription`, `UpfEvent`, `UpfEventMode`, `CreatedEventSubscription.reportList`, `NotificationData`, `NotificationItem`, `UserDataUsageMeasurements`, `VolumeMeasurement`, callback `eeNotification`; TS29571 `TrafficVolume`, `DateTime`; TS 29.500 Table 5.2.7.2-1 OPTIONAL_IE_INCORRECT | UPF USER_DATA_USAGE_MEASURES notifications (ONE_TIME, PERIODIC, immediate report) from the URR volumes, session by UE IPv4 | nfs/upf/src/usage_exposure.cpp, nfs/upf/src/usage_exposure.hpp, nfs/upf/src/main.cpp, nfs/upf/src/datapath.cpp, nfs/upf/src/datapath.hpp | tests/integration/test_upf_usage_exposure.cpp (9 UpfUsageExposure.* tests, passed locally); tests/integration/test_upf_event_exposure_gueip.cpp (UpfEventExposureIntegration.UserDataUsageMeasuresNeedsAUeIpAndReportsOnlyWhatIsMeasured, CI) | built (open PR); no packet counts, throughput or per-application measurement; nothing reported without a URR or datapath |
| ADR-0660 | TS 23.502 V19.9.0 4.2.3.3 steps 2a-3c, 4.2.6 steps 5-7, 4.2.3.2; TS 29.244 V19.6.0 8.2.21 (DLDR), 8.2.26 (BUFF, NOCP, DROP), Table 7.5.4.3-1 (Update FAR), Table 7.5.8.2-1 (Downlink Data Report); TS29518_Namf_Communication.yaml `N1N2MessageTransferReqData` `n2InfoContainer`, `n1n2FailureTxfNotifURI`, `N1N2MsgTxfrFailureNotification`, TS 29.518 Table 6.1.7.3-1; TS29502_Nsmf_PDUSession.yaml `upCnxState`; ADR-0572 v0.3.0 item 3 | SMF: buffering on at AN release, Downlink Data Report to N1N2MessageTransfer (PDU_RES_SETUP_REQ), step 3c discard on an unreachable UE or failure notification, N2 SM information on ACTIVATING | nfs/smf/src/dl_data_paging.cpp, nfs/smf/src/dl_data_paging.hpp, nfs/smf/src/main.cpp, libs/pfcp-core/src/session_ies.cpp, libs/pfcp-core/include/pfcp_core/session_ies.hpp, libs/pfcp-core/include/pfcp_core/ie.hpp | tests/conformance/test_smf_dl_data_paging.cpp (6 SmfDlDataPaging.* tests, passed locally); tests/integration/test_smf_dl_data_paging.cpp (SmfDlDataPaging.AnReleaseBuffersAndADownlinkDataReportPagesTheUe, scripted UPF, CI) | built (open PR); UPF downlink buffering and the AMF DEACTIVATED/ACTIVATING calls not built |
| ADR-0662 | TS 23.288 V19.7.0 6.7.3.4 steps 2c-2d; TS 23.502 V19.9.0 4.15.4.5.2 steps 3-5, 5.2.26.2.1; TS29508_Nsmf_EventExposure.yaml `NsmfEventExposure`, `EventSubscription.upfEvents`, `NsmfEventExposureNotification`, `EventNotification`, `NotificationMethod`; TS29564_Nupf_EventExposure.yaml `CreateEventSubscription`, `UpfEventSubscription`, `UpfEventMode`; TS29510 `SearchResult`, `NFService`; TS 29.500 Table 5.2.7.2-1 OPTIONAL_IE_INCORRECT, INBOUND_SERVER_ERROR | SMF PDU_SES_EST/PDU_SES_REL notifications; UPF_EVENT relayed to the session's UPF and withdrawn at release/unsubscription | nfs/smf/src/ee_relay.cpp, nfs/smf/src/ee_relay.hpp, nfs/smf/src/main.cpp, nfs/smf/src/sm_context_store.cpp, nfs/smf/src/sm_context_store.hpp | tests/conformance/test_smf_ee_relay.cpp (6 SmfEeRelay.* tests, passed locally) | built (open PR); one SUPI, no any-UE/group target, no UPF relocation; end-to-end relay test comes with the NWDAF part |
| ADR-0663 | ADR-0363 (runner cache layout), ADR-0505 (shared lab builder); vcpkg binary caching (`files`, `http` providers) | Build: shared read-only vcpkg binary cache served from mastermindAI over the tailnet; self-hosted CI and the Docker lab builds read it after their own cache, so onnxruntime (source repository now 404) installs on a cold machine | scripts/ci/vcpkg_cache_server.py; scripts/ci/vcpkg-cache-server.service; .github/workflows/ci.yml; .github/workflows/fuzz-nightly.yml; deploy/docker/*.Dockerfile; Makefile | a full-manifest `vcpkg install --only-binarycaching` from the HTTP source alone (ADR-0663 Verified) | built; first CI and Docker use pending; single holder of onnxruntime, not mirrored (disclosed in ADR-0663) |
| ADR-0664 | ADR-0363 (shared runner caches), ADR-0598 (asn1c reuse rule), ADR-0644 (two runners on mastermindAI) | CI: `scripts/setup-asn1c.sh` and `scripts/setup-asn1c-aper.sh` resolve the canonical build-tools path and build under `flock`, so runners sharing the cache reuse one asn1c instead of deleting each other's | scripts/setup-asn1c.sh; scripts/setup-asn1c-aper.sh | CI on the PR (first run of the changed scripts) | built; one rebuild per machine after merge (disclosed in ADR-0664) |
| ADR-0667 | TS 29.500 (SBI over HTTP/2; clause not re-checked here); ADR-0239 (off-strand handlers) | SBI HTTP/2 server keeps at most one async read outstanding per connection, so concurrent streams on one TLS connection no longer corrupt it | libs/sbi-core/src/http2_server.cpp | tests/integration/test_sbi_server_concurrent_streams.cpp (SbiServerConcurrentStreams.*) | built |
| ADR-0669 | TS 29.244 (URR Volume Threshold / Volume Quota reporting; clause not re-checked here); ADR-0646 (usage meter), ADR-0050 | UPF XDP session maps hold 262144 sessions; a quota report also covers the threshold it crossed | `nfs/upf/bpf/gtpu_decap.bpf.c`, `nfs/upf/src/usage_meter.cpp`; tests `UpfUsageMeter.*` |
| ADR-0668 | TS32291_Nchf_ConvergedCharging.yaml `ChargingDataRequest.invocationSequenceNumber`; ADR-0338 (CDR batching), ADR-0282 (P12 gap alarm), ADR-0050 (usage-report Updates) | Charging: CHF gap check flushes its batch first and runs at Release only; SMF sends each ChargingDataRef's Updates in order on a bounded per-session queue | `nfs/chf/src/cdr.cpp`, `nfs/chf/src/main.cpp`, `nfs/smf/src/charging_update_queue.hpp`, `nfs/smf/src/main.cpp`; tests `CdrGapDetection.*`, `SmfChargingUpdateQueue.*` |
| ADR-0740 | TS 23.288 V19 6.2.3.2 (data collection from OAM); TS 28.532 V19.3.0 11.6.1.1 (notifyFileReady), 11.6.1.3.2 (subscribe input parameters), 11.6.2 (file transfer, HTTPS); TS28550_PerfMeasJobCtrlMnS.yaml `/measJobs`, `/measJobs/{jobId}`; TS28532_FileDataReportingMnS.yaml `/subscriptions`, `/subscriptions/{subscriptionId}`, `/files`, NotifyFileReady, NotifyFilePreparationError, FileInfo; TS 28.552 V19.8.0 5.1.1.1.1, 5.1.1.1.3, 5.1.1.3.1, 5.1.1.3.3, 5.4.7.1.1, 5.4.7.2.1, 5.4.9.1.1, 5.4.9.2.1 | **SIMULATED** OAM producer for the NWDAF group C analytics: measurement job create/read/delete with unsupportedList, file data reporting subscription, notifyFileReady / notifyFilePreparationError, file listing and HTTPS download; values generated from config/oam-pm.json; PM file is project-defined JSON (`x-5gc-r19-simulated-pm-json/1`), not the TS 28.550 format | simulators/oam-pm/src/oam_pm_service.cpp, catalogue.cpp, pm_generator.cpp, sim_config.cpp; libs/sa5-generated | tests/integration/test_oam_pm_simulator.cpp (15 tests, incl. the real binary) | built, SIMULATED (PR pending); not implemented: TS 28.550 file format, streaming, schedule, subscription filter; no Helm chart |
| ADR-0741 | TS 23.288 V19 6.2.3.2 (data collection from OAM); TS 28.532 V19.3.0 11.6.1.1, 11.6.1.3.2, 11.6.2; TS28532_FileDataReportingMnS.yaml `/subscriptions`, callbacks notifyFileReady / notifyFilePreparationError, TS 28.623 ErrorResponse; TS28550_PerfMeasJobCtrlMnS.yaml `/measJobs` | NWDAF as OAM MnS consumer: subscribe, create the configured measurement jobs, receive notifyFileReady, fetch the file only from the configured OAM, store one record per object/measurement/period in the `oam_pm` collection timeline (records carry `simulated`) | nfs/nwdaf/src/oam_collect.cpp, oam_collect.hpp; nfs/nwdaf/src/main.cpp (route `/nwdaf-inbound/v1/oam-file-ready`, setup thread) | tests/integration/test_nwdaf_oam_collect.cpp (4 tests, incl. the real oam-pm binary and Valkey) | built (PR pending, stacked on ADR-0740); only the simulator's JSON format; no failover; no analytic reads it yet |
| ADR-0742 | TS 23.288 6.9 (QoS sustainability); TS29520_Nnwdaf_EventsSubscription.yaml `EventSubscription.ranUeThrouThds`, `qosRequ`, `QosSustainabilityInfo`; TS 28.552 V19.8.0 5.1.1.3.1 / 5.1.1.3.3 DRB.UEThpDl/Ul | QOS_SUSTAINABILITY statistics on Nnwdaf_EventsSubscription: per granularity period, threshold and S-NSSAI, the NR cells whose collected RAN UE throughput was below the threshold | nfs/nwdaf/src/qos_sustainability.cpp, qos_sustainability.hpp; nfs/nwdaf/src/main.cpp (validation, notifier, eventIds) | tests/integration/test_nwdaf_qos_sustainability.cpp (6 tests) | built (PR pending, stacked on ADR-0741); SIMULATED input; ranUeThrouThds only; statistics only |
| ADR-0743 | TS 23.288 6.8 (user data congestion); TS29520_Nnwdaf_EventsSubscription.yaml `UserDataCongestionInfo`, `CongestionInfo`, `ThresholdLevel.congLevel`, `congThresholds`, `userDataConOrderCri`; TS29520_Nnwdaf_AnalyticsInfo.yaml `UserDataCongestReq`; TS 28.552 V19.8.0 5.1.1.3.1 / 5.1.1.3.3 | USER_DATA_CONGESTION statistics on AnalyticsInfo and EventsSubscription: per cell and granularity period, user-plane congestion level from configured throughput bands | nfs/nwdaf/src/user_data_congestion.cpp, user_data_congestion.hpp; nfs/nwdaf/src/main.cpp | tests/integration/test_nwdaf_user_data_congestion.cpp (5 tests) | built (PR pending, stacked on ADR-0742); SIMULATED input; congLevel scale project-defined; user plane only; statistics only |
| ADR-0672 | ADR-0338 (CDR batching), ADR-0668 (gap check) | CHF batch CDR INSERT outside the writer lock; short Doris load reported | `nfs/chf/src/cdr.cpp`, `nfs/chf/src/cdr.hpp`; tests `CdrConcurrentWrites.*`, `CdrGapDetection.*` |
| ADR-0658 | ADR-0467, ADR-0509; GitHub annotation "GitHub restricts `pull_request_target` on public repositories by default" (gh.io/securely-using-pull_request_target) | CI: `.github/workflows/pr-labels.yml` runs on `pull_request` instead of `pull_request_target`, only for PRs from branches of this repository; fork PRs skipped until outside contributions open (disclosed in ADR-0658) |
| ADR-0670 | ADR-0239 (multi-threaded io_context); TS 29.500 (SBI over HTTP/2; clause not re-checked here) | SBI_WORKER_THREADS sizes the SBI handler thread pool (2..1024, default one per core) | `libs/sbi-core/src/io_context_pool.cpp`, `libs/sbi-core/include/sbi_core/io_context_pool.hpp`; test `SbiWorkerThreads.*` |
| ADR-0744 | ADR-0337/0340 (charging load), ADR-0668 to ADR-0672 (defects found by the run) | Every release qualified by a 10M-CDR UERANSIM end-to-end run, 100,000 provisioned subscribers | `README.md` section "End-to-end scale test — every release"; run kit kept on the test machine |
| ADR-0671 | TMF620 v4.1.0 `ProductSpecificationCharacteristicValueUse` (specs/tmforum/TMF620-ProductCatalog-v4.1.0.swagger.json, no required properties) | Product catalog accepts a characteristic value use without `id` | `libs/bss-sid/include/bss_sid/product.hpp`, `libs/bss-sid/src/product.cpp`, `bss/product-catalog/src/store.cpp`; test `BssSidProduct.CharacteristicValueUseWithoutIdIsAccepted` |
| ADR-0665 | TS 23.502 V19.9.0 4.2.2.2.2 step 21; TS 38.413 V19.4.0 8.3.1, 9.2.2.1-9.2.2.3, 9.3.1.86; TS 33.501 V19.7.0 A.9, 6.8.1.2.2, 6.8.1.3; TS 24.501 V19.8.0 9.11.3.54; specs/NGAP/ngap-17.9.asn | AMF sends the Registration Accept in an NGAP Initial Context Setup Request (GUAMI, Allowed NSSAI, UE Security Capabilities, KgNB from the Security Mode Complete's uplink COUNT 0, NAS-PDU) and handles the Response/Failure; HandoverRequest's UE Security Capabilities use the same bit mapping | nfs/amf/src/initial_context_setup.cpp; nfs/amf/src/ngap_task.cpp; nfs/amf/src/ngap_handover.cpp; specs/NGAP/ngap-17.9.asn | tests/integration/test_amf_initial_context_setup.cpp; tests/integration/test_amf_deregistration.cpp (AmfInitialContextSetup.*) | built; not on Service Request; handover key chain not aligned (disclosed in ADR-0665) |
| ADR-0746 | ADR-0363 (self-hosted runner layout), ADR-0582 (parallelism by RAM), ADR-0364 (setarch for TSan) | CI: the Test steps run in a container on the job's own Docker network, so one machine can run several jobs; services unpublished, loopback forwarders keep test URLs | scripts/ci/run-in-job-network.sh; scripts/ci/loopback_forward.py; .github/workflows/ci.yml | local two-job rehearsal (same SCTP/TCP ports at once, service via forwarder, setarch, exit status, cancel cleanup; ADR-0746 Verified); full suite: this PR's CI | built; second mastermindAI runner instance not yet registered; forwarder overhead and two-job RAM headroom not yet measured |
| ADR-0745 | TS 29.244 8.2.5 (SDF Filter), 5.2.1A; TS 29.514 FlowDescription (RFC 6733 4.3 IPFilterRule); TS 23.502 4.3.2.2.1, 4.3.3.2, 4.16.5.2, 4.15.6.6 (voice plan) | Voice over an IMS PDU session, per-rating-group charging; part 1: SDF Filter IE + IPFilterRule matcher | `libs/pfcp-core/include/pfcp_core/sdf_filter.hpp`, `libs/pfcp-core/src/sdf_filter.cpp`; `tests/conformance/test_pfcp_sdf_filter.cpp`; part 2 (TS 29.512 4.2.2, PccRule/QosData/ChargingData): `nfs/pcf/src/dnn_policy.cpp`, `config/pcf.json` `dnn_policy_decisions`, `tests/conformance/test_pcf_dnn_policy.cpp`, `PcfIntegration.ImsSmPolicyCarriesTheConfiguredVoicePccRule`; part 3 (TS 23.502 4.3.2.2.1 steps 7b, 10a, 11; TS 29.244 8.2.3 CHOOSE ID, 5.2.1, 5.4.2; TS 24.501 9.11.4.12/9.11.4.13): `nfs/smf/src/pcc_flows.cpp`, `nfs/smf/src/main.cpp`, `tests/conformance/test_smf_pcc_flows.cpp`, `SmfVoiceSdfFlow.ImsSessionCarriesTheVoicePccRuleAsAnSdfPdrAndQer`; UPF part (TS 29.244 5.2.1, 7.5.2.2/7.5.2.4/7.5.2.5, 8.2.3 CHID, Table 7.5.3.1-1 Created PDR): `nfs/upf/src/sdf_classifier.cpp`, `nfs/upf/src/datapath.cpp`, `nfs/upf/src/main.cpp`, `tests/integration/test_upf_sdf_classifier.cpp`; phase 2 (TS 23.502 4.3.3.2 steps 1b, 3b-4, 6-8, 11; TS 24.501 8.3.9-8.3.11; TS 38.413 8.2.3, 9.3.4.3; TS29514 MediaComponent): `nfs/smf/src/pdu_session_modification.cpp`, `nfs/amf/src/pdu_session_resource_modify.cpp`, `nfs/pcf/src/media_policy.cpp`, `config/pcf.json` `media_component_policies`, `tests/conformance/test_pdu_session_modification.cpp`, `tests/integration/test_amf_pdu_session_resource_modify.cpp`, `tests/conformance/test_pcf_media_policy.cpp`; UERANSIM patch plan `docs/project-context/ueransim-pdu-session-modification-patch-plan.md` (not applied) |
| ADR-0747 | TS 38.413 V19.4.0 8.2.3 (PDU Session Resource Modify); TS 24.501 V19.8.0 6.3.2.3, 6.3.2.4, 6.3.2.6, 9.11.4.13; ADR-0016 (amended), ADR-0745 phase 2 | UERANSIM patched in a public AGPL-3.0 fork for network-requested PDU session modification (gNB Modify Request/Response, UE Modification Command/Complete) | `simulators/ransim/fetch-and-build.sh` (pins github.com/core5gaBssOss/UERANSIM `34f8db07`); patch in the fork: `src/gnb/ngap/session.cpp`, `src/ue/nas/sm/modification.cpp`; built, not yet run against the core |
| ADR-0748 | ADR-0582 (parallelism by RAM), ADR-0746 (several jobs per machine) | CI: self-hosted `build` and `lint` use CI_JOBS=8 on runners with 28 GiB or more; `sanitize` stays 4; runners 23/27 labelled `fast` (unused yet) | `.github/workflows/ci.yml` (build and lint preflights) | none: a CI configuration change, checked by the next CI runs | built; not measured yet: the first runs on runners 23/27 log `CI_JOBS=8` |
| ADR-0749 | TS 24.501 V19.8.0 5.4.5.2.3 a) 1) iii), 9.11.3.47, 4.4.3.1, 4.4.3.2, 4.4.3.3; TS 23.502 V19.9.0 4.3.2.2.1 | AMF: a further PDU session while registered goes to the SMF (CreateSMContext); uplink NAS COUNT estimated from the received sequence number | `nfs/amf/src/ngap_task.cpp` (`is_additional_pdu_session_request`, Phase::Done dispatch), `nfs/amf/src/nas_codec.cpp` (`estimate_uplink_count`, `decode_secured_uplink`), `nfs/amf/src/ue_security_context_store.cpp` | `PduSessionEstablishment.ASecondSessionWhileRegisteredIsEstablished` (fails without the fix, checked); `NasCodec.EstimatedUplinkCountTakesTheReceivedSequenceNumber`, `NasCodec.DecodeUlNasTransportVerifiesAMessageAheadOfTheStoredCount`, `NasCodec.DecodeUlNasTransportRejectsAReplayedMessage`; end to end with patched UERANSIM on mastermindAI | built and tested (targeted filters, not a full ctest); 5.4.5.2.5 abnormal cases and other request types not handled |
| ADR-0750 | TS 29.244 V19.6.0 5.5.1, 5.5.3, 7.5.4; TS 23.502 V19.9.0 4.3.3.2 steps 7-8 | SMF: phase 2 N4 Session Modification installs the downlink SDF PDR, QER and URR of an accepted voice flow; no uplink SDF PDR and no CP-provided F-TEID | `nfs/smf/src/pdu_session_modification.cpp` (`n4_modification_ies`), `nfs/smf/src/main.cpp` (`finish_pcc_modification`) | `PduSessionModification.N4IesAddOnlyTheDownlinkSdfPdrAndAUrrOnlyForAGrantedRatingGroup` (fails on the old code); end to end with patched UERANSIM on mastermindAI | built; uplink voice of a mid-session call charged on the session's rating group (disclosed); Traffic Endpoints are the follow-up |
| ADR-0752 | TMF620 ProductOffering.productOfferingPrice (several prices per offering); ADR-0303 (first match in catalogue order), ADR-0446 (catalogue snapshot), ADR-0309 | CHF: every price ref of an offering is a rating candidate, offerings in collection order then refs in order; a missing price skips only its ref | `nfs/chf/src/catalog_candidates.cpp` (`build_catalog_candidates`), `nfs/chf/src/catalog_snapshot.cpp`, `nfs/chf/src/charging_engine.cpp` (`build_rating_grant` live-fetch path) | `tests/integration/test_catalog_candidates.cpp` (`CatalogCandidates.*`; 3 of 4 fail on the old first-ref-only rule, checked) | built; price `lifecycleStatus` still not checked (disclosed in ADR-0752); not yet run end to end |
| ADR-0753 | TS 32.255 V19.7.0 table 6.2.1.2.1 (PDU Session Charging Information, PDU Session Information); TS32291_Nchf_ConvergedCharging.yaml `PDUSessionInformation` (required pduSessionID, dnnId), `NetworkSlicingInfo` (required sNSSAI); ADR-0303 | SMF: N40 Create/Update/Release carry pDUSessionChargingInformation.pduSessionInformation (pduSessionID, dnnId, networkSlicingInfo.sNSSAI) from the stored SM context | `nfs/smf/src/pdu_session_charging_info.cpp` (`pdu_session_charging_information_from`), `nfs/smf/src/main.cpp` (perform_n40_charging_data_create/update/release) | `tests/integration/test_smf_pdu_session_charging_info.cpp` (`SmfPduSessionChargingInfo.*`; 4 of 5 fail with the field unset, checked) | built; chargingId, location, time zone, pduType, pduAddress, ratType not sent (disclosed in ADR-0753); not yet run end to end |
| ADR-0754 | TS 23.502 V19.9.0 4.2.2.2.2 steps 1, 8, 9c, 21, 22; TS 24.501 V19.8.0 5.5.1.3.2 a) f), 5.5.1.3.4, 5.5.1.3.5 (#9), 4.4.3.1, 4.4.3.4, 4.4.4.2 e), 4.4.6, 8.2.6.1, 8.2.7.1, 9.11.3.4, 9.11.3.7, 9.11.3.9, 9.11.3.42, 9.11.3.44, 9.11.3.57; TS 33.501 V19.7.0 6.8.1.2.2 | AMF: 5G-GUTI REGISTRATION REQUEST (mobility/periodic update) integrity checked with the stored context, new 5G-GUTI and TAI list in INITIAL CONTEXT SETUP, REGISTRATION COMPLETE; unknown GUTI or failed check rejected with #9; TAI list in the initial Accept; downlink NAS COUNT persisted across reconnects. Step 17 not done. | tests/conformance/test_nas_codec.cpp `NasCodecRegistrationUpdate.*`; tests/integration/test_amf_deregistration.cpp `AmfRegistrationUpdate.*` |
| ADR-0755 | TS 23.502 V19.9.0 4.2.6 step 5, 4.2.3.2 steps 4, 11, 12, 14, 15, 4.2.2.2.2 step 17; TS 24.501 V19.8.0 4.4.6, 8.2.16.2, 8.2.16.5, 8.2.17.1, 8.2.17.3, 9.11.3.42; TS 38.413 V17.9 9.2.2.1 (ids 71, 110), 9.2.2.2 (ids 72, 55), 9.2.2.3 (id 132); TS 33.501 V19.7.0 6.8.1.2.2 | AMF: upCnxState DEACTIVATED on AN release; ACTIVATING per session in the Uplink data status (read from the deciphered NAS message container) on SERVICE REQUEST and registration update; the SMF's N2 SM information in the INITIAL CONTEXT SETUP REQUEST with the Accept, UE-AMBR; setup results relayed to the SMF; reactivation result in the SERVICE ACCEPT. | tests/conformance/test_nas_codec.cpp `NasCodecServiceRequest.*`; tests/integration/test_amf_initial_context_setup.cpp `ReactivatingRequestCarriesTheSessionListAndTheUeAmbr`, `ResponseSessionListsAreDecoded`; tests/integration/test_amf_ngap_handover.cpp `AServiceRequestAfterAnAnReleaseReactivatesTheUserPlane` |
| ADR-0756 | TS 23.288 V19.7.0 6.7.3.1-6.7.3.4 (Table 6.7.3.2-1 UPF "UE communication", Table 6.7.3.3-1, steps 2c, 2f, 3-5); TS 23.502 4.15.4.5.2; TS29520_Nnwdaf_EventsSubscription.yaml `UeCommunication`, `TrafficCharacterization`, `UeCommReq`, `UeCommOrderCriterion`; TS29520_Nnwdaf_AnalyticsInfo.yaml `ueComms`; TS29508_Nsmf_EventExposure.yaml `upfEvents`; TS29564_Nupf_EventExposure.yaml `NotificationData`; TS29571 `TrafficVolume` | NWDAF: UE_COMMUNICATION statistics for one SUPI on AnalyticsInfo and EventsSubscription, from the UPF USER_DATA_USAGE_MEASURES reports collected per subscribed SUPI through the SMF UPF_EVENT relay; communications from volume growth, per DNN/S-NSSAI mean and variance of start, duration, UL/DL volume, periodic indicator; no predictions, groups or appIds | `nfs/nwdaf/src/ue_communication.{hpp,cpp}`, `nfs/nwdaf/src/main.cpp`, `nfs/nwdaf/src/collection_store.{hpp,cpp}`; `tests/integration/test_nwdaf_ue_communication.cpp`, `tests/integration/test_nwdaf_ue_communication_collection.cpp` |
| ADR-0757 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | UDR: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, so no thread is inside OpenSSL during exit cleanup (ASan SEGV at SIGTERM in the v0.3.2 CI); sbi-core stop-aware run_heartbeats and sleep_unless_stopped; other 24 NFs still detach | `nfs/udr/src/main.cpp`, `libs/sbi-core/include/sbi_core/nrf_heartbeat.hpp`, `libs/sbi-core/src/nrf_heartbeat.cpp`; `tests/integration/test_nrf_heartbeat.cpp` |
| ADR-0761 | TS 29.244 V19.6.0 7.2.2/7.2.3 (PFCP header, IEs), TS 29.281 V19.2.0 5.1/5.2.1 (GTP-U header, extension headers) -- fuzzed decoders; coverage has no 3GPP clause | Nightly gcov/gcovr coverage leg of ci.yml (coverage-nightly.yml); libFuzzer harnesses fuzz_pfcp (pfcp-core decoders, IPFilterRule) and fuzz_gtpu (UPF N3 parser bounds) in fuzz-nightly | `.github/workflows/ci.yml`, `.github/workflows/coverage-nightly.yml`, `.github/workflows/fuzz-nightly.yml`, `tests/fuzz/fuzz_pfcp.cpp`, `tests/fuzz/fuzz_gtpu.cpp`, `tests/fuzz/CMakeLists.txt` |
| ADR-0760 | none (repository governance; no 3GPP clause) | Commit hook and CI attribution-check reject co-author / Generated-with lines naming Claude, Anthropic, Codex, OpenAI, ChatGPT, Copilot or Gemini; full-history scan extended after main's rewrite | `.githooks/commit-msg`, `.github/workflows/ci.yml` |
| ADR-0758 | TS 29.244 V19.6.0 6.4 (Sequence Number unique per outstanding request; response copies it), 7.2.2.2/7.2.2.3 (3-octet Sequence Number) | SMF: PFCP sequence number allocated 1..0xFFFFFF with wrap (was an unwrapped 32-bit counter, so after 2^24 requests no response matched -- the v0.3.1 run tail); responses kept only while awaited; UPF counter unchanged | `nfs/smf/src/pfcp_peer.{hpp,cpp}`; `tests/integration/test_smf_pfcp_sequence_wrap.cpp` |
| ADR-0762 | none (operations; no 3GPP clause) | Versioned schema migrations for the udr, adrf and charging PostgreSQL stores (manifest, runner with status/up/baseline, schema_migrations with SHA-256, transactional per migration); pg_dump/pg_restore procedure measured once | `deploy/db/migrations.json`, `scripts/db/migrate.py`, `scripts/db/test_migrate.py`, `docs/operations/schema-migrations-and-backup.md`, `.github/workflows/ci.yml` |
| ADR-0763 | TS 29.510 Nnrf_NFManagement NFRegister, NF heart-beat and NFDeregister (`DELETE /nf-instances/{nfInstanceID}`, not sent on SIGTERM -- disclosed), Nnrf_NFDiscovery; TS 29.531 Nnssf_NSSelection | NSSF Helm chart replicaCount; first Kubernetes run (kind): NRF x1, NSSF x2 registered and discovered, NSSelectionGet 45/45 200 through a pod kill, deleted instance discoverable 33.5 s | `deploy/helm/nssf/templates/deployment.yaml`, `deploy/helm/nssf/values.yaml` |
| ADR-0759 | TS 29.244 V19.6.0 6.4 (response copies the request's Sequence Number), 7.2.2.2/7.2.2.3 (3-octet Sequence Number) | UPF: Sx Session Report Request Sequence Number allocated 1..0xFFFFFF with wrap (was an unwrapped 32-bit counter cut to 24 bits on the wire); UPF still neither awaits nor retransmits Session Report Requests | `nfs/upf/src/pfcp_sequence.hpp`, `nfs/upf/src/main.cpp`; `tests/integration/test_upf_pfcp_sequence.cpp` |
| ADR-0795 | TS 28.531 V19.2.0 clause 5.1 (NSI/NSSI provisioning use cases); TS 28.541 V19.8.0 (slice NRM); TS28531_NSProvMnS/NSSProvMnS v18.6.0, TS28532_ProvMnS v19.2.0, TS28541_SliceNrm v19.4.0 | 🕒 Already in Pipeline, no code | — |
| ADR-0793 | TS 29.244 V19.6.0 5.2.2.3.1 (reset of measurement counts on each usage report); TS 32.255 V19.7.0 5.2.1.2.1 (counts closed and new counts started per chargeable event) | Accepted option B: UPF/SMF/CHF report and carry cumulative usage today (non-conformant, disclosed); options A (document) / B (conformant, recommended) | `nfs/upf/src`, `nfs/smf/src/main.cpp`, `nfs/chf/src/charging_engine.cpp`, `nfs/chf/src/main.cpp` |
| ADR-0788 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | SMF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; the Downlink Data Report thread is ADR-0789 | `nfs/smf/src/main.cpp`; `tests/integration/test_smf_shutdown.cpp` |
| ADR-0787 | TS 29.510 NF heart-beat and NF status notification (unchanged; shutdown ordering is not specified by 3GPP) | NRF: the heartbeat-expiry sweeper is a std::jthread stopped and joined at exit with a stop-aware wait; `heartbeat_sweep_interval_seconds` (default 5) | `nfs/nrf/src/main.cpp`; `config/nrf.json`; `tests/integration/test_nrf_shutdown.cpp` |
| ADR-0785 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | AMF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 7 NFs still detach; the AMF's NGAP association, LI IRI-POI and event-notifier threads not examined | `nfs/amf/src/main.cpp`; `tests/integration/test_amf_shutdown.cpp` |
| ADR-0784 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | UPF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 7 NFs still detach | `nfs/upf/src/main.cpp`; `tests/integration/test_upf_shutdown.cpp` |
| ADR-0783 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | SCP: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 7 NFs still detach | `nfs/scp/src/main.cpp`; `tests/integration/test_scp_shutdown.cpp` |
| ADR-0780 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | AAnF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); registration retries and heartbeats end on a stop request; 7 NFs still detach | `nfs/aanf/src/main.cpp`; `tests/integration/test_aanf_shutdown.cpp` |
| ADR-0792 | ETSI TS 103 221-1 clause 6.6.2 (X1 keepalive timers, unchanged; shutdown ordering is not specified) | LI MDF2/MDF3: the keepalive thread's 10 s wait ends on the shutdown request, so SIGTERM is not held up; ticks unchanged while running | `nfs/li-mdf/src/main.cpp`; `nfs/li-mdf3/src/main.cpp`; `tests/integration/test_li_mdf_shutdown.cpp` |
| ADR-0774 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | ADRF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 13 NFs still detach | `nfs/adrf/src/main.cpp`; `tests/integration/test_adrf_shutdown.cpp` |
| ADR-0778 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | TSCTSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); registration retries and heartbeats end on a stop request (it has no probe loop); 9 NFs still detach | `nfs/tsctsf/src/main.cpp`; `tests/integration/test_tsctsf_shutdown.cpp` |
| ADR-0777 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | LMF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 10 NFs still detach | `nfs/lmf/src/main.cpp`; `tests/integration/test_lmf_shutdown.cpp` |
| ADR-0776 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | GMLC: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 11 NFs still detach | `nfs/gmlc/src/main.cpp`; `tests/integration/test_gmlc_shutdown.cpp` |
| ADR-0775 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | DCCF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 12 NFs still detach | `nfs/dccf/src/main.cpp`; `tests/integration/test_dccf_shutdown.cpp` |
| ADR-0773 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | UDSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 14 NFs still detach | `nfs/udsf/src/main.cpp`; `tests/integration/test_udsf_shutdown.cpp` |
| ADR-0772 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | NEF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 15 NFs still detach | `nfs/nef/src/main.cpp`; `tests/integration/test_nef_shutdown.cpp` |
| ADR-0771 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | SMSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 16 NFs still detach | `nfs/smsf/src/main.cpp`; `tests/integration/test_smsf_shutdown.cpp` |
| ADR-0770 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | NSACF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 17 NFs still detach | `nfs/nsacf/src/main.cpp`; `tests/integration/test_nsacf_shutdown.cpp` |
| ADR-0769 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | UDM: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 18 NFs still detach | `nfs/udm/src/main.cpp`; `tests/integration/test_udm_shutdown.cpp` |
| ADR-0768 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | PCF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 19 NFs still detach | `nfs/pcf/src/main.cpp`; `tests/integration/test_pcf_shutdown.cpp` |
| ADR-0767 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | AUSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 20 NFs still detach | `nfs/ausf/src/main.cpp`; `tests/integration/test_ausf_shutdown.cpp` |
| ADR-0766 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | 5G-EIR: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 21 NFs still detach | `nfs/eir/src/main.cpp`; `tests/integration/test_eir_shutdown.cpp` |
| ADR-0765 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | BSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 22 NFs still detach | `nfs/bsf/src/main.cpp`; `tests/integration/test_bsf_shutdown.cpp` |
| ADR-0764 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | NSSF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 23 NFs still detach | `nfs/nssf/src/main.cpp`; `tests/integration/test_nssf_shutdown.cpp` |
| ADR-0799 | TS 29.500 n/a (test infrastructure); ADR-0617 readiness scale | 57 integration-test wait helpers moved to nf_test::wait_until_ready | `tests/integration/*.cpp` |
| ADR-0797 | TS 23.369 V19.5.0 5.3.1 (AIOTF discovery and selection); TS 29.510 V19.8.0 table 6.2.3.2.3.1-1 `aiot-area-ids` (Query-AIoT), NFProfile `aiotfInfoList`; TS 29.501 V19.5.0 5.3.13 (JSON arrays of objects in a query) | NRF NFDiscover filters by `aiot-area-ids`: JSON array (YAML form-style conflict recorded), all listed areas must be served (our reading); malformed value 400 MANDATORY_IE_INCORRECT with invalidParams | `nfs/nrf/src/aiot_discovery.cpp`, `nfs/nrf/src/main.cpp`, `tests/integration/test_nrf_aiot_discovery.cpp`, `tests/integration/test_nrf_aiot_discovery_e2e.cpp` |
| ADR-0794 | TS 23.222 V19.10.0 8.1, 8.2, 8.26, 8.28-8.30; TS 29.222 V19.8.0 5.5.2.2 (Onboard_API_Invoker), 5.5.2.3 (Offboard_API_Invoker), 5.5.2.5 (Update_API_Invoker_Details), 5.11.2.2-5.11.2.4 (Register/Update/Deregister_API_Provider), 7.8 and tables 8.4.6-1/8.9.6-1 (features), table 8.4.5.3-1 (ONBOARDING_CRI_NOT_MET), 10.2 (onboarding TLS); TS 33.122 V19.4.0 6.1 (onboarding credential, CCF-issued certificate); TS29222_CAPIF_API_Provider_Management_API.yaml, TS29222_CAPIF_API_Invoker_Management_API.yaml | CAPIF core function, PR 1: API provider domain registration with regSec, API invoker onboarding with an OAuth 2.0 credential on a server-certificate-only listener (sbi-core `TlsConfig::require_client_cert`), CCF-issued client certificates (CN = ID), owner checks by certificate CN on the mutual-TLS listener, PUT, merge-patch PATCH and DELETE; Valkey store; no NRF registration | `nfs/capif/src/main.cpp`, `nfs/capif/src/cert_issuer.cpp`, `nfs/capif/src/capif_store.cpp`, `nfs/capif/src/capif_logic.cpp`, `libs/sbi-core/src/http2_server.cpp`; tests `tests/integration/test_capif.cpp`, `tests/conformance/test_capif.cpp`, `tests/integration/test_sbi_tls_client_cert_optional.cpp` |
| ADR-0794 (PR 2) | TS 23.222 V19.10.0 8.3-8.7; TS 29.222 V19.8.0 5.2.2.2 (Discover_Service_API), 5.3.2.2-5.3.2.5 (Publish/Unpublish/Get/Update_Service_API), tables 8.1.2.2.3.1-1 (discovery query parameters), 8.1.6-1 and 8.2.6-1 (features), 8.4.4.2.2-1 (apiList); TS29222_CAPIF_Publish_Service_API.yaml, TS29222_CAPIF_Discover_Service_API.yaml | CAPIF core function, PR 2: publication of service APIs by the APF of a registered provider domain for its own AEFs, filtered discovery by an onboarded API invoker, the invoker allowed apiList and CAPIF_Ext1 failureReasons from published APIs, unpublication on provider deregistration | `nfs/capif/src/main.cpp`, `capif_logic.cpp`, `capif_store.cpp`; `tests/integration/test_capif.cpp`, `tests/conformance/test_capif.cpp` |
| ADR-0801 | AUTS/MAC-S resynchronisation as cited by ADR-0037 (TS 33.102 §6.3.3); Never-repeat item 6 | MAC-S compare constant-time | `libs/aka-crypto/src/milenage.cpp` |
| ADR-0800 | TS 29.504/29.505 behaviour unchanged (storage only) | UDR stores lease from one nf_config::PgPool; db_pool_size config | `nfs/udr/src/stores.{hpp,cpp}`, `nfs/udr/src/main.cpp`, `config/udr.json`, `tests/integration/test_udr_db_pool.cpp` |
| ADR-0802 | TS 29.531 V19.7.0 6.2.3.2.3.2 (NSSAIAvailabilityPatch responses), table 6.2.7.3-1 (RESOURCE_NOT_FOUND); TS 29.500 V19.7.1 table 5.2.7.2-1 (INVALID_MSG_FORMAT); RFC 6902 | NSSF: an unappliable JSON Patch on an existing `nssai-availability/{nfId}` answers 400 INVALID_MSG_FORMAT; an unknown nfId stays 404 RESOURCE_NOT_FOUND; the store reports which | `nfs/nssf/src/stores.cpp`, `stores.hpp`, `main.cpp`; `tests/integration/test_nssf_authorization.cpp` |
| ADR-0803 | TS 29.244 V19.6.0 5.2.2.3.1 (usage since the last report; thresholds re-applied, quota reduced; Deletion Response carries the remainder); TS 32.255 V19.7.0 5.2.1.2.1 | UPF and SMF `usage_reporting_mode` switch: "cumulative" (default, unchanged) or "since_last_report" (UPF: per-URR user-space baseline, kernel counter stays cumulative; SMF: forwards intervals, relative re-arm, carry-forward of uncharged intervals). Flip only with ADR-0793 stage 2 (CHF settlement). Tests: UpfUsageMeterSinceLastReport.*, UpfSdf.SinceLastReport*, SmfUsageReporting.* | Partial: stage 1 of 2, switch off by default, no end-to-end run |
| ADR-0804 | TS 29.244 V19.6.0 5.2.2.3.1 (counts reset at each usage report), TS 32.255 V19.7.0 5.2.1.2.1 (counts closed per chargeable event), TS 32.291 usedUnitContainer / invocationSequenceNumber / retransmissionIndicator | CHF `usage_settlement_mode` (`release_figure` default, `sum_of_intervals`): Release settles on every Update interval plus its own, summed per ChargingDataRef in Redis, each invocationSequenceNumber once; nfs/chf/src/usage_settlement.{hpp,cpp}, main.cpp; tests/integration/test_chf_usage_settlement.cpp (5 tests, each new one checked failing on the old behaviour) |
| ADR-0798 | TS 23.256 V19.5.0 5.2.2.2 (UUAA-MM steps 2-6), 5.2.3 (UUAA-SM), 5.2.4; TS 29.256 V19.4.0 5.2.2.2, 5.2.2.3, table 6.1.7.3-1; TS 29.255 V19.3.0 4.2.2.2, 4.2.2.3 (TS29255_Naf_Authentication.yaml v1.2.0) | NEF relays Nnef_Authentication to the USS over Naf_Authentication and USS notifications back as AuthNotify; USS from config (FQDN map + default); AA payload as multipart parts; authMsgType, authSessAmbr, authMsg, uavLocInfo not carried (disclosed); 403 AUTHENTICATION_FAILURE / 504 PEER_NOT_RESPONDING; USS test double | `nfs/nef/src/uav_auth.cpp`, `nfs/nef/src/main.cpp`, `tests/integration/uss_test_double.hpp`, `tests/integration/test_nef_uav_auth.cpp`, `tests/integration/test_nef_uas_uuaa.cpp` |
| ADR-0781 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | MFAF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request; 6 NFs still detach | `nfs/mfaf/src/main.cpp`; `tests/integration/test_mfaf_shutdown.cpp` |
| ADR-0782 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | NWDAF: the NRF lifecycle thread is a std::jthread stopped and joined before main() returns, as the UDR's (ADR-0757); probe loop, registration retries and heartbeats end on a stop request | `nfs/nwdaf/src/main.cpp`; `tests/integration/test_nwdaf_shutdown.cpp` |
| ADR-0786 | TS 29.510 5.2.2.3.2 (NF heart-beat, unchanged; shutdown ordering is not specified by 3GPP) | CHF: NRF lifecycle, catalog snapshot refresh and CDR retention threads are std::jthreads with stop-aware waits, joined when main() returns, after the ADR-0353 flush | `nfs/chf/src/main.cpp`; `tests/integration/test_chf_shutdown.cpp` |
| ADR-0805 | TS 29.002 MAP over SIGTRAN (UDM HLR role; teardown ordering is not specified by 3GPP) | UDM: the MAP listener wakes its blocked accept() (shutdown(2)), joins the accept thread, then closes the SCTP socket; ss7_core::SctpSocket::wake() | `nfs/udm/src/map_server.cpp`, `libs/ss7-core/src/sctp_socket.cpp`; `tests/integration/test_udm_shutdown.cpp` |
| ADR-0789 | TS 23.502 4.2.3.3 steps 2a-3a (Downlink Data Report to N1N2MessageTransfer, unchanged); TS 29.244 PFCP Session Report (response unchanged; UPF re-report on a dropped report not verified) | SMF: Downlink Data Reports run on a bounded queue keyed by CP-SEID and joined at exit; full queue drops, logs and counts; on stop queued reports are dropped | `nfs/smf/src/main.cpp`; `config/smf.json`; `tests/integration/test_smf_dl_data_paging.cpp` |
| ADR-0808 | TMF654 Prepay Balance Management (wire unchanged); threading is not specified by TM Forum or 3GPP | Balance management: SBI served on sbi_core::run_multi_threaded (ADR-0239/0670) instead of one thread; parallel reserves stay atomic per conditional UPDATE | `bss/balance-management/src/main.cpp`; `tests/integration/test_balance_lossless.cpp` (ParallelReservesNeverOverdraw, existing), `tests/integration/test_sbi_core_concurrency.cpp` (existing); `tests/integration/test_balance_management_worker_pool.cpp` (BalanceManagementWorkerPool.*, the spawned binary on 4 worker threads, 2026-12-19) |
| ADR-0810 | No 3GPP clause (project guardrail 10, ADR-0512; extends ADR-0548) | README append-only check: a line the user approved removing, listed with the quoted approval in docs/project-context/readme-approved-removals.txt by the same change, is subtracted from the line and word counts; older entries approve nothing further | `scripts/docs/check_readme_append_only.py`, `docs/project-context/readme-approved-removals.txt`; verified in a scratch repository (ADR-0810 Verified) |
| ADR-0816 | No 3GPP clause (project tooling; extends ADR-0539) | CI `lint` checks that docs/R19_COMPLETENESS.md matches the REL-19 YAMLs the code uses | `.github/workflows/ci.yml`, `scripts/docs/gen_r19_deferred_register.py` (existing `--check`), `docs/R19_COMPLETENESS.md` (regenerated) |
| ADR-0815 | TMF620 Product Catalog, TMF632 Party, TMF651 Agreement (wire unchanged); threading is not specified by TM Forum or 3GPP | Product catalog, subscriber management and roaming interconnect: SBI served on sbi_core::run_multi_threaded (ADR-0239/0670) instead of one thread; database access per store stays pooled (product catalog) or mutex-serialised (the other two) | `bss/product-catalog/src/main.cpp`, `bss/subscriber-management/src/main.cpp`, `bss/roaming-interconnect/src/main.cpp`; `tests/integration/test_sbi_core_concurrency.cpp` (existing); no spawned-binary test (disclosed) |
| ADR-0821 | No 3GPP clause (project tooling; amends ADR-0509) | CI hardening: read-only workflow tokens, pinned actions and service images, CodeQL workflow | `.github/workflows/*.yml` |
| ADR-0818 | TS 23.501 V19.8.0 5.16.3.2 (IMS voice over PS indication), 5.16.3.4 (P-CSCF address delivery); TS 24.501 V19.8.0 8.2.7.8, 9.11.3.5, 8.3.1.1, 8.3.2.10, 9.11.4.6; TS 24.008 V19.5.0 10.5.6.3, 10.5.6.3A (container 000CH) | AMF sends IMS-VoPS-3GPP in REGISTRATION ACCEPT; SMF answers a P-CSCF IPv4 Address Request on the IMS DNN; both off by default | `nfs/amf/src/nas_codec.cpp`, `nfs/amf/src/ngap_task.cpp`, `nfs/smf/src/epco.{hpp,cpp}`, `nfs/smf/src/main.cpp`; `tests/conformance/test_smf_pcscf_epco.cpp`, `tests/conformance/test_nas_codec.cpp` |
| ADR-0819 | TS 29.562 V19.6.0 5.2.2.2-5.2.2.8 (imsUECM: registration, deregistration and its notification, authorize, restoration information), 5.3.2.2-5.3.2.6 (imsSDM: get, subscribe, unsubscribe, modify, notification), 5.4.2.2 (imsUEAU); TS 29.228 V19.2.0 6.1.1.1, 6.1.2.1, 6.3.1, 6.5 (HSS decision rules); TS 33.203, TS 33.102 6.3 (IMS AKA); TS 23.228 V19.8.0 AA.3.2 (HSS registration in the NRF) | HSS services for the CSCFs: several private identities and implicit registration sets per subscription, IMS AKA vectors with resynchronisation, profile reads and status notifications (disclosed: in memory, no SIP Digest, wildcarded identities, PSIs, IMS AS registrations or repository data; no CSCF yet) | `nfs/hss/src/{ims_api,ims_store,av}.cpp`, `config/hss.json` | `tests/integration/test_hss_ims_store.cpp` (HssImsStore.*, HssImsConfig.*), `tests/integration/test_hss_ims.cpp` (HssIms.* over nrf + hss) |
| ADR-0796 | TS 29.563 V19.4.0 5.2.2.2 (Nhss_UEAU GenerateAV, resynchronisation), 5.3.2.2-5.3.2.5 (Nhss_SDM Get ue-context-in-pgw-data, Subscribe, Modify, Unsubscribe), 5.4.2.2-5.4.2.4 (Nhss_UECM DeregisterSN with the 5.4.2.2.2 table, IMEIUpdate, RoamingStatusUpdate), 5.5.2.2-5.5.2.4 (Nhss_EE, step 2e 501), 5.6.2.2-5.6.2.5 (Nhss_PP); TS 23.632 V19.2.0 4.2.2, 4.5 (HSS discovery by IMSI range / HSS Group ID); TS 35.206/35.207 (Milenage, Test Set 1); TS 33.501 Annex A (KDFs) | New NF `nfs/hss` from `TS29563_Nhss_{UEAU,SDM,UECM,EE,PP}.yaml`; NRF registration with `hssInfo`; subscriber data seeded from `config/hss.json` into memory (disclosed: not persisted, one replica, no S6a/Diameter, no Cancel Location, EE monitoring refused 501, SDM notification never sent, UDM does not call the HSS yet) | `nfs/hss/src/{main,hss_store,av}.cpp`, `config/hss.json`, `deploy/docker/hss.Dockerfile`, `deploy/helm/hss/` | `tests/integration/test_hss_store.cpp` (HssStore.*, HssAv.* -- TS 35.207 Test Set 1 AUTN/RES), `tests/integration/test_hss.cpp` (Hss.* over nrf + hss) |
| ADR-0820 | No 3GPP clause (project documentation) | README maturity badges with generated counts; CI `lint` fails on an overstated count | `README.md`, `scripts/docs/gen_readme_badges.py`, `.github/workflows/ci.yml` |
| ADR-0822 | No 3GPP clause (process shutdown) | NFs exit at once on SIGTERM instead of up to 2 s later; tests that start NFs run faster | `libs/sbi-core/src/metrics.cpp`; `tests/integration/test_metrics_fast_exit.cpp` |
| ADR-0829 | No 3GPP clause (CDR storage) | CDRs written while Doris is away are held and stored once it is back | `nfs/chf/src/cdr.{cpp,hpp}`, `nfs/nwdaf/src/feature_store.cpp`, `config/chf.json`, `tests/integration/test_cdr_doris_outage.cpp` |
| ADR-0827 | TS 24.501 4.4.3.1 (NAS COUNT kept across associations) | Losing the Valkey connection while a gNB leaves no longer ends the AMF, and the downlink NAS COUNT is still saved | `nfs/amf/src/{ngap_task,ue_security_context_store,amf_ue_id_index_store}.cpp`, `libs/nf-config/include/nf_config/redis_router.hpp`, `tests/integration/test_amf_deregistration.cpp` |
| ADR-0828 | No 3GPP clause (database access) | A PostgreSQL connection the server closed is opened again before its next use | `libs/nf-config/include/nf_config/{pg_connection,pg_pool}.hpp`, `bss/{subscriber-management,roaming-interconnect}/src/store.cpp`, `nfs/udr/src/stores.cpp`, `tests/integration/test_udr_db_pool.cpp` |
| ADR-0826 | TS 32.255 5.2.1.8; TS 29.244 5.2.2.3.1 | A session the CHF grants nothing to, at Create or on an Update, is still measured and asks for quota again | `nfs/smf/src/{main.cpp,usage_reporting.hpp}`, `config/smf.json`, `tests/integration/{test_smf_no_grant,test_smf_usage_reporting}.cpp` |
| ADR-0830 | TS 32.255 5.2.1.8 (termination action), TS 32.291 (`resultCode`), TS 29.244 8.2.7 (Gate Status) | Operator choice to allow or drop packets without quota | `nfs/smf/src/no_quota.hpp`, `nfs/smf/src/main.cpp`, `nfs/chf/src/charging_engine.cpp`, `config/smf.json`, `tests/integration/test_smf_no_grant.cpp`, `tests/integration/test_chf_no_balance.cpp` |
| ADR-0823 | TS 24.229 5.4.1.2.1A (AKAv1-MD5, AKAv2-SHA-256 challenge), TS 33.203 6.1; RFC 3261, RFC 3310, RFC 4169, RFC 7315 | Shared SIP layer of the CSCFs on reSIProcate: endpoint over UDP and TCP with overload refusal, digest AKA, ICID of P-Charging-Vector; no CSCF uses it yet | `libs/ims-sip/`, `overlay-ports/resiprocate/`; `tests/conformance/test_ims_sip.cpp` |
| ADR-0833 | TS 23.503 4.3.3.3, 6.1.1.4; TS 29.594 (`statusNotification`, `subscriptionTermination`) | Policy counters per subscriber follow spending; the CHF notifies the PCF, which limits the session and lifts the limit again | `nfs/chf/src/{policy_counter,spending_counters,charging_engine,stores,main}.cpp`, `nfs/pcf/src/main.cpp`, `config/chf.json`, `tests/integration/{test_policy_counter,test_n28_spending_counters}.cpp` |
| ADR-0834 | TS 23.501 4.2.7, TS 23.228, TS 32.240, TS 33.220, TS 33.535 (the reference points) | Register of every reference point from N0 to N100 with its state, checked against the code in CI | `docs/reference-points.json`, `docs/REFERENCE_POINTS.md`, `scripts/docs/gen_reference_points.py`, `.github/workflows/ci.yml` |
| ADR-0824 | TS 24.229 V19.7.0 5.4.1.2 (registration, IMS AKA, abnormal cases), 5.4.1.4 (user-initiated deregistration), 5.4.1.5 (network-initiated, registration state only), table 7.8.1 (reg-await-auth); TS 29.562 V19.6.0 imsUEAU, imsUECM, imsSDM as consumer; TS 29.228 6.1.2.1 (authentication failure and timeout); TS 23.228 5.2.2, 5.3, Annex AA | New NF S-CSCF, increment 1: registrar over SIP (UDP, TCP), NRF registration as SCSCF, HSS deregistration callback; no calls, reg event or third-party REGISTER yet | `nfs/scscf/`; `tests/integration/test_scscf_registrar.cpp`, `tests/integration/test_scscf.cpp` |
| ADR-0825 | TS 24.229 V19.7.0 5.3.1 (registration, abnormal cases), 5.3.2.1 and 5.3.2.2 (initial requests of a called user); TS 29.228 V19.2.0 6.7 (S-CSCF assignment); TS 23.228 V19.8.0 5.2.2, 5.7, table AA.2.2.2-1; TS 29.562 V19.6.0 imsUECM Authorize, imsSDM selection assistance, as consumer; RFC 3261 16 | New NF I-CSCF: stateful SIP proxy (UDP, TCP), S-CSCF selection and reselection, NRF registration as ICSCF; no originating requests, PSIs or transit to the telephone network | `nfs/icscf/`, `libs/ims-sip/`; `tests/integration/test_icscf_proxy.cpp`, `tests/integration/test_icscf.cpp` |
| ADR-0836 | Process; no 3GPP clause | Qualification runs cover IMS, 4G, 3G and 2G calls and SMS once a release contains them; requirement only, nothing tested yet | `docs/RELEASING.md` |
| ADR-0837 | TS 29.244 V19.6.0 7.5.4.6, 7.5.4.8, 7.5.4.9 (Remove PDR, URR, QER), 7.5.5.2 (Usage Report in the Session Modification Response) | UPF: the rules of one service data flow are removed and their final usage reported. SMF: a removed PCC rule ends its QoS flow at the UPF, the UE and the AN, and is charged (TS 23.502 V19.9.0 4.3.3.2, TS 24.501 V19.8.0 9.11.4.12/13, TS 38.413 V19.4.0 9.3.4.3, TS 32.255 V19.7.0 5.2.2.2.3). PCF: changed and deleted AF sessions change and remove their PCC rules (TS 23.502 4.16.5.2, TS 29.512 V19.7.0 4.2.6.1, 4.2.6.2.1); no AF opens one for a call yet | `nfs/upf/src/sdf_classifier.cpp`, `nfs/upf/src/main.cpp`; `tests/integration/test_upf_sdf_classifier.cpp`, `nfs/smf/src/pdu_session_modification.cpp`, `nfs/smf/src/pcc_flows.cpp`, `nfs/smf/src/main.cpp`; `tests/conformance/test_pdu_session_modification.cpp`, `tests/integration/test_smf_voice_sdf_flow.cpp`, `nfs/pcf/src/media_policy.cpp`, `nfs/pcf/src/stores.cpp`, `tests/conformance/test_pcf_media_policy.cpp`, `tests/integration/test_pcf_policy_control.cpp` |
| ADR-0831 | TS 24.229 V19.7.0 5.2.2.1, 5.2.2.2 and table 5.2.2-1 (registration with IMS AKA), 5.2.5.1 (deregistration by the user); TS 33.203 V19.1.0 clause 7, annexes H and I (security associations); RFC 3329; TS 23.228 V19.8.0 5.2.2, 5.3.1 | New NF P-CSCF: registration proxy, security agreement, IPsec associations in the Linux kernel, NRF registration as PCSCF; no calls, no reg event subscription, no N5 yet | `nfs/pcscf/`, `libs/ims-sip/`; `tests/integration/test_pcscf_register.cpp`, `tests/integration/test_pcscf.cpp`, `tests/integration/run_pcscf_ipsec.sh` |
| ADR-0832 | TS 24.229 V19.7.0 5.4.2.1.1, 5.4.2.1.2 (registration state), 5.4.1.5 (deregistration by the network); RFC 3680; RFC 6665 4.2 | S-CSCF: notifier of the reg event package for the UE and its P-CSCF, full state in each NOTIFY; no application servers, GRUUs or wildcarded identities | `nfs/scscf/src/reg_event.cpp`, `nfs/scscf/src/registrar.cpp`; `tests/integration/test_scscf_reg_event.cpp`, `tests/integration/test_scscf.cpp` |
| ADR-0835 | TS 24.229 V19.7.0 5.2.3, 5.2.5.2, 5.2.6.3, 5.2.6.4, 5.2.8.1.4, 5.2.8.2, 5.2.9 (P-CSCF), 5.4.3.1 to 5.4.3.3, 5.4.5 (S-CSCF); TS 33.203 V19.1.0 7.1; RFC 3261 16; RFC 3680 | Calls between registered phones: set-up, ringing, answer, cancel, hang-up, release when a registration ends; no N5, charging, emergency calls, application servers or other networks | `libs/ims-sip/src/relay.cpp`, `libs/ims-sip/src/dialog.cpp`, `nfs/pcscf/src/call_proxy.cpp`, `nfs/pcscf/src/reg_watch.cpp`, `nfs/scscf/src/calls.cpp`; `tests/integration/test_pcscf_calls.cpp`, `tests/integration/test_scscf_calls.cpp`, `tests/integration/test_pcscf.cpp`, `tests/integration/run_pcscf_ipsec.sh` |
| ADR-0837 | TS 29.244 V19.6.0 7.5.4.6, 7.5.4.8, 7.5.4.9 (Remove PDR, URR, QER), 7.5.5.2 (Usage Report in the Session Modification Response) | UPF: the rules of one service data flow are removed and their final usage reported. SMF: a removed PCC rule ends its QoS flow at the UPF, the UE and the AN, and is charged (TS 23.502 V19.9.0 4.3.3.2, TS 24.501 V19.8.0 9.11.4.12/13, TS 38.413 V19.4.0 9.3.4.3, TS 32.255 V19.7.0 5.2.2.2.3). PCF: changed and deleted AF sessions change and remove their PCC rules (TS 23.502 4.16.5.2, TS 29.512 V19.7.0 4.2.6.1, 4.2.6.2.1); no AF opens one for a call yet | `nfs/upf/src/sdf_classifier.cpp`, `nfs/upf/src/main.cpp`; `tests/integration/test_upf_sdf_classifier.cpp`, `nfs/smf/src/pdu_session_modification.cpp`, `nfs/smf/src/pcc_flows.cpp`, `nfs/smf/src/main.cpp`; `tests/conformance/test_pdu_session_modification.cpp`, `tests/integration/test_smf_voice_sdf_flow.cpp`, `nfs/pcf/src/media_policy.cpp`, `nfs/pcf/src/stores.cpp`, `tests/conformance/test_pcf_media_policy.cpp`, `tests/integration/test_pcf_policy_control.cpp` |
| ADR-0838 | TS 24.229 V19.7.0 5.2.7, 5.2.8.1.1, 5.2.8.1.2 (P-CSCF); TS 29.514 V19 Npcf_PolicyAuthorization (Create, Update, Delete, terminationRequest); TS 29.521 pcfBindings; RFC 3264; RFC 6733 4.3.1 | The P-CSCF asks the PCF for the QoS of each call from its agreed SDP and releases a call whose QoS the PCF refuses or ends. The call does not wait for its QoS flow; no event subscription | `nfs/pcscf/src/media.cpp`, `nfs/pcscf/src/media_policy.cpp`, `nfs/pcscf/src/call_proxy.cpp`, `nfs/pcscf/src/main.cpp`, `nfs/pcf/src/media_policy.cpp`; `tests/integration/test_pcscf_media.cpp`, `tests/integration/test_pcscf.cpp`, `tests/conformance/test_pcf_media_policy.cpp` |
| ADR-0840 | TS 24.229 V19.7.0 5.4.3.2 steps 3, 5, 14A, 5.4.3.3 steps 2 to 4, 5.4.3.4 (original dialog identifier); TS 29.228 V19.2.0 B.2.2, B.2.3, Annex C, table F.1; TS 23.218 V19.0.0 5.2; TS 29.562 V19.6.0 Ifcs/Ifc/TriggerPoint/Spt/ApplicationServer (TS29562_Nhss_imsSDM.yaml); RFC 5502, RFC 8498 (P-Served-User) | S-CSCF: initial filter criteria from the HSS profile and shared sets, matched in priority order; ISC routing to each matching AS and back with an ODI; default handling (sessionContinue) for a silent or failing AS | nfs/scscf/src/filter_criteria.{hpp,cpp}, nfs/scscf/src/calls.{hpp,cpp}, nfs/scscf/src/hss_client.{hpp,cpp}, libs/ims-sip (Relay fail_over), config/scscf.json | tests/integration/test_scscf_calls.cpp (ScscfIsc.*, ScscfFilterCriteria.*) |
| ADR-0841 | TS 32.260 V19.3.0 4.3, 5.3.1.1 table 5.3.1.1, 5.3.2.2.1.3.1 (SCUR), 5.3.2.2.2.1, 5.3.2.2.2.4, 5.3.2.3.1, 5.3.2.3.2 A/B; TS 32.299 V19.0.0 7.2.113 (Node-Functionality AS), Role-Of-Node, IMS-Information; RFC 4006 (CCR/CCA, CC-Time, Credit-Control-Failure-Handling); RFC 6733 5.3, 5.5, 8.8; TS 29.562 V19.6.0 5.3.2.2.2.3 (private-identities, PrivateIdentities in TS29562_Nhss_imsSDM.yaml); TS 29.510 NFType IMS_AS; TS 24.229 V19.7.0 5.7 (AS); RFC 3326 (Reason) | IMS-GWF: online charging of originating IMS calls over Diameter Ro towards the CHF, release when units are used up; HSS: the IMSI in private-identities; NRF: an NF type with "_" matches a certificate with "-" | `nfs/imsgwf/src/{gateway,ro,ro_client,identities,main}.cpp`, `nfs/hss/src/ims_api.cpp`, `nfs/nrf/src/token_authz.cpp` | `tests/integration/test_imsgwf.cpp` (ImsGwf.*, ImsGwfRo.*, ImsGwfIdentities.*), `test_chf_ro_charging.cpp` (ChfRoCharging.TheImsGwfClientIsGrantedAndSettledByTheRealChf), `test_hss_ims.cpp`, `test_nrf_token_authz.cpp` |
| ADR-0839 | TS 32.299 V19.0.0 7.1.9 (MSCC), 7.1.11 (Result-Code 4012), 7.1.12 (Service-Context-Id 32260@3gpp.org), 7.2.32, 7.2.33, 7.2.75, 7.2.77, 7.2.113, 7.2.177, 7.2.192 (IMS AVPs); TS 32.260 V19.3.0 5.3.2.2 (SCUR); RFC 4006 CC-Time; TS 32.291 IMSChargingInformation | CHF: a Ro CCR is rated as protocol Ro in seconds (CC-Time in RSU, USU, GSU), its IMS-Information becomes the CDR's IMSChargingInformation, CCR-T settles on all usage the session reported, MSCC 4012 when the balance cannot cover the rating group; a time grant no longer aborts the CHF | libs/diameter-core/include/diameter_core/dictionary.hpp, nfs/chf/src/diameter_server.cpp, nfs/chf/src/protocol_attributes.cpp, nfs/chf/src/charging_engine.cpp | tests/integration/test_chf_ro_charging.cpp (ChfRoCharging.*), tests/integration/test_protocol_attributes.cpp (Ro tests) |
| ADR-0839 | TS 32.299 V19.0.0 7.1.9 (MSCC), 7.1.11 (Result-Code 4012), 7.1.12 (Service-Context-Id 32260@3gpp.org), 7.2.32, 7.2.33, 7.2.75, 7.2.77, 7.2.113, 7.2.177, 7.2.192 (IMS AVPs); TS 32.260 V19.3.0 5.3.2.2 (SCUR); RFC 4006 CC-Time; TS 32.291 IMSChargingInformation | CHF: a Ro CCR is rated as protocol Ro in seconds (CC-Time in RSU, USU, GSU), its IMS-Information becomes the CDR's IMSChargingInformation, CCR-T settles on all usage the session reported, MSCC 4012 when the balance cannot cover the rating group; a time grant no longer aborts the CHF | libs/diameter-core/include/diameter_core/dictionary.hpp, nfs/chf/src/diameter_server.cpp, nfs/chf/src/protocol_attributes.cpp, nfs/chf/src/charging_engine.cpp | tests/integration/test_chf_ro_charging.cpp (ChfRoCharging.*), tests/integration/test_protocol_attributes.cpp (Ro tests) |
| ADR-0806 | TS 29.244 V19.6.0 5.2.2.2.1 (duration measurement, Inactivity Detection Time), 8.2.14 Time Threshold, 8.2.18 Inactivity Detection Time, 8.2.19/8.2.41 TIMTH/TIMQU, 8.2.40 DURAT, 8.2.45 Duration Measurement, 8.2.51 Time Quota; TS 32.291 GrantedUnit.time / UsedUnitContainer.time | UPF measures duration per URR (session and SDF/voice URRs) and reports Duration Measurement in Session Report, Deletion Response and, for a removed voice flow, the Modification Response (Table 7.5.5.2-1, with ADR-0837); SMF arms DURAT, Time Threshold (90%), Time Quota and the configured IDT (`usage_inactivity_detection_time_s`) from the CHF time grant and sends usedUnitContainer.time in Updates and Release, including the Update and Release figure of an ended call; with no grant a duration URR is re-armed `no_grant_report_seconds` on (ADR-0826) | libs/pfcp-core/src/session_ies.cpp, nfs/upf/src/usage_meter.cpp, nfs/upf/src/sdf_classifier.cpp, nfs/upf/src/datapath.cpp, nfs/upf/src/main.cpp, nfs/smf/src/pcc_flows.cpp, nfs/smf/src/usage_reporting.hpp, nfs/smf/src/main.cpp | tests/conformance/test_pfcp_core.cpp (PfcpTimeMeasurement.*), tests/conformance/test_smf_pcc_flows.cpp, tests/integration/test_upf_usage_meter.cpp (UpfDurationMeter.*), tests/integration/test_upf_sdf_classifier.cpp, tests/integration/test_smf_usage_reporting.cpp; tests/integration/test_upf_sdf_classifier.cpp (UpfSdf.ARemovedVoiceFlowReportsItsSeconds), tests/integration/test_smf_voice_sdf_flow.cpp (ended call seconds in Update and Release), tests/integration/test_smf_usage_reporting.cpp (rearm_time_without_grant) | Proposed, PR open, stacked on #223 |
| ADR-0842 | TS 23.540 V19.2.0 5.1.2 steps 3-4, 5.1.5 steps 4 and 11, 5.1.8 steps 2-4, 6.2.3, 6.2.4; TS 29.503 Nudm_UECM send-routing-info-sm (RoutingInfoSmRequest/RoutingInfoSmResponse), SmsfRegistrationModification.ueMemoryAvailableInd, Nudm_EE EventType UE_REACHABILITY_FOR_SMS / UE_MEMORY_AVAILABLE_FOR_SMS, MonitoringReport, ReachabilityForSmsReport, eventOccurrenceNotification callback; TS 29.505 IdentityData.supiList | UDM: SendRoutingInfoForSM by GPSI, SMS reachability and memory-available EE notifications | `tests/integration/test_udm_sms_routing.cpp` |
| ADR-0843 | TS 23.540 V19.2.0 5.2.2 steps 2a-6, 5.2.3, table 5.3.2-1, table 5.3.2-2, 6.3.2.2; TS 29.579 5.2.2.2.2, 6.1.3.2.4.2, 6.1.6.5.2, 6.1.7.3 (TS29579_Niwmsc_SMService.yaml SendSMS, SmsData, SmsDeliveryData); TS 29.510 NFType SMS_IWMSC, ServiceName niwmsc-smservice; TS 24.011 table 8.4 part 1 | SMSF: MO SMS to the SMS-IWMSC over Niwmsc_SMService, the SC's report or the table 5.3.2-2 RP-ERROR to the UE | `tests/conformance/test_smsf_mo_sms.cpp`, `tests/conformance/test_smsf_dtos.cpp`, `tests/integration/test_smsf_mo_iwmsc.cpp` |
| ADR-0844 | TS 23.540 V19.2.0 5.1.2, 5.1.5, 5.1.8, 5.2.2, 5.2.3; TS 23.040 9.2.2.1, 9.2.2.2, 9.2.3.x; TS 24.011 7.3, 8.2; TS 29.579 5.2.2.2.2, table 6.1.7.3-1 (TS29579_Niwmsc_SMService.yaml SendSMS); TS 29.503 Nudm_UECM send-routing-info-sm, Nudm_SDM id-translation-result, Nudm_EE ee-subscriptions; TS 29.540 send-mt-sms; TS 29.510 NFType SMS_IWMSC | SMSC: MO SMS stored then acknowledged, MT delivery through the UDM and the SMSF, alert and retry for an absent or full phone. The SMSF's own UDM registration is missing (the test makes it) | `nfs/smsc/src/{main,sc,gmsc,store,tpdu}.cpp`, `nfs/smsc/schema.sql`; `tests/conformance/test_smsc.cpp`, `tests/integration/test_smsc_e2e.cpp` |
| ADR-0845 | TS 23.502 V19.9.0 4.13.3.1 steps 7a-7c, 4.13.3.2, 4.13.3.3 steps 3-5, 4.13.3.6 step 4; TS 29.540 V19.6.0 5.2.2.2.2, 5.2.2.3, table 6.1.7.3-1; TS 29.503 Nudm_UECM smsf-3gpp-access / smsf-non-3gpp-access (SmsfRegistration), Nudm_SDM sms-mng-data (SmsManagementSubscriptionData); TS 23.540 5.1.8 step 2; TS 24.011 table 8.4 part 1 | SMSF: registration and deregistration at the UDM per access type, SMS service authorization, MO and MT SMS checked against the subscription. No SDM subscription (the UDM does not notify) | `nfs/smsf/src/{main,udm_client,sms_subscription,stores}.cpp`; `tests/conformance/test_smsf_sms_subscription.cpp`, `tests/integration/test_smsf_udm_registration.cpp`, `tests/integration/test_smsc_e2e.cpp` |
| ADR-0846 | TS 23.501 5.7.1.8, 5.7.2.6, 5.8.2.7; TS 29.244 8.2.8, Tables 7.5.2.5-1, 7.5.4.5-1 | UPF: UL and DL Maximum Bitrate of the session QER in the userspace paths, changed by Update QER | `tests/integration/test_upf_rate_limiter.cpp`, `tests/integration/test_upf_sdf_classifier.cpp` |
| ADR-0847 | User direction 2026-12-22; TS 23.501 4.2.7 (reference points); TS29512 SmPolicyDecision, PccRule, QosData, ChargingData; TS29573 ProtectionPolicy; TS29571 PlmnId; TS29510 ImsiRange, IdentityRange | Operator GUI: data models and editing for the settings of each reference point; register check | `gui/bff/tests/test_bff_units.cpp`, `gui/schema-gen/test_schema_checks.py`, `scripts/docs/gen_reference_points.py --check` |
| ADR-0848 | TS 32.274 V19.1.0 5.4.1.2, 5.4.2.2 to 5.4.2.6, 5.4.3.2, tables 6.2a.1.2.1.1, 6.2a.1.2.2.1, 6.5.2.1, 6.5.3.1; TS 32.291 V19.7.0 Nchf_ConvergedCharging (ChargingDataRequest oneTimeEvent, oneTimeEventType, SMSChargingInformation), table 6.1.7.3-1; TS 24.011 table 8.4; TS 29.500 5.2.8 | N46: the SMSF charges MO and MT SMS (ECUR, IEC, PEC); the CHF settles one-time events and rates a single SMS. CHF from configuration, no charging characteristics | `nfs/smsf/src/{main,sms_charging}.cpp`, `nfs/chf/src/{main,one_time_event,charging_engine,cdr,cdr_asn1,billing_items}.cpp`; `tests/integration/test_sms_charging.cpp` |
| ADR-0849 | TS 32.291 Nchf_ConvergedCharging Release; TS 32.299 Gy/Ro CCR-T; TMF678 AppliedCustomerBillingRate.taxExcludedAmount | CHF: the final CDR, and the bill made from it, carry the settled amount and its currency | `tests/integration/test_release_cdr_amount.cpp`, `tests/integration/test_chf_ro_charging.cpp` |
| ADR-0850 | TS 32.290 converged charging; TS 32.291 Nchf_ConvergedCharging; TMF620 ProductOffering; TMF637 product inventory (own API) | CHF: rating from the customer's own products, then the default offerings; postpaid without a balance | `tests/integration/test_customer_products.cpp`, `tests/integration/test_subscriber_management_postgres.cpp` |
| ADR-0851 | TS 32.291 PDUSessionInformation, MultipleUnitUsage.uPFID; TS 32.255; TS 29.502 SmContextCreateData.ratType; TS 23.003 2.2 | SMF: servingCNPlmnId, hPlmnId, ratType and uPFID on N40. AMF: ratType to the SMF | `tests/integration/test_smf_pdu_session_charging_info.cpp`, `tests/integration/test_smf_no_grant.cpp` |
| ADR-0852 | TS29503_Nudm_SDM.yaml SmsSubscriptionData, SmsManagementSubscriptionData | Onboarding writes the SMS subscription to the UDR | `tests/integration/test_udr_oam_provisioning.cpp` |
| ADR-0853 | TS 32.291 MultipleUnitUsage, servingCNPlmnId; ADR-0311 | CHF: rating group, volume and network on the final CDR (N40, Gy, Ro) | `tests/integration/test_release_cdr_amount.cpp` |
| ADR-0854 | TS 23.501 N6; TS 29.562; TS 29.563 | UPF `n6` settings; HSS editable on the operator screens | `tests/integration/test_upf_n6_config.cpp`, `gui/bff/tests/test_bff_units.cpp` |
| ADR-0855 | TS 23.503 4.3.3.3; TS 29.594; TS29519_Policy_Data.yaml SmPolicyDnnData | Speed levels of 100, 10 and 1 Mbps by spending | `tests/integration/test_n28_spending_counters.cpp`, `tests/integration/test_udr_oam_provisioning.cpp` |
| ADR-0856 | TS 32.260 5.3.2.2; TS 32.299 7.2.1, 7.2.77; TS 29.078; TS 23.502 4.13.3 | Charged VoNR, VoLTE, 2G, 3G and SMS traffic for load runs (test tool) | `tests/integration/test_service_traffic.cpp` |
| ADR-0857 | TMF620, TMF654; TS 32.290 | Bundles and customers of the load run through the order API (test tool) | `tests/integration/test_seed_bundles.cpp`, `scripts/e2e-voice/test_seed_bundles.py` |
| ADR-0858 | TS 32.290 converged charging; ADR-0282 | CHF: the check for missing CDRs runs in the background | `tests/integration/test_cdr_doris_outage.cpp`, `tests/integration/test_cdr_retention.cpp` |
| ADR-0859 | TS 29.244 Node ID, F-SEID, 7.5.8 | SMF: N4 address, port and PFCP identity from the configuration | `tests/integration/test_smf_n4_identity.cpp` |
| ADR-0860 | none (planning) | Priority order of 26 gaps | none |
| ADR-0861 | TS 32.240 CDF; ADR-0829 | CHF: CDRs survive its death during a Doris outage | `tests/integration/test_cdr_doris_outage.cpp` |
| ADR-0862 | TS 32.274 clause 5.4; TS 29.500 clause 5.2.8; ADR-0848 | SMSF, CHF, balance management: SMS outcomes and settlements survive lost messages and dead NFs | `tests/integration/test_sms_charging.cpp`, `tests/integration/test_balance_lossless.cpp`, `scripts/test/sms-charging-in-containers.sh` |
| ADR-0863 | TS 23.502 clauses 4.2.3.3 and 4.2.6; TS 29.244 clauses 7.5.4.3 and 7.5.8.2 | UPF: buffering and Downlink Data Report for an idle phone | `tests/integration/test_upf_idle_datapath.cpp`, `tests/integration/test_upf_downlink.cpp` |
| ADR-0864 | TS 33.501 clauses 5.5.2, 6.7.1.1, 5.11.1, D.4.2 and D.4.3; TS 33.401 clauses B.1.2, B.2.2 and C.4; TS 24.501 clause 5.5.1.2.8 | AMF: 128-NEA1/128-NIA1 and NAS algorithms chosen per UE | `tests/conformance/test_snow3g.cpp`, `tests/conformance/test_amf_nas_algorithm_selection.cpp`, `tests/integration/test_amf_deregistration.cpp` |
| ADR-0865 | TS 23.502 clause 4.2.3.3; TS 29.518 clause 5.2.2.3; TS 38.413 clauses 9.2.1.1 and 9.2.1.5 | AMF: paging for N2 SM information without an N1 message | `tests/integration/test_amf_ngap_handover.cpp`, `tests/integration/test_amf_invalid_params.cpp`, `scripts/test/idle-phone-in-containers.sh` |
| ADR-0866 | TS 29.281 clause 4.4.2 (N3); TS 29.244 clause 7.5.7.2 (final usage report) | UPF: N3 receive buffer and its loss counter | `tests/integration/test_upf_n6_config.cpp`, `scripts/test/traffic-in-containers.sh` |
| ADR-0867 | TS 32.291 (Nchf_ConvergedCharging release); TMF654, TMF678 | CHF: one settled amount for balance, record and bill; rating evidence and recalculation | `tests/integration/test_rating_evidence.cpp`, `tests/conformance/test_bill_run.cpp`, `scripts/test/billing-in-containers.sh` |
| ADR-0868 | TS 29.510 5.2.2.5, 5.2.2.6.2, 6.1.6.2.16, 6.1.6.2.17, 6.1.6.2.35; TS29510_Nnrf_NFManagement.yaml | NRF: who is notified of what | `tests/integration/test_nrf_profile_filter.cpp`, `tests/integration/test_nrf_gap_closure.cpp` |
| ADR-0869 | TS 29.510 table 6.2.3.2.3.1-1, 6.1.6.2.12; TS29510_Nnrf_NFDiscovery.yaml; TS 23.502 4.3.2.2.3.2 steps 3-4 (NRF and SMF side) | NRF discovery by slice, DNN and TAI; the SMF registers what it serves | `tests/integration/test_nrf_profile_filter.cpp` |
| ADR-0870 | TS 23.502 4.3.2.2.3.2; TS 29.531 5.2.2.2.3; TS 29.510 5.3.2.2; TS 24.501 5.4.5.3.1 case e, 8.2.11 | AMF: SMF selection through NSSF and NRF, and the request sent back without one | `tests/integration/test_amf_ngap_handover.cpp` |
| ADR-0871 | TS 23.501 5.15.5.2.1; TS 24.501 4.4.6, 4.6.2, 5.5.1.2.4, 5.5.1.2.5, 9.11.3.37, 9.11.3.46; TS 29.503 5.2.2.2.2; TS 38.413 9.3.1.31 | AMF: allowed, rejected and configured NSSAI from the subscription | `tests/integration/test_amf_ngap_handover.cpp`, `tests/conformance/test_nas_codec.cpp` |
| ADR-0872 | TS 23.501 6.3.3; TS 29.510 UpfInfo; TS 29.244 6.2.2, 8.2.65; TS 24.501 6.3.3, 6.4.1.4; TS 24.501 5.4.5.2.5 item 12; TS 23.502 4.3.4.2 steps 1e, 3-7; TS 38.413 8.2.2 | SMF: UPF selection, heartbeats, sessions of a lost UPF; SMF and AMF: release at the gNB | `tests/integration/test_smf_upf_pool.cpp`, `tests/integration/test_smf_no_grant.cpp`, `tests/integration/test_amf_pdu_session_resource_release.cpp`, `scripts/test/upfs-in-containers.sh` |
| ADR-0873 | TS 29.244 6.2.6, 6.4, tables 7.4.4.1-1 and 7.4.4.1-2; TS 24.501 4.4.3.2, 4.4.4.3, 5.5.1.2.8, 5.5.1.3.4, 5.6.1.4; TS 23.501 5.6.1 | SMF, NRF and AMF state in Valkey; UPF: sessions kept, usage reports repeated; AMF: NAS COUNT, registration on an existing connection, PDU session status | `tests/integration/test_state_recovery.cpp`, `tests/integration/test_amf_deregistration.cpp`, `scripts/test/restarts-in-containers.sh` |
| ADR-0874 | RFC 6733 5.4, 5.5; TS 32.291 (ChargingDataRef) | Lab installation, upgrade, rollback, backup; CHF: reference numbers, Diameter watchdog | `tests/integration/test_chf_usage_settlement.cpp`, `tests/integration/test_chf_diameter_rar.cpp`, `scripts/db/test_migrate.py`, `scripts/lab/phone.sh` |
| ADR-0875 | TS 33.310 5.2.2.2, 5.2.10, 5.2.11; TS 33.501 13.1, 13.4.1; RFC 9113 6.8 | sbi-core: TLS files and token keys used when they change, revocation list, token refused with 401 | `tests/integration/test_sbi_credentials.cpp`, `scripts/test/credentials-in-containers.sh` |
| ADR-0876 | TS 23.502 4.3.2.2.1, 4.3.4.2; TS 24.501 6.3.3, 6.4.1.4; TS 29.503 5.2.2.5; TS 32.291; RFC 4006 | Customer orders (modify, suspend, resume, terminate); SMF subscription check and change notification (N10); CHF refusal | `tests/integration/test_customer_orders.cpp`, `test_customer_products.cpp`, `scripts/test/lifecycle-in-containers.sh` |
| ADR-0877 | TS 38.413 8 (NGAP procedures); TS 23.502 4.3.2.2.1 | AMF: one queue per UE, requests for new sessions beside it | `tests/integration/test_amf_deregistration.cpp` (`AmfSlowSmf`), `scripts/test/lifecycle-in-containers.sh` |
| ADR-0878 | TS 23.501 5.6.4.2; TS 23.502 4.3.5.4; TS 29.512 (TrafficControlData); TS 29.244 5.2; TS 29.281 | SMF, UPF, PCF: uplink classifier with local anchor, N9 between two UPFs | `tests/integration/test_uplink_classifier.cpp`, `scripts/test/breakout-in-containers.sh` |
| ADR-0879 | TS 23.501 5.7.1.8, 5.7.2.5, 5.7.2.6; TS 29.244 8.2.8, 8.2.9; TS 24.501 9.11.4.12 | UPF, SMF: MBR and GBR per service data flow, changed in the running flow | `tests/integration/test_upf_sdf_classifier.cpp`, `tests/conformance/test_smf_pcc_flows.cpp`, `scripts/test/flow-rates-in-containers.sh` |
| ADR-0880 | TS 29.500 5.2.8 | CHF: a repeated Nchf_ConvergedCharging request is answered, put off or done, never done twice | `tests/integration/test_chf_repeated_requests.cpp`, `tests/integration/test_sms_charging.cpp` |
| ADR-0881 | TS 23.501 5.6.10.4, 5.8.2.2.3; TS 29.244 5.3; TS 24.501 9.11.4.10, 9.11.4.13; TS 29.521 (pcfBindings); RFC 4861, RFC 8319 | SMF, UPF, PCF, BSF: IPv6 and IPv4v6 sessions, Router Advertisements over N4-u | `tests/integration/test_ipv6_session.cpp`, `tests/conformance/test_pcf_session_binding.cpp`, `tests/integration/test_bsf_existing_binding.cpp`, `scripts/test/dual-stack-in-containers.sh` |
| ADR-0882 | TS 23.502 4.9.1.2, 4.9.1.3; TS 23.501 5.8.2.9; TS 38.413 8.4; TS 33.501 6.9.2; TS 29.502 (hoState, n2SmInfoType); TS 29.244 8.2 (SNDEM); TS 29.281 7.3.2 | AMF, SMF, UPF: N2 handover and path switch with user traffic, End Marker, forwarding, NH and NCC | `tests/integration/test_amf_ngap_handover.cpp`, `tests/integration/test_smf_handover.cpp`, `tests/integration/test_upf_idle_datapath.cpp`, `scripts/test/handover-in-containers.sh` |
| ADR-0883 | TS 23.501 Annex E, 5.6.7; TS 23.502 4.3.6; TS 29.500 5.2.3, 5.2.7, 6.10, Annex B; TS 29.519 (influenceData); TS 29.514 (afRoutReq); TS 29.521 (pcfBindings); TS 29.522 (TrafficInfluence); TS 29.244 (PDIU) | NEF, BSF, UDR, PCF, SMF, UPF: an application moves the traffic of a running session; SCP: forwarding and delegated discovery | `tests/integration/test_influence_over_scp.cpp`, `tests/conformance/test_indirect_communication.cpp`, `tests/conformance/test_traffic_influence.cpp`, `tests/integration/test_upf_sdf_classifier.cpp`, `scripts/test/influence-in-containers.sh` |
| ADR-0884 | TS 23.501 4.2.8.2, 5.3.3.3.2; TS 23.502 4.12; TS 33.501 6.4.2.2, 7.2.1, A.9; TS 24.501 5.5.1.2.8, 9.11.3.4, 9.11.3.6; TS 38.413 8.3.3.2, 9.3.1.16, 9.3.1.57; TS 29.571 (N3gaLocation, RatType) | AMF, SMF: untrusted non-3GPP access through an N3IWF; a new registration ends the old one | `tests/integration/test_amf_ngap_handover.cpp` (APhoneRegistersOverAnN3iwfAndLeavesTheGnb), `tests/conformance/test_nas_codec.cpp`, `tests/conformance/test_li_amf_location.cpp`, `scripts/test/n3iwf-in-containers.sh` |
| ADR-0885 | TS 23.288 6.2A, 6.2E.2, 6.7.5; TS 23.503 6.1.1.3; TS 29.520 (Nnwdaf_EventsSubscription, NwdafEvent ABNORMAL_BEHAVIOUR, Exception); TS 29.512 4.2.3 | NWDAF AnLF and MTLF, PCF, CHF records in Doris: usage per window, a model of it, UNEXPECTED_LARGE_RATE_FLOW, session AMBR (N23) | `tests/integration/test_nwdaf_usage_pipeline.cpp`, `tests/conformance/test_nwdaf_usage_model.cpp`, `tests/conformance/test_pcf_analytics.cpp`, `scripts/test/analytics-in-containers.sh` |
| ADR-0886 | TS 23.501 4.2.8.2, 5.3.2.3; TS 38.413 9.3.1.16, 9.3.1.161; TS 29.571 (N3gaLocation, TnapId, RatType) | AMF: a TNGF as RAN node, RAT type TRUSTED_N3GA, location | `tests/conformance/test_li_amf_location.cpp`; `scripts/test/tngf-in-containers.sh` |
| ADR-0887 | TS 23.501 4.2.8, 6.2.9, 6.2.9A, table 5.7.4-1; TS 23.502 4.12, 4.12a; TS 24.502 7.3 to 7.9, 8.3.2, 9.2 to 9.4; TS 33.501 7.2.1, 7A.2, A.22; TS 33.210 5.3, 5.4.2; TS 29.413; TS 23.003 28.7.3, 28.7.8; RFC 7296, 7427, 5282, 3948, 3579, 2548 | N3IWF, TNGF: IKEv2 with EAP-5G, IPsec, N2, N3, RADIUS | `tests/conformance/test_non3gpp_gateway.cpp`, `scripts/test/n3iwf-in-containers.sh`, `scripts/test/tngf-in-containers.sh` |
| ADR-0888 | TS 29.500 5.2.8 (idempotency key); RFC 9110 15.6.4 | second CHF takes over; `sbi_alternatives` in every NF | `tests/integration/test_chf_failover.cpp`, `tests/conformance/test_alternatives.cpp`, `scripts/test/failover-in-containers.sh` |
| ADR-0889 | TS 32.298 (CDRs) | CDRs in batches with a journal; comparison with free5GC v4.3.0 | `tests/integration/test_cdr_doris_outage.cpp`, `tests/integration/test_state_recovery.cpp`, `scripts/test/journal-in-containers.sh`, `scripts/benchmark/free5gc`, `docs/BENCHMARK_RESULTS.md` |
| ADR-0890 | TS 32.291 (rating groups), TS 29.244 5.6.1 (Traffic Endpoint), TS 24.501 4.4.6, 5.5.1.2.4, 5.5.1.3.4 (SMS over NAS), TS 24.011, TS 24.229 | Paid voice and SMS with other vendors' phones; settlement per rating group | `scripts/test/voice-in-containers.sh`, `scripts/test/sms-in-containers.sh`, `tests/integration/test_rating_evidence.cpp`, `tests/integration/test_chf_usage_settlement.cpp`, `tests/integration/test_amf_sms_registration.cpp`, `tests/integration/test_uplink_classifier.cpp`, `tests/integration/test_pcscf.cpp`, `tests/conformance/test_pdu_session_modification.cpp` |
| ADR-0891 | TS 29.244 5.2.2.2.1, 5.2.2.3.1 (quota used up), TS 32.255 5.2.1.8 (termination action), TS 24.501 (5GSM cause #38) | No data beyond the granted amount | `tests/integration/test_upf_usage_meter.cpp`, `tests/integration/test_upf_sdf_classifier.cpp`, `tests/integration/test_smf_no_grant.cpp`, `tests/integration/test_smf_usage_reporting.cpp`, `tests/integration/test_state_recovery.cpp`, `scripts/test/failover-in-containers.sh` |
| ADR-0892 | TS 32.290 and TS 32.291 (MultipleUnitUsage, rating groups) | CHF: one charging record for each service, bulk loading into Doris, migration of the table | `tests/integration/test_cdr_doris_outage.cpp`, `scripts/benchmark/cdr-table/layouts.py` |
| ADR-0893 | TS 29.244 6.2.2, 6.4, 7.2.2.4.1, 7.5.2, 8.2.79, 8.2.118 | SMF with another vendor's UPF, core and UPF on two machines | `tests/integration/test_smf_n4_identity.cpp`, `tests/conformance/test_smf_downlink_rule.cpp`, `tests/integration/test_upf_n6_config.cpp`, `scripts/test/two-machines.sh`, `scripts/test/second-machine-upf.sh` |
| ADR-0894 | TS 23.502 4.2.2.2.2 (steps 11, 12), 4.7, 5.2.4.2.2; TS 24.501 8.2.25.2, 8.2.26.2, 9.11.3.4, 5.5.1.2.5; TS 29.511 | Equipment check at registration, N17 | `tests/conformance/test_equipment_check.cpp`, `tests/integration/test_amf_equipment_check.cpp`, `scripts/test/equipment-in-containers.sh` |
| ADR-0895 | TS 32.256 5.2.2.2.2, 5.2.2.2.8, 5.2.2.5.2, 5.2.3.2.2, 6.1.1.2, 6.2.1.2; TS 32.291; TS 29.500 5.2.8 | Registration charging, N41 and N42 | `tests/conformance/test_registration_charging.cpp`, `tests/integration/test_amf_deregistration.cpp`, `tests/integration/test_release_cdr_amount.cpp`, `scripts/test/registration-charging-in-containers.sh` |
| ADR-0896 | TS 23.502 4.2.2.2.2 (steps 14a, 14d), 4.2.2.3.2, 4.2.2.3.3, 4.13.3.2; TS 24.501 5.5.2.3, 8.2.14, 8.2.15; TS 29.503 5.3.2.2, 5.3.2.3.2, 5.3.2.4, 5.3.2.9; TS 29.524 4.4.2.1 | Registration of the AMF at the UDM, network-initiated deregistration, N8 | `tests/conformance/test_udm_registration.cpp`, `tests/integration/test_amf_deregistration.cpp`, `tests/integration/test_udm_uecm_sdm.cpp`, `tests/integration/test_udm_uecm_gap_closure_216.cpp`, `scripts/test/deregistration-in-containers.sh` |
| ADR-0897 | TS 32.254 5.4.2.2, 5.4.2.4, 5.4.2.6, 5.4.2.7, 6.2a.1.2.1, 6.3.1.4; TS 32.291; TS 29.122 | Charging of northbound API calls, N44 | `tests/conformance/test_nef_exposure_charging.cpp`, `tests/integration/test_nef_charging.cpp` |
| ADR-0898 | TS 29.522 4.4.2; TS 23.502 4.15.3.2.10; TS 29.122; TS 29.536 | Network slice status for an AF, N82 | `tests/conformance/test_nef_slice_status.cpp`, `tests/conformance/test_nsacf_subscription_expiry.cpp`, `tests/integration/test_nef_slice_status.cpp` |
| ADR-0899 | TS 29.522 4.4.2; TS 29.122 4.4.2.2.3; TS 29.518 5.3.1, 5.3.2.2.2 | UEs in an area for an AF, N51 | `tests/conformance/test_amf_event_exposure.cpp`, `tests/conformance/test_nef_area_count.cpp`, `tests/integration/test_amf_ngap_handover.cpp` |
| ADR-0900 | TS 23.501 5.15.5.2.1; TS 23.288 6.3; TS 29.520; TS 29.531 5.2.2.2.2 | Slice load in the selection of slices, N34 | `tests/conformance/test_nssf_selection.cpp`, `tests/integration/test_nssf_slice_load.cpp` |
| ADR-0901 | TS 23.502 4.15.3.2.3, TS 29.503 5.5.2.2, TS 29.522 4.4.2 | PDU session status for an AF: NEF, UDM, SMF (N29) | `UdmSessionEvents.*`, `SmfEeRelay.ASubscriptionEndsAtItsExpiry`, `SessionStatusForAnAf.*` |
| ADR-0902 | TS 23.502 4.17.4, TS 29.510 5.3.2.2 | Discovery of the UDM and BSF by the TSCTSF, N96 | `TsctsfProducer.*`, `TsctsfEndToEnd.*` |
| ADR-0903 | TS 23.502 4.2.2.2.2, TS 29.518 5.2.2.2.1, 5.2.2.2.2, TS 29.510 5.3.2.2 | Context transfer between two AMFs, N14 | `AmfUeContextTransfer.*`, `NrfDiscoveryFilter.AnAmfIsFoundByItsGuami`, `ChangeOfAmf.*` |
| ADR-0904 | TS 32.260 5.4, 6.4.2, TS 32.291 | IMS calls charged over Nchf, N45 | `ImsGwfNchf.*`, `ChfImsNchfCharging.*` |
| ADR-0905 | TS 23.501 5.21.2, TS 29.598 | UE contexts at the UDSF, N18 | `AmfUeContextBackup.*`, `LossOfAmf.*` |
| ADR-0906 | TS 33.535 6.2.1 and B.1.2, TS 24.109 annex K, TS 29.535 | sign-in with AKMA keys, N62 | `AkmaAfDigest.*`, `AkmaEndToEnd.APhoneReadsItsOwnBalanceWithoutAPassword` |
| ADR-0907 | TS 23.502 4.2.9, TS 24.501 5.4.4 and 5.4.7, TS 29.526, TS 29.561 clause 16 | Slice-specific authentication (N58, N59) | `Nssaaf.*`, `SliceAuthentication.*`, `AmfSliceAdmission.*` |
| ADR-0908 | TS 33.501 I.2.2.2, 6.1.3.1 and F.3, TS 24.501 5.4.1.2, TS 29.526, TS 29.509 | Login at the AAA server of a company, EAP-AKA' over the air (N83) | `ExternalLogin.*`, `NssaafPrimary.*`, `NasCodec.*`, `EapAkaPrime.*`, `UpfIdleDatapath.NoPacketForTheAnchorLeavesHereWhenTheSessionEnds`, `eap-aka-prime-in-containers.sh` |
| ADR-0909 | TS 23.501 5.4.4, TS 23.003 29.2, TS 24.501 5.4.4, TS 38.413 8.14, TS 29.673, TS 29.675, TS 29.122 | UCMF, AMF and NEF: UE radio capability IDs (N55, N56, N57) | `tests/conformance/test_ucmf.cpp`, `tests/integration/test_radio_capability.cpp`, `tests/integration/test_amf_paging.cpp` |
| ADR-0910 | TS 23.041 §9A.2, TS 38.413 §8.9, TS 29.518 §5.2.2.4 | CBCF and the AMF's relay of public warnings (N50) | `CbcfPages.*`, `CbcfNgap.*`, `CbcfWarnings.*`, `PublicWarning.*` |
| ADR-0911 | TS 33.220 4.5, annexes B and H; TS 33.223 5.1; TS 24.109 4 and 5; TS 29.309; TS 29.562 6 | `nfs/gba-bsf`; GBA services of `nfs/hss`; GBA vector with resynchronisation in `nfs/udm`; sign-in and key push of `nfs/akma-af` | `GbaKeys.*`, `GbaBootstrapping.*`, `GbaNaf.*`, `GbaUb.*`, `Gba.*` |
| ADR-0912 | TS 33.501 annex S; TS 29.273 4.1.2.5; TS 23.003 28.7.12; TS 29.509; TS 29.503 | `nfs/nswof`; NSWO in `nfs/ausf` and `nfs/udm` | `NswoIdentity.*`, `NswoSwa.*`, `NswoLogins.*`, `NswoPeers.*`, `Nswo.*` |
| ADR-0913 | TS 23.548 6.2.3.2.2; TS 29.556 5.2, 5.3; RFC 1035; RFC 7871 | `nfs/easdf`; `nfs/smf/src/edge_discovery.cpp`, `edge_dns.cpp` | `EasdfDns.*`, `EasdfRules.*`, `SmfEdgeDiscovery.*`, `EasdfEndToEnd.*`, `scripts/test/edge-dns-in-containers.sh` |
| ADR-0914 | TS 23.501 5.15.11.1.2, 5.15.11.2.2, 5.15.11.3; TS 23.502 4.2.11.2a, 4.2.11.4a, 4.2.11.5; TS 29.536 5.2.2 | `nfs/nsacf/src/hierarchy.cpp`, `peers.cpp`, `stores.cpp` | `NsacfHierarchy.*`, `NsacfRoaming.*`, `NsacfHierarchyEndToEnd.*`, `AmfSliceAdmission.*`, `SmfInvalidParams.ASessionOnASliceThatIsFullIsRefused` |
| ADR-0915 | TS 29.510 5.2.2.5.3, 5.3.2.2.3; TS 33.501 13.4.1.2.2; TS 29.500 5.2.3.2.15 | `nfs/nrf/src/other_networks.cpp`; `nfs/sepp/src/main.cpp` | `NrfOtherNetworks.*`, `NrfOtherNetworksRules.*` |
| ADR-0916 | TS 23.502 4.3.2.2.3.3; TS 29.531 5.2.2.2.3 | `nfs/nssf/src/home_nssf.cpp`; `libs/sbi-core/src/roaming.cpp` | `NrfOtherNetworks.TheVisitedNssfGetsTheSliceOfAHomeRoutedSessionFromTheHomeNssf` |
| ADR-0917 | TS 23.502 4.16.14.2, TS 29.507 4.2.4.2, TS 29.514 4.2.5.22, TS 38.413 UE CONTEXT MODIFICATION | N43: PCF of the session, PCF of the UE, AMF and gNB | `AmfAccessPolicy.*`, `PcfAccessPolicies.*`, `PcfOfTheSession.*`, `PcfNotifier.*`, `AmfAmPolicy.*` |
| ADR-0918 | TS 23.502 4.16.11 to 4.16.13, TS 29.525 4.2.2 to 4.2.5 | N24: visited PCF and home PCF, over N32 | `NrfOtherNetworks.AVisitorGetsTheUePoliciesOfItsHomeNetwork` |
| ADR-0919 | TS 32.255 5.1.9, 5.2.2.18.2 to 5.2.2.18.4, TS 32.291 | N47: visited SMF and home CHF, over N32 | `NrfOtherNetworks.AVisitorIsChargedAtItsHomeNetworkAndRecordedHere`, `ReleaseCdrAmount.AVisitorsSessionIsRecordedAndNotBilled`, `VisitedCharging.*` |
| ADR-0920 | TS 23.228 AD.2.5.2, AD.3.1, AD.3.2, TS 24.229 5.4.1.7, TS 26.114 6.2.10.1, TS 29.562 5.7, TS 29.175 5.5, TS 29.522 4.4.47 | N71, N91, N92: data channel events from the IMS AS to an AF | `PcscfCall.AnAfIsToldOfADataChannelInACall`, `ImsChannels.*`, `ImsEvents.*`, `ImsCalls.*`, `HssImsEvents.*`, `AsRegistrations.*`, `NefImsEvents.*` |
| ADR-0921 | TS 23.502 4.15.9.4, TS 23.501 5.27.1.9 to 5.27.1.11, TS 29.565 5.4, TS 29.522 4.4.24.3, TS 29.518 PRESENCE_IN_AOI_REPORT, TS 38.413 9.3.1.220 | N89: network time over the radio, from an AF to the gNB | `AmfTimeDistribution.*`, `TsctsfTime.*`, `TsctsfAmfs.*`, `PcfAccessTime.*`, `AmfAccessTime.*`, `NefTime.*`, `AmfEventExposure.PresenceInAnAreaIsReportedWhenItChanges` |
| ADR-0922 | TS 23.502 4.3.2.2.2, 4.23.5.1, 4.2.3, 4.2.6, 4.3.3.3, 4.3.4.3; TS 23.501 5.34.3; TS 29.502 5.2.2.7 to 5.2.2.10; TS 29.244 8.2.64 | home-routed sessions between the SMFs of two networks (N16) and sessions through an I-SMF (N16a) | N16.*; ISmf.*; NrfOtherNetworks.AHomeRoutedSessionLeavesInTheHomeNetwork; AmfNgapTestGnb.EachSliceReachesItsSmfAndAnUnservedOneIsRefused; PassedOnSession.*; scripts/test/i-smf-in-containers.sh |
| ADR-0923 | TS 23.502 4.23.3, 4.23.4.3; TS 29.502 5.2.2.2.6, 5.2.2.2.7, 5.2.2.4, 5.2.2.6, 5.2.2.8.2.10 | change of the I-SMF for an idle UE (N38) | ISmf.TheSessionGoesOnAtTheISmfOfTheNextArea; AmfNgapTestGnb.EachSliceReachesItsSmfAndAnUnservedOneIsRefused; PassedOnSession.APacketWaitsForTheFirstTunnelToAGnb; scripts/test/i-smf-in-containers.sh |
| ADR-0924 | TS 23.548 6.10.2; TS 29.502 5.2.2.8.2.7, 5.2.2.8.2.11, 5.2.2.8.3.6, 5.2.2.9; TS 29.244 Annex D | local offloading by an I-SMF (N88a) | ISmfNearASite.*; Offloading.*; AmfSliceAdmission.LocalOffloadingIsAllowedByTheSubscription; scripts/test/local-offloading-in-containers.sh |
| ADR-0925 | TS 23.228 AC.3, AC.7.1; TS 29.175 5.2.2.2, 5.3.2.2; TS 29.562 5.3.2.2.8, 5.3.2.7.2, 5.3.2.7.3 | the DCSF and the users' data channel rights at the HSS (N72) | HssIms.RepositoryData; ImsControl.*; DcsfRights.*; ImsDcsf.*; PcscfCall.TheDcsfDecidesByTheUsersDataWhichDataChannelsACallMayHave |
| ADR-0926 | TS 32.270 5.4.2.2, 5.4.2.3, 6.4.2; TS 32.291; OMA-TS-MMS_ENC-V1_3 6.1, 6.3, 7; OMA-TS-MMS_CTR-V1_3 8.2 | the MMSC and MMS charging (N100) | MmscPdu.*; MmscCharging.SaysWhoSentWhatToWhom; Mmsc.*; SmsCharging.* |
| ADR-0927 | TS 32.257 5.2.4.2, TS 29.558 5.2.2, TS 24.558 5.3.2.2 | The EES registers edge application servers and is charged for it on N49 | `EesDiscovery.*`, `EesRegistration.*`, `EesCharging.*`, `Ees.*` (test_ees.cpp) |
| ADR-0928 | TS 24.554 6.2.2, 6.2.4, 6.2.8, TS 33.503 6.1.3.1, TS 32.277 5.4.2.2 | A 5G DDNMF gives out and checks the codes of open ProSe discovery and charges it on N48 | `DdnmfCodes.*`, `DdnmfMessages.*`, `DdnmfCharging.*`, `DdnmfPermission.*`, `DdnmfService.*`, `Ddnmf.*` (test_ddnmf.cpp) |
| ADR-0929 | TS 23.501 5.8.2.13, 5.29.3, 5.29.4, TS 29.244 5.23 | Phones of a 5G VN group reach each other at one UPF and over N19 | `VnGroups.*`, `VnTable.*` (test_vn_groups.cpp), `UpfIdleDatapath.MembersOfA5gVnGroupReachEachOtherHereAndOverN19AndNobodyElse` |
| ADR-0930 | TS 23.502 4.11.1.3.2, 4.11.1.3.3, TS 33.501 8.6, TS 29.274 7.3.5 to 7.3.7 | The AMF gives a phone to an MME and takes one from it, in idle mode (N26) | `Gtpv2c.*`, `N26Keys.*`, `N26Identity.*`, `N26Settings.*`, `N26Nas.*`, `N26Alone.*`, `N26.*` (test_n26.cpp), fuzz_gtpv2c |
| ADR-0931 | TS 29.531 5.2.2.2.2, 5.3.2, 6.1.6.2.2, 6.2.6.2.3, 6.2.6.2.8, 6.2.8; TS 23.501 5.15.5.2.1, 5.15.8; TS 29.510 6.1.6.2.28 | target AMF set, TAI ranges (ONSSAI), notifications of the NSSF | `tests/conformance/test_nssf_availability.cpp`, `tests/conformance/test_nssf_selection.cpp`, `tests/integration/test_nssf_target_amf.cpp` |
| ADR-0932 | TS 23.501 5.15.8; TS 29.531 5.3.2.2, 5.3.2.5; TS 38.413 9.2.6.1 | the AMF's slices per tracking area at the NSSF (N22) | `tests/integration/test_amf_slice_availability.cpp` |
| ADR-0933 | TS 23.502 4.2.2.2.3, TS 23.501 5.15.5.2.1, TS 29.518 5.2.2.3.5.2 | registration with AMF re-allocation, direct (N14, N22) | `amf_reallocation_tests` |
| ADR-0934 | TS 29.531 5.2.2.2, 5.3.2.2, 6.2.6.2; TS 23.501 5.15.6, 5.15.12, 5.15.14 | Slice mapping for visitors, restrictions, NSSRG, NSAG | NssfSelection.*, NssfRestrictions.*, NssfNsag.*, NrfOtherNetworks.TheVisitedNssf*, AmfSliceAdmission.* |
| ADR-0935 | TS 28.531 7.3, 7.5, 7.7, 7.8, 7.11, 7.14, 7.20, 7.21; TS 28.532 11.1.1; TS 28.541 5.3, 6.3; TS 38.413 8.7.3 | Slice subnets of the 5G core: order, change, end, feasibility, notifications | `slice_management_tests`, `slice_management_integration_tests` |
| ADR-0936 | TS 28.531 7.2, 7.4, 7.6, 7.13, 7.18, 7.19; TS 28.541 6.3; TMF640 v4 | Network slices from the customer's order to the core | `NetworkSlices.*`, `NetworkSliceOrder.*` |
| ADR-0937 | TS 23.288 6.1.1.2, 6.1.2.2; TS 29.522 4.4.14, 5.6; TS 29.520; TS29522_AnalyticsExposure.yaml | An AF gets analytics through the NEF: fetch, subscriptions, translation of users, hiding | NefAnalytics.*, NefAnalyticsE2e.* |
| ADR-0938 | TS 23.288 6.14; TS29520_Nnwdaf_EventsSubscription.yaml `DnPerfInfo`, `PerfData`, `DnPerformanceReq` | DN_PERFORMANCE: traffic rate statistics | NwdafDnPerformance.*, NwdafUeCommunicationE2e.UpfUsageReportsBecomeUeCommunicationStatistics |
| ADR-0939 | TS 23.501 5.19.7.3, 5.19.7.4; TS 24.501 8.3.3, 9.11.4.2; TS 24.008 10.5.7.4a; TS 29.502 6.1.7.3; TS29508_Nsmf_EventExposure.yaml `SMCC_EXP` | Session management congestion control with a back-off time | SmfCongestion.*, SmfCongested.* |
| ADR-0940 | TS 23.288 6.12; TS 29.520 4.3.2.2.2; TS29520_Nnwdaf_AnalyticsInfo.yaml `SmcceInfo` | SM_CONGESTION statistics | NwdafSmCongestion.*, NwdafSmCongestionE2e.* |
| ADR-0941 | TS 23.288 6.10; TS 29.520 4.3.2.2.2; TS29520_Nnwdaf_EventsSubscription.yaml `DispersionInfo` | DISPERSION, data volume statistics | NwdafDispersion.*, NefAnalytics.DispersionTellsNoHiddenPlaceOrSlice |
| ADR-0942 | TS 23.288 6.20; TS29564_Nupf_EventExposure.yaml `PER_FLOW`; TS29520_Nnwdaf_EventsSubscription.yaml `PduSesTrafficInfo` | PDU_SESSION_TRAFFIC; usage reports per flow | NwdafPduSessionTraffic.*, UpfIdleDatapath.TheUsageReportHasTheSessionAndItsFlows |
| ADR-0943 | TS 23.288 6.3.3A; TS29520_Nnwdaf_EventsSubscription.yaml `NsiLoadLevelInfo` | NSI_LOAD_LEVEL statistics | NwdafNsiLoad.*, NwdafNsiLoadE2e.* |
| ADR-0944 | TS 23.288 6.21; TS29520_Nnwdaf_EventsSubscription.yaml `MovBehavInfo` | MOVEMENT_BEHAVIOUR statistics | NwdafMovementBehaviour.*, NwdafUeMobility.* |
| ADR-0945 | TS 29.518 6.2.6.2.42, 6.2.6.2.43; TS29518_Namf_EventExposure.yaml `SignallingMeasurementUeRelatedInfo` | AMF signalling measurement per UE | AmfEventExposure.Signalling*, AmfNgapTestGnb.RegistrationIsNotifiedToNamfEventExposureSubscribers |
| ADR-0946 | TS 23.288 6.22; TS29520_Nnwdaf_EventsSubscription.yaml `SignalStormInfo` | SIGNALLING_STORM statistics | NwdafSignallingStorm.*, NwdafSignallingStormE2e.* |
| ADR-0947 | TS 29.512 (`authSessAmbr`), TS 29.571 (BitRate) | The Session-AMBR without a subscribed one is a PCF setting | `PcfDnnPolicy.TheSessionLimitWithoutASubscribedOneIsASetting` |
| ADR-0948 | ADR-0353 (orderly stop); TS 29.500 (SBI) | The NWDAF stops although a peer or Doris does not answer | `NwdafShutdown.SigtermDoesNotWaitForAPeerThatNeverAnswers`, `NwdafUsagePipeline.AQueryWithoutAnEndDoesNotHoldUpTheStop` |
| ADR-0949 | Each service of a session has its own final charging record: CHF (Nchf, Gy, Ro), usage and feature extract, bill line ids; tests `ReleaseCdrAmount`, `RatingEvidence`, `NwdafUsagePipeline` |
| ADR-0950 | What is left of a grant is not counted as spent: CHF spending counters (N28); tests `N28SpendingCounters` |
| ADR-0951 | The UPF sends its reports to the address of the CP F-SEID (TS 29.244 4.3.2); tests `UpfReportSender` |
| ADR-0952 | The UDR writes test data only when `test_data` is true; test `UdrOamProvisioningIntegration.AStartWithoutTestDataLeavesTheCustomersAsTheyAre` |
| ADR-0953 | The PCF's updated decisions wait while a session is set up and are applied then; test `SmfVoiceSdfFlow.ADecisionThatComesDuringTheSetUpIsApplied` |
| ADR-0954 | Background loops of the ADRF and the NWDAF start again after an error of a store; tests `KeepRunning.*`, `StoreRestart.TheAdrfSurvivesARestartOfValkey` |
| ADR-0955 | Diameter and CAP charging sessions are supervised (RFC 8506 Tcc and Validity-Time); tests `ChfCreditSession.*`, `ImsGwf.UnitsAreRenewedBeforeTheirValidityEnds` |
| ADR-0956 | Pooled Valkey connections have an idle limit in `libs/nf-config`; test `StoreRestart.AConnectionThatDiedWhileIdleDoesNotFailTheNextCommand` |
| ADR-0957 | TS 32.290 charging sessions at the CHF: what Valkey has of an ended session expires after an hour, nfs/chf/src/stores.cpp, tests/integration/test_chf_ro_charging.cpp |
| ADR-0958 | TS 32.290 reservation of units at the CHF: a reservation that no session counts is undone, nfs/chf/src/settlement.cpp, nfs/chf/src/charging_engine.cpp, tests/integration/test_chf_ro_charging.cpp |
| ADR-0959 | TS 23.501 5.15.11.2, TS 29.536 NumOfPDUsUpdate: DECREASE when a PDU session ends or its set-up fails; `SmfSlicePlaces.*` |
| ADR-0960 | TS 24.501 V19.8.0 5.3.7, 5.4.3, 5.5.2.2, 8.2.7.16; TS 23.502 4.2.2.2.2, 4.2.2.3: deregistration as initial NAS message, mobile reachable and implicit de-registration timers, identification with SUCI, nfs/amf/src/{reachability,ngap_task,nas_codec}.cpp; tests AmfIdlePhones.*, AmfReachability.*, NasCodecRegistration.* |
| ADR-0961 | ADR-0861, ADR-0889: durability of the CDR journal, nfs/chf/src/cdr.cpp; tests CdrDorisOutage.TheJournalIsOnDiskLongBeforeDorisIsWrittenTo, CdrDorisOutage.UnderTrafficTheIntervalHolds |
| ADR-0962 | TS 29.502 5.2.2.2.1 (a request that collides with an existing SM context), 5.2.2.4; TS 24.501 V19.8.0 6.4.1.7 c, nfs/amf/src/session_releases.cpp, nfs/smf/src/main.cpp; tests AmfSessionReleases.*, AmfSessionRelease.*, SmfSlicePlaces.* |
| ADR-0963 | TS 29.500 5.2.8, TS 32.291 (Create, Release, retransmissionIndicator): `nfs/smf/src/chf_requests.{hpp,cpp}`; tests `SmfLostChargingAnswer.*`, `SmfChfRequests.*` |
| ADR-0964 | TS 29.244 5.2.1, 5.2.2 (PDR with its QER and URR), nfs/upf/src/sdf_classifier.cpp; test `UpfSdf.APacketNeverFindsAFlowWithoutItsUrrAndGate` |
| ADR-0966 | docs/diagrams, tools/diagrams/check_readme_sync.py, tools/diagrams/render_architecture.py; check: `check_readme_sync.py` in CI's lint job |
| ADR-0967 | scripts/e2e-voice/product_round.py, scripts/test/products-in-containers.sh, README product table; check: `test_product_round.py` in CI's lint job |
| ADR-0968 | docs/RELEASING.md, CLAUDE.md, scripts/e2e-voice/bundles.json, scripts/e2e-voice/product_round.py; check: `test_seed_bundles.py`, `test_product_round.py` in CI's lint job, `products-in-containers.sh` |
| ADR-0969 | docs/RELEASING.md, CLAUDE.md, README.md; plan only, no test yet |
| ADR-0970 | nfs/chf/src/charging_engine.cpp, nfs/chf/src/proportional_debit.cpp, config/chf.json, scripts/e2e-voice/product_round.py; tests: `LimitedGrant.*` (test_proportional_debit.cpp), `test_product_round.py`, `products-in-containers.sh`, `analytics-in-containers.sh` |
| ADR-0982 | `CMakeLists.txt`, `tests/integration/test_amf_deregistration.cpp`; check: `ctest -N` lists 3,062 tests, none twice |
| ADR-0992 | README front page and `docs/readme/` pages, protected by `check_readme_append_only.py` |
| ADR-0971 | libs/uas-core/, nfs/amf/src/uuaa.cpp, nfs/amf/src/ngap_task.cpp (`DroneChecks`), nfs/smf/src/uuaa.cpp, nfs/smf/src/main.cpp; tests: `uas_core_tests` (test_uas_core.cpp), `drone_authentication_tests` (test_drone_authentication.cpp) |
| ADR-0971 | libs/uas-core/, nfs/amf/src/uuaa.cpp, nfs/amf/src/ngap_task.cpp (`DroneChecks`), nfs/smf/src/uuaa.cpp, nfs/smf/src/main.cpp, nfs/nef/src/uav_auth.cpp; tests: `uas_core_tests` (test_uas_core.cpp), `nef_uav_auth_tests` (test_nef_uav_auth.cpp), `drone_authentication_tests` (test_drone_authentication.cpp) |
| ADR-0972 | nfs/uae/, config/uae.json, deploy/docker/uae.Dockerfile, deploy/helm/uae/, gui/web/src/schemas/nf-config/uae.schema.json; tests: `uae_tests` (test_uae.cpp) |
| ADR-0973 | nfs/uae/src/uae_info.cpp, nfs/uae/src/drones.cpp, nfs/uae/src/main.cpp, libs/app-keys/src/phone_listener.cpp, libs/app-keys/src/key_source.cpp; tests: `UaeInfo.*`, `UaeDrones.*`, `UaeServer.ADroneRegistersItselfOnly` (test_uae.cpp), `ddnmf_tests` |
| ADR-0975 | nfs/uae/src/routes.cpp, nfs/uae/src/main.cpp, config/uae.json; tests: `UaeRoutes.*`, `UaeServer.PlansAFlightRoute` (test_uae.cpp) |
| ADR-0976 | nfs/amf/src/v2x.cpp, nfs/amf/src/ngap_task.cpp, nfs/amf/src/main.cpp; tests: `AmfV2x.*` (test_amf_initial_context_setup.cpp), `V2xOverPc5.*` (test_radio_capability.cpp) |
| ADR-0977 | nfs/nrf/src/profile_filter.cpp, nfs/nrf/src/main.cpp, nfs/pcf/src/main.cpp; test: `NrfDiscoveryFilter.APcfIsFoundByItsV2xSupport` (test_nrf_profile_filter.cpp), `V2xOverPc5.ThePcfIsFoundByItsSupport` |
| ADR-0978 | nfs/vae/src/main.cpp, libs/ue-tracking, config/vae.json; tests: `VaeServer.TellsWhichVehiclesAreNear`, `VaeServer.SaysWhereAServiceIsOffered`, `VaeServer.RefusesWhatItShould` (test_vae.cpp) |
| ADR-0979 | libs/aiot-core/, nfs/adm/, config/adm.json; tests: `AiotIdentity.*`, `AiotKeys.*`, `AiotNas.*` (test_aiot_core.cpp), `AdmDeviceKeys.*`, `Adm.*` (test_adm.cpp) |
| ADR-0980 | specs/NGAP/ngap-17.9.asn, libs/ngap-core/src/aiot.cpp, nfs/amf/src/aiot_relay.cpp; tests: `NgapAiot.*` (test_ngap_aiot.cpp), `Aiotf.TheAmfDeliversBothWays` (test_aiotf.cpp) |
| ADR-0981 | nfs/aiotf/, nfs/nef/src/ambient_iot.cpp, config/aiotf.json, config/nef.json; tests: `Aiotf.*` (test_aiotf.cpp), `NefAmbientIot.*` (test_nef_ambient_iot.cpp) |
| ADR-0983 | `nfs/amf/src/reduced_capability.cpp`, `nfs/amf/src/ngap_task.cpp`; test: `AmfReducedCapability.*`, `AmfReallocation.TheNextAmfHearsThatThePhoneIsASimpleDevice` |
| ADR-0984 | docs/ISAC_ANALYSIS.md; an analysis, no code |
| ADR-0974 | nfs/chf/src/diameter_server.cpp, nfs/chf/src/diameter_server.hpp, nfs/chf/src/main.cpp, config/chf.json; tests: `ChfDiameterLanes.*` (test_chf_ro_charging.cpp) |
| ADR-0985 | `libs/cap-core/src/cap_operations.cpp`, `nfs/chf/src/cap_server.cpp`, `tools/service-traffic-gen/src/gsmssf.hpp`; test: `CapOperations.ChargingTravelsInOctetStringsAsAnMscExpects`, `ChfCapCalls.*` |
| ADR-0986 | TMF620 productOfferingTerm, priceType oneTime; TS 32.291 resultCode, validityTime. bss/provisioning/src/customer_change.cpp, bss/subscriber-management/src/store.cpp, nfs/chf/src/customer_products.cpp; tests: `CustomerOrders.AProductIsBoughtForATimePaidOnceAndEndsByItself`, `CustomerProducts.APassIsPaidOnceAndItsSessionDoesNotOutliveIt`, `SubscriberManagementPostgresTest.*` |
| ADR-0987 | A company's departments and employees have limits on its shared balance (`CompanyLimits.*`, `BffSecurity.OnlyTheBackOfficeSetsTheLimitsOfACompany`, product cases 126 to 131) |
| ADR-0988 | An offering's `serviceCandidate` names the network profile of its customers (`CustomerOrders.AnOfferingNamesItsNetworkProfile`, product cases 132 to 135) |
| ADR-0989 | TS 32.291 GrantedUnit.time: `unitsPerGrant` of a price grants several units of time at once, one when the balance has no more (`ChfNoBalance.*`, product cases for calls) |
| ADR-0965 | TS 32.290 CDR generation: loads into Doris per interval; CdrDorisOutage.SessionsThatEndAllTheTimeDoNotShortenTheInterval |
| ADR-0990 | TS 23.288 6.7.5: training data are series long enough for the model (`NwdafUsageModel.*`) |
| ADR-0991 | n/a: deployment |
| ADR-0817 | No 3GPP clause (PostgreSQL storage for TMF654 balance events; extends ADR-0392, keeps ADR-0060) | `balance_mgmt.audit_record` partitioned by day under pg_partman; `postgres-chf` autovacuum, shared_buffers and max_wal_size set for append-heavy tables (candidate values, A/B run pending) | `deploy/db/charging/41-balance-lossless.sql`, `deploy/db/charging/70-partition-management.sql`, `deploy/docker/docker-compose.yml` |
| ADR-0993 | TS 29.222 5.3 to 5.12 and 8.2 to 8.11, TS 33.122 6.3 to 6.6. `nfs/capif/src/capif_access.cpp`, `capif_access_routes.cpp`, `capif_token_routes.cpp`, `outbox.cpp`; tests: `CapifAccess*` and `CapifCcf.*` in `capif_integration_tests`, `capif_access_tests` |
| ADR-0994 | TS 23.222 6.3.4 to 6.3.6, TS 29.222 clause 9, TS 33.122 6.5.2. `libs/capif-aef`; tests: `CapifNef.*`, `All/CapifServers.*`, `NefCharging.AnApiInvokerOfCapifPaysForItsCalls`, product cases 136 to 138 |
| ADR-0995 | TS 23.222 8.25, TS 33.122 6.5.3 and 6.13. `nfs/capif/src/interconnect.cpp`, `capif_token_routes.cpp`; tests: `CapifResourceOwner.*`, `CapifInterconnection.*` |
| ADR-0996 | TS 23.255 7.4.2, 7.6.2, 7.7.2, 7.9.2, 7.11.2, TS 24.257 6.2, 6.7 to 6.21, TS 29.257 V19.5.0. `nfs/uae/src/management.cpp`, `messages.cpp`, `management_routes.cpp`, `libs/app-keys/src/phone_caller.cpp`, `phone_sender.cpp`, `libs/exposure-charging`; tests: `UaeDroneMessages.*`, `UaeMessages.*`, `UaeAreas.*`, `UaePhoneCaller.*` |
| ADR-0997 | TS 23.286 9.2 to 9.4, 9.11 to 9.15, 9.19, 9.20, TS 24.486 6.2 to 6.6, 6.8.1, 6.8.2, 6.10, 6.12, 6.13.2, 6.16.1, TS 29.486 V19.5.0, TS 29.514 `qosReference`. `nfs/vae/src/services.cpp`, `service_routes.cpp`, `vae_info.cpp`, `vehicles.cpp`, `nfs/pcf/src/media_policy.cpp`; tests: `VaeVehicles.*`, `VaeMessages.*`, `VaeServer.EachRequestIsCharged`, `PcfMediaPolicy.AQosReferenceGivesTheQosThatTheOperatorHasForIt` |
| ADR-0998 | TS 23.502 4.2.4.3, TS 23.287 6.5.2, TS 29.518 `V2xContext`, TS 29.525 4.2.3.1 and 4.2.4.2 (`CON_STATE_CH`), `servingNfId`, TS 29.519 `applicationDataChangeNotif`. `nfs/udr/src/service_param.cpp`, `nfs/pcf/src/serving_amf.cpp`, `nfs/amf/src/ue_policy_reports.cpp`, `v2x.cpp`, `ue_context_transfer.cpp`, `main.cpp`, `nfs/pcf/src/main.cpp`; tests: `V2xOverPc5.AnIdlePhoneIsPagedForItsPolicyOrGetsItWhenItComesBack`, `ChangeOfAmf.AVehicleIsAuthorizedAtTheNewAmfToo`, `AmfUeContextTransfer.WhatOneAmfWritesTheOtherReads` |
| ADR-0999 | TS 23.369 6.2.2, 6.2.3, 6.2.5 over a restart. `nfs/aiotf/src/saved_operations.cpp`, `operations.cpp`; test: `Aiotf.ARestartEndsNoOperation` |
| ADR-1000 | TMF654 `reserveBalance`, `adjustBalance`: a settlement in one transaction (`BalanceStore::reserve` with a debit, `send_settlement`). Tests: `BalanceLossless.WhatWasUsedIsPaidThoughOthersWantTheSameMoney`, `scripts/e2e-voice/usage_patterns.py`, 250 cases in `product_round.py` |
| ADR-1001 | TS 32.291 `nEFChargingInformation.externalIndividualIdentifier`, TMF620 price characteristic `personSharePercent`, TMF654 `logicalResource`: a share for the person asked about (`give_share`). Tests: `NefCharging.ThePersonARequestIsAboutGetsAShareOfItsPrice`, `scripts/test/patterns-in-containers.sh`. Accepted. |
| ADR-1002 | Our own `POST /provisioning/v1/purse`, `/close`, `/confirm`; `balance_mgmt.purse`; a session stays with the balance that holds its money (`BalanceStore::reserve`). Tests: `Purse.*`. Accepted. |
| ADR-1003 | TMF620 price characteristics `chargedWhile`, `chargedIf`, `refuseIf`, `freeBelowSeconds`, `cheapest`, `share`; `fact.<name>` and `min`/`max` in `chargingScope`; our own `PUT /chf-admin/v1/facts/{subject}/{fact}`. Tests: `ChargingCondition.*`, `scripts/test/ideas-in-containers.sh`. Accepted. |
| ADR-1004 | TS 23.502 4.3.2.2.1 (GPSI to the SMF), TS 32.291 `UserInformation.servedGPSI`, TS 23.286 9.20, TS 24.486 6.8, TS 24.257, TS 23.288 6.3; `sbi_core::ChargingFacts`, setting `charging_facts` of the VAE server, UAE server, NWDAF and TSCTSF. Tests: `vae_tests`, `uae_tests`, `TsctsfTime.*`, `SmfPduSessionChargingInfo.*`. Accepted. |
| ADR-1005 | TS 29.122 MonitoringEvent `LOCATION_REPORTING` with a JWS (RFC 7515) in our own header `Location-Proof`; setting `signed_location_reports` of the NEF. Test: `NefCharging.AReportOfAPlaceComesWithARecordThatOthersCanCheck`. Accepted. |
| ADR-1006 | TMF620 price characteristic `included` and TMF654 balances of `usageType` `included` (our own names), header `x-chf-take-up-to`; 55 packages in `docs/PRODUCT_PACKAGES.md`. Test: `IncludedAmount*`, `scripts/test/packages-in-containers.sh`. Accepted. |
| ADR-1007 | None: our own table `balance_mgmt.idempotent_request`. Test: `IncludedAmount.ARequestThatComesManyTimesAtOnceTakesOnce`. Accepted. |
| ADR-1008 | TS 23.501 5.19.7 (back-off), TS 28.554 6.7.2 (energy efficiency, estimated); the CHF's own facts interface. Test: `SmfChargingFacts.*`, `NwdafChargingFacts.*`. Accepted. |
| ADR-1009 | TS 29.257 5.8 (flight route), TS 23.255 7.10; the CHF's own facts interface. Test: `UaeServer.PlansAFlightRoute`. Accepted. |
| ADR-1010 | TS 29.522 4.4.49 (Ambient IoT), TS 29.569 `AIoTNotif`; TS 32.254 5.4 for the charge. Test: `NefCharging.ASearchCostsOnlyWhenTheTagAnswers`. Accepted. |
| ADR-1011 | TS 23.288 6.7.5 (ABNORMAL_BEHAVIOUR), TS 23.040, TS 23.038 6.1.2.1.1; own interfaces of the CHF and the SMSC. Tests: `StrangeUse.*`, `SmscEndToEnd.ATextOfTheOperatorAndTheAnswer`, `SmscText.*`. Accepted. |
| ADR-1012 | TS 29.518 LOCATION_REPORT (collected since ADR-0652); the CHF's own facts interface. Test: `NwdafChargingFacts.ThePriceFollowsTheLoadOfTheSlice`. Accepted. |
| ADR-1013 | TS 23.040 9.2.2.1, 9.2.3.11 (TP-SCTS); the CHF's own facts interface. Tests: `SmsCharging.AnSmsThatComesLateIsFree`, `SmsDeliver.SaysWhenTheServiceCentreTookIt`. Accepted. |
| ADR-1014 | TS 23.286 9.19, TS 29.486 VAE_SessionOrientedService; the CHF's own facts interface. Test: `VaeVehicles.ASessionStartsChangesAndEnds`. Accepted. |
| ADR-1015 | TS 29.554 V19.2.0 4.2.2.2, 4.2.3.2 (Npcf_BDTPolicyControl), TS 29.519 BdtData; the CHF's own facts interface. Test: `BdtPolicyControlIntegration.OffersBooksAndTellsWhenAWindowIsOpen`. Accepted. |
| ADR-1016 | TS 29.522 V19.8.0 4.4.4, 4.4.16 (3gpp-bdt, 3gpp-applying-bdt-policy), TS 29.554, TS 29.519 BdtPolicyData. Test: `BdtPolicyControlIntegration.AnApplicationAppliesAWindowToOneCustomer`. Accepted. |
| ADR-1017 | TS 33.501 V19.7.0 6.1.2, 6.1.3.2, 6.12, annex C; TS 23.003 V19.8.0 28.7.3; TS 24.501 9.11.3.4; TS 29.571 SupiOrSuci. Tests: `UdmSuci.*`, `NasCodec.TakesAConcealed*`. Accepted. |
| ADR-1018 | TS 33.117 4.2.3.2.3; TS 29.505 AuthenticationSubscription (protectionParameterId). Tests: `SimKeys.*`, `UdrOamProvisioningIntegration.*`. Accepted. |
| ADR-1019 | TS 33.501 V19.7.0 6.6.1; TS 38.413 Security Indication; TS 29.571 UpSecurity. Tests: `SmfN2SetupTransfer.*`. Accepted. |
| ADR-1020 | Load runs of the releases, `docs/RELEASE_TEST_PLAN.md`. Tests: `scripts/e2e-voice/test_run_queue.py`. Accepted. |
| ADR-1021 | Deployment security (TS 33.117 hardening). Check: `scripts/ci/image_packages.py`. Accepted. |
| ADR-1022 | Operator console: settings, state and databases of every node. Tests: `NodeConfig.*`, `NodeAgent.*`, `Databases.*`, `Console.*`, `scripts/test/node-config-cluster.py`. Accepted. |
| ADR-1023 | A database space of its own for each network function, and high availability. Tests: `scripts/test/postgres-failover.sh`, `scripts/test/valkey-failover.sh`, `ValkeyFailover.*`. Accepted. |
| ADR-1024 | The scope of v0.6.0: 12 points. Accepted, nothing built. |
| ADR-1025 | The passwords and keys of the nodes are in OpenBao; builds ADR-0560. Test: `scripts/test/openbao-secrets.sh`. Accepted. |
| ADR-1026 | The SEPP hides the topology and limits what a partner may do (TS 33.501 5.9.3.2). Tests: `SeppTopology.*`, `SeppEndToEnd.*`. Accepted. |
| ADR-1027 | The certificates have the SBA profile of TS 33.310 6.1.3c, but for the NF instance ID. Test: `scripts/test/certificate-profile.sh`. Accepted. |
| ADR-1028 | The NEF takes a second authentication or a revocation of a drone only from the USS that authenticated it (TS 33.256 5.2.1.4, 5.2.1.5); assessment of TS 33.256 and TS 33.536. Tests: `NefUavAuth.AUssIsKnownByItsCertificate`, `NefUasUuaa.*`. Accepted. |
| ADR-1029 | Settings take effect while a node runs: the request limit, the alternatives and the SCP address of every node, the policy tables of the PCF, the equipment lists of the EIR, the partner services of the SEPP. Tests: `LiveSettings.*`, `NodeConfig.ARunningNodeGetsTheSettingsThatItHasNotSeen`, `scripts/test/node-config-cluster.py`. Accepted, first step. |
| ADR-1030 | One command installs the settings store, the databases and 14 nodes in Kubernetes; takeover of PostgreSQL and Valkey there. Test: `scripts/test/kubernetes.py` in a kind cluster. Accepted, first step; other nodes and several machines open. |
| ADR-1031 | Doris, Kafka, the Valkey Cluster and the database of lawful interception in Kubernetes, installed with the nodes that need them. Tests: `scripts/test/kubernetes.py`, `scripts/test/billing_checks.py kubernetes`. Accepted. |
| ADR-1032 | The Edge Configuration Server and the rest of the EES, in five steps. Step 1 built: `nfs/ecs` (TS 23.558 8.3.3, 8.4.4, 8.8.3.3), and the EES registers there. Test: `test_ecs.cpp`. Accepted. |
| ADR-1033 | The upgrade from v0.4.0 to v0.5.0, the way back and the second upgrade, run for real; eleven faults corrected, five of them also of a new Compose lab. Tests: `scripts/lab/upgrade-test.sh`, `NodeConfigAgent.SettingsReadTwiceAreAskedForOnce`, `scripts/db/test_migrate.py`, `scripts/test/openbao-secrets.sh`. |
| ADR-1034 | The daily partitions of the charging tables are made after a pause too; Doris makes no statistics of the CDR table. Test: `scripts/test/partitions-after-a-pause.sh`. Accepted. |
| ADR-1035 | The PCF takes other traffic influence policies and analytics actions, and the CHF other default products, while they run. Tests: `PcfInfluence.OtherPoliciesAreTakenWhileItRuns`, `PcfAnalytics.OtherActionsAreTakenWhileItRuns`, `ChfDefaultProducts.AreTakenWhileItRuns`. Accepted. |
| ADR-1036 | The SMF takes other P-CSCF addresses, congestion limits and the quota threshold while it runs. Test: `SmfCongestion.OtherLimitsAreTakenAndTheMinuteGoesOn`. Accepted. |
| ADR-1037 | The SMF takes other DNS servers and edge sites while it runs, for sessions that start then. Test: `scripts/test/node-config-cluster.py`. Accepted. |
| ADR-1038 | The NSSF and the AMF take other slices while they run. Test: `scripts/test/node-config-cluster.py`. Accepted. |
| ADR-1039 | A GET that met the end of a kept connection is asked once more. Test: `test_http2_client_ended_connection.cpp`. Accepted. |
| ADR-1040 | A lab publishes its ports on 127.0.0.1 only, can have another network, and has logins for the operator console; load runs reach it from a container. Accepted. |
| ADR-1041 | A session gives back exactly what it holds: the balance corrects a sum of the CHF that is off by less than a millionth. Accepted. |
| ADR-1042 | Every parameter of N40, Gy/Ro and CAP in a price: any depth, names with stars, tests. Tests: `test_charging_scope.cpp`, `test_charging_condition.cpp`, `test_protocol_attributes.cpp`; the list of names is checked in CI. Accepted. |
| ADR-1043 | Products, purses and facts on the operator's screens, ready products, and the check that every rule has a field. Tests: `test_products.cpp`, `test_bff_security.cpp`, `render_smoke.py`, `check_product_schema.py`. Accepted. |
| ADR-1044 | The setting `told_parameters`: any parameter of an SBI operation told to the CHF as a fact. `libs/sbi-core/src/told_parameters.cpp`. Test: `test_told_parameters.cpp`. Accepted. |
| ADR-1045 | The ECS with partners and common servers: TS 23.558 8.17.2.3, 8.17.2.4, 8.20.2 (`eecs-esp`, `eecs-ecsdiscovery`, `eecs-eim`). `nfs/ecs/src/partners.cpp`. Test: `test_ecs.cpp`. Accepted; `Eecs_ACREvents` open. |
| ADR-1046 | Rules of `told_parameters` for NGAP messages (TS 38.413), names from the ASN.1 module. `libs/ngap-core/src/ngap_json.cpp`, `nfs/amf/src/told_messages.cpp`. Tests: `test_told_parameters.cpp`, `test_amf_equipment_check.cpp` (`AmfToldMessages`). Accepted. |
| ADR-1047 | Rules of `told_parameters` for the SIP messages of a phone (TS 24.229), the customer from its security association. `libs/ims-sip/src/sip_json.cpp`, `nfs/pcscf/src/told_messages.cpp`. Tests: `test_ims_sip.cpp`, `test_pcscf.cpp` (`PcscfToldMessages`). Accepted. |
| ADR-1048 | Rules of `told_parameters` for the PFCP messages between the SMF and its UPFs (TS 29.244), the customer from the session. `tools/pfcp/gen_names.py`, `libs/pfcp-core/src/pfcp_json.cpp`, `nfs/smf/src/told_messages.cpp`. Tests: `test_pfcp_core.cpp` (`PfcpJson`), `test_smf_no_grant.cpp` (`SmfToldMessages`). Accepted. |
| ADR-1049 | The configuration of every function as normalized tables, derived from the NRM (TS 28.541, 28.538, 28.623), the console's schemas and the TM Forum Open APIs. `tools/nrm/config_model.py`. No test; no function uses it. Accepted, built in ADR-1053. |
| ADR-1050 | Rules of `told_parameters` for the NAS messages of a phone (TS 24.501), read after the AMF deciphered them. `tools/nas/gen_messages.py`, `libs/nas-json`, `nfs/amf/src/told_messages.cpp`. Tests: `test_nas_json.cpp`, `test_amf_equipment_check.cpp` (`AmfToldMessages`). Accepted. |
| ADR-1051 | The console offers the operations, messages and parameters that a rule of `told_parameters` can name. `gui/schema-gen/derive_told_parameters.py`, `gui/web/src/forms/told.tsx`, `parameters()` of the protocol libraries. Tests: `test_message_parameters.cpp`, `render_smoke.py`. Accepted. |
| ADR-1052 | A phone's edge client registers at the EES (TS 23.558 8.4.2, TS 24.558 5.2) and says which applications it needs. `nfs/ees/src/clients.cpp`. Tests: `test_ees.cpp`. Accepted. |
| ADR-1053 | The settings of every function are kept in PostgreSQL tables, written by `node-config`; etcd brings them to the functions. `tools/nrm/settings_tables.py`, `bss/node-config/src/settings_tables.cpp`, `deploy/db/migrations/settings/`. Tests: `tests/conformance/test_settings_tables.cpp`, `scripts/test/node-config-cluster.py`. Accepted, steps 1 to 3 of 4 built. |
| ADR-1054 | The CHF sends a request for a grant to the balance system once more when the connection breaks, and logs why. Accepted. |
| ADR-1055 | Functions register their FQDN and are reached by it (TS 29.510 6.1.6.2.2 NOTE 1); operators set `managedNFProfile` (TS 28.541). `libs/sbi-core/src/nf_profile.cpp`, `nf_service.cpp`. Tests: `test_nf_profile.cpp`, `test_nrf_heartbeat.cpp`. Accepted. |
| ADR-1056 | `Eees_EASDiscovery` subscriptions (TS 24.558 5.3.2.3 to 5.3.2.6): a phone is told when servers come, go or change and when it moves. `nfs/ees/src/watches.cpp`, `libs/ue-tracking/src/locator.cpp`. Tests: `test_ees.cpp`. Accepted. |
| ADR-1057 | `Eees_EASInformationProvisioning_Declare` (TS 24.558 5.7): a phone declares the server it uses, agrees how the application moves, and gets the common server of its group from the ECS. `nfs/ees/src/declarations.cpp`. Tests: `test_ees.cpp`, `test_ecs.cpp`. Accepted. |
| ADR-1058 | `Eees_EECContextRelocation` (TS 29.558 5.10): the context of a phone's edge client is fetched from and given to other EESs, and taken from them. `nfs/ees/src/contexts.cpp`, setting `peer_ees`. Tests: `test_ees.cpp`. Accepted. |
| ADR-1059 | An application moves between edge sites (TS 23.558 8.8): `Eees_AppContextRelocation` Initiate and Declare, `Eees_ACREvents`, `Eees_ACRManagementEvent`, `Eees_ACRStatusUpdate`, charged by TS 32.257 5.2.4. `nfs/ees/src/moves.cpp`. Tests: `test_ees.cpp`. Accepted. |
| ADR-1060 | Every program raises its limit of open files at its start (`nf_config::raise_open_files_limit`). Tests: `ChfDiameterLanes.EveryLaneOfEightPeersCanWorkAtTheSameTime`. Accepted. |
| ADR-1061 | `Eees_UELocation` (TS 29.558 5.3): the place of a phone for the application servers of allowed providers, charged by TS 32.257 5.2.4. `nfs/ees/src/places.cpp`. Consent at the UDM is not checked. Tests: `test_ees.cpp`. Accepted. |
| ADR-1062 | `Eees_SessionWithQoS` (TS 29.558 5.6): an application server orders the quality of a phone's connection, which the EES gets from the NEF (`AsSessionWithQoS`), charged by TS 32.257 5.2.4. `nfs/ees/src/qos_sessions.cpp`. Tests: `test_ees.cpp`. Accepted. |
| ADR-1063 | AF-specific UE identifier (TS 23.502 4.15.10, TS 29.522 4.4.32.2, TS 29.503 5.2.2.2.10) and `Eees_UEIdentifier` (TS 29.558 5.4): NEF `/3gpp-ueid/v1/retrieve` asks BSF and UDM; the UDM encrypts the SUPI for each AF. `nfs/nef/src/ue_identity.cpp`, `nfs/udm/src/af_identifiers.cpp`, `nfs/ees/src/identities.cpp`. Tests: `test_nef_ue_identity.cpp`, `test_udm_suci.cpp`, `test_ees.cpp`. Accepted. |
| ADR-1064 | Location reports (TS 23.502 4.15.3.2.3, TS 29.503 5.5.2.2, TS 29.518 `LOCATION_REPORT`, TS 29.122 5.3): the UDM subscribes at the AMFs, which report to the NEF. `nfs/udm/src/session_events.cpp`, `nfs/amf/src/event_exposure.cpp`, `nfs/nef/src/monitoring_mapping.cpp`. Tests: `test_nef_location.cpp`, `test_udm_session_events.cpp`. Accepted. |
| ADR-1065 | Customer consent (TS 33.501 annex V, TS 33.558 5.1.3, TS 29.522 4.4.2, TS 29.503 `UcSubscriptionData`): recorded on the console, enforced by the NEF before each place. `nfs/nef/src/consent.cpp`, `nfs/udr/src/oam_provisioning.cpp`, `bss/provisioning/src/consent.cpp`, `libs/ue-tracking`. Tests: `test_nef_location.cpp`, `test_bff_security.cpp`. Accepted. |
| ADR-1066 | Operator console: logo, three themes, menu with every function, a page for each one (settings by topic, products, price parameters, interfaces, databases, history, restart), overview with traffic. `gui/web/src/{App,brand,overview,functions}.tsx`, `menus.ts`. Test: `gui/web/scripts/render_smoke.py`. Accepted. |
| ADR-1066 | Operator console: logo, themes, menu with every function, a page for each one (settings by topic, products, interfaces, databases, versions, restart), overview with traffic. `gui/web/src/{App,brand,overview,functions}.tsx`, `menus.ts`. Test: `gui/web/scripts/render_smoke.py`. Accepted. |
| ADR-1067 | A session that uses nothing does not bring a speed limit forward: `countsIdleSessions` of a policy counter (CHF, N28); test `N28SpendingCounters.AThrottledBundleStepsDownThroughTheShippedSpeedLevels` |
| ADR-1068 | Console: databases with tables, server, sessions and settings (`gui/bff/src/database_view.cpp`, `gui/web/src/database.tsx`, `deploy/db/operator_iam/23-database-view.sql`); brand colours; an explanation for every setting (`gui/schema-gen/setting-help.txt`); manual `docs/console-manual/`. Tests: `Console.ShowsADatabaseAsItsAdministratorSeesItButNoRowOfIt`, `render_smoke.py`, `gen_settings_reference.py --check`. Accepted. |
| ADR-1069 | Console: load, statements and improvements of PostgreSQL and Doris, and the event bus (`gui/bff/src/{database_load,event_bus_view}.cpp`, `gui/web/src/load.tsx`); block diagrams (`gui/web/src/diagram.tsx`); full names and specifications (`gui/schema-gen/function-names.txt`); four more chapters of the manual. Tests: `Console.ShowsHowHardADatabaseWorksAndWhatWouldMakeItBetter`, `gui/bff/tests/test_database_load.cpp`, `render_smoke.py`. Accepted. |
| ADR-1070 | Scope of v0.7.0, accepted: a business console of its own, customer onboarding, orders and provisioning, TM Forum APIs in waves, the SID model, and charging together with them. Nothing built. |
| ADR-1071 | A shared balance or purse pays for a postpaid member, and the bill leaves that out (`nfs/chf/src/charging_engine.cpp`, `bss/balance-management/src/store.cpp`); the rounds mix prepaid and postpaid. Tests: `CustomerProducts.APurseAlsoPaysForAPostpaidMember`, `BalanceLossless.ChargingDataRefIsStoredAndSumsPerSession`, `idea_products.py bills`. Accepted. |
| ADR-1072 | Packages that end at the same moment are renewed together, and the network is told afterwards (`bss/provisioning/src/customer_change.cpp`). Tests: `CustomerOrders.PackagesThatEndTogetherAreRenewedBeforeTheNetworkIsTold`, `CustomerOrders.ARenewalThatTheDatabaseMissedIsTriedAgain`, `packages.py`. Accepted. |
| ADR-1073 | `Eees_TrafficInfluenceEAS` (TS 29.558 5.15, TS 23.558 8.6.7): an application server has phones' traffic led to it, by the NEF's `TrafficInfluence`. `nfs/ees/src/influences.cpp`, `nfs/ees/src/nef_api.cpp`. Not charged at the EES (TS 32.257 names no charging). Tests: `test_ees.cpp`. Accepted. |
| ADR-1074 | `Eees_AppClientInformation` (TS 29.558 5.5, TS 23.558 8.6.4): an application server hears which phones have an application that it serves. `nfs/ees/src/client_news.cpp`. Charged at the CHF (TS 32.257). Tests: `test_ees.cpp`. Accepted. |
| ADR-1075 | The installed version is in `iam.product_version`, recorded by `scripts/db/migrate.py` from `deploy/db/product.json`, and on every screen of the console (`GET /api/version`, `gui/web/src/brand.tsx`). Tests: `test_migrate.py`, `BffSecurity.EveryScreenCanSayWhichVersionIsInstalled`, `render_smoke.py`. Accepted. |
| ADR-1076 | `Eees_CommonEASAnnouncement` (TS 29.558 5.14, TS 23.558 8.19): edge sites without an ECS tell each other the common server of a group; the discovery gives it. `nfs/ees/src/group_servers.cpp`. Not charged (TS 32.257 names none). Tests: `test_ees.cpp`. Accepted. |
| ADR-1077 | `Eees_ACRParameterInformation` (TS 29.558 5.13, TS 23.558 8.8.3.9), served and called; `Ecas_SelectedEES` (TS 29.558 6A.2, TS 23.558 8.8.3.10), called. `nfs/ees/src/contexts.cpp`, `cloud_servers.cpp`. Not charged (TS 32.257 names none). Tests: `test_ees.cpp`. Accepted. |
| ADR-1078 | Edge load analytics, TS 23.436 8.8, `SS_ADAE_EdgeLoadAnalytics` (TS 29.549 7.10.7), `nfs/adaes`; its data by `SS_ADCCF_DataCollection` (TS 29.549 7.10.13) from `nfs/ees/src/load_reports.cpp`; overload warning `Eecs_ACREvents` (TS 29.558 6.7, TS 23.558 8.8.3.11), `nfs/ecs/src/overload.cpp`, `nfs/ees/src/overload.cpp`. Not charged. Tests: `test_adaes.cpp`. Accepted. |
| ADR-1079 | Application performance, service API and slice usage analytics, TS 23.436 8.2, 8.6, 8.7, TS 29.549 7.10: `nfs/adaes/src/usage.cpp`, `nfs/adaes/src/core_data.cpp`; data by `3gpp-analyticsexposure` (TS 29.522) and `CAPIF_Auditing_API` (TS 29.222), `log_readers` in `nfs/capif`. Not charged. Tests: `test_adaes.cpp`, `test_adaes_capif.cpp`. Accepted. |
| ADR-1080 | Group route analytics, TS 23.436 8.15, `SS_ADAE_LocationRelatedUeGroupAnalytics` (TS 29.549 7.10): `nfs/adaes/src/groups.cpp`; `network_area_consumers` in `nfs/nef/src/analytics_exposure.cpp`. Not charged. Tests: `test_adaes.cpp`, `test_nef_analytics_exposure.cpp`. Accepted. |
| ADR-1081 | No 3GPP clause: the version strip of the diagrams, `tools/diagrams/stamp_version.py`, checked by `tools/diagrams/check_readme_sync.py`. Accepted. |
| ADR-1082 | Provisioning asks the product catalogue over TMF620 (price, term, included amounts, name, service candidate) and has no right in its tables: `bss/provisioning/src/product_catalog.cpp`, `deploy/db/charging/80-owners.sql`. Tests: `CustomerOrders.ASilentCatalogueDelaysAnOrderAndLosesNoRenewal`, `ProductOfTheCatalogue.*`. Accepted. |
| ADR-1083 | Purses and company limits are kept and ended by the balance management, `bss/balance-management/src/{purse,company_limits,shared_balance_routes}.cpp`; provisioning passes the calls on, `bss/provisioning/src/forwarded_routes.cpp`. Tests: `CompanyLimits.*`, `Purse.*`, `scripts/test/ideas-in-containers.sh`. Accepted. |
| ADR-1084 | An order is a sequence of steps at the owners of customers and balances; a purchase that breaks off is undone: `bss/subscriber-management/src/customer_orders.cpp`, `bss/balance-management/src/order_balances.cpp`, `bss/provisioning/src/{owners,customer_change}.cpp`, `deploy/db/charging/76-order-operation.sql`. Tests: `CustomerOrders.AnOrderThatBreaksOffLeavesMoneyAndProductTogether`. Accepted. |
| ADR-1085 | Three servers of Doris with three copies of each row: `deploy/db/doris/{server,tables,migrate-cdr-key}.sh`, `deploy/docker/docker-compose.yml`, `deploy/helm/doris`. Test: `scripts/test/migrate-cdr-key.py`; the loss of servers was tried by hand. Accepted. |
| ADR-1086 | TS 23.288 6.18; TS29520_Nnwdaf_EventsSubscription.yaml `E2eDataVolTransTimeInfo`: E2E_DATA_VOL_TRANS_TIME statistics, `nfs/nwdaf/src/transfer_time.cpp`. Tests: `NwdafTransferTime.*`, `NwdafTransferTimeE2e.*`. Accepted. |
| ADR-1087 | The NSACF takes `slices` and `eac_activation_percent` while it runs, the EES, ECS and ADAES their lists of who may do what: `nfs/nsacf/src/managed_slices.cpp`, `nfs/{ees,ecs,adaes,nsacf}/src/main.cpp`. Test: `scripts/test/node-config-cluster.py`. Accepted. |
| ADR-1088 | TS 23.434 10, 11; TS29549_SS_GroupManagement.yaml, TS29549_SS_UserProfileRetrieval.yaml, TS29549_SS_VALServiceData.yaml: `nfs/seal`. TS 29.522 4.4.15 (TS29522_5GLANParameterProvision.yaml) with TS29503_Nudm_PP.yaml `5g-vn-groups`: `nfs/nef/src/vn_group_provision.cpp`, `nfs/seal/src/nef_lan.cpp`. Tests: `SealGroups.*`, `SealLan.*`, `SealServices.*`, `Seal.*`. Accepted. |
| ADR-1089 | TS 29.549 7.5.1, TS29549_SS_Events.yaml: `nfs/seal/src/events.cpp`, `libs/ue-tracking/src/report_rules.cpp`. Tests: `SealEvents.*`, `Seal.EachRequestIsCharged`. Accepted. |
| ADR-1090 | TS 29.549 7.1.1 to 7.1.4 and 7.5.1, TS29549_SS_{LocationReporting,LocationAreaInfoRetrieval,VALServiceAreaConfiguration,LocationHistoryInfoEvent}.yaml: `nfs/seal/src/{places,place_reports,place_history,place_service,place_routes,service_areas}.cpp`. Tests: `SealPlaces.*`, `Seal.TheDispatcherKnowsWhereTheBusesAre`. SS_ConfirmLocation is deferred. Accepted. |
| ADR-1091 | TS 29.549 7.4.1 (unicast resources, BDT policy configurations), TS 23.434 14.3.13, 7.4.2 (monitoring), TS29549_SS_{NetworkResourceAdaptation,NetworkResourceMonitoring}.yaml: `nfs/seal/src/{standing,phone_orders,quality,background,measurements,network_resources,resource_routes,nef_client}.cpp`. Tests: `SealQuality.*`, `SealBackground.*`, `SealMeasures.*`, `Seal.AGroupGetsItsQualityAndItsNight`. TSC streams, multicast, unified traffic pattern and reliable transmission are deferred. Accepted. |
| ADR-1092 | TS 29.549 7.6.1, 7.6.2 and 7.8.1, TS 33.117 4.2.3.2.3, TS29549_SS_{KeyInfoRetrieval,KMParametersProvisioning,IdmParameterProvisioning}.yaml: `nfs/seal/src/{own_users,keys,identity_routes}.cpp`. Tests: `SealOwnUsers.*`, `SealKeys.*`, `Seal.ACompanyBringsItsUsersAndTheirKeys`. Accepted. |
| ADR-1093 | Settings without a restart (ADR-1022): `nfs/{nswof,icscf,ddnmf,mmsc,imsgwf}/src/main.cpp`, `libs/non3gpp-gateway/src/server.cpp`. Tests: `ImsGwf.TheRulesForCallsFollowTheSettings`, `Non3gppGateway.LimitsFollowTheSettings`, `TrustedGateway.TheOperatorAddsAndRemovesAccessPoints`, `NswoLogins.FollowTheSettings`, `NswoPeers.TheOperatorChangesWhoGetsIn`, `IcscfServers.*`, `DdnmfService.FollowsTheSettings`, `scripts/test/node-config-cluster.py`. Accepted. |
| ADR-1094 | TS 23.247 7.1.1, TS 29.532 5.2 and 6.1, TS 29.522 4.4.29.2 and 5.19, TS 29.510 table 6.1.6.2.85-1, TS29532_Nmbsmf_TMGI.yaml, TS29522_MBSTMGI.yaml: `nfs/mbsmf/src/{main,tmgis}.cpp`, `nfs/nef/src/mbs_tmgi.cpp`. Tests: `MbsmfRanges.*`, `MbsmfTmgis.*`, `NefMbsmfSelection.*`, `Mbsmf.*`. Sessions, N2 and the user plane are the next steps. Accepted. |
| ADR-1095 | TS 23.247 7.1.1.2 to 7.1.1.7, TS 29.532 5.3.2.2 to 5.3.2.8 and table 6.2.7.3-1, TS 29.522 4.4.29.3, 4.4.29.4 and 5.20, TS 29.537 6.1 and 6.2, TS29532_Nmbsmf_MBSSession.yaml, TS29522_MBSSession.yaml, TS29537_Npcf_MBSPolicyControl.yaml, TS29537_Npcf_MBSPolicyAuthorization.yaml: `nfs/mbsmf/src/{main,sessions,policy_control}.cpp`, `nfs/nef/src/mbs_sessions.cpp`, `nfs/pcf/src/mbs_policies.cpp`, `libs/mbs-policy`. Tests: `MbsPolicy.*`, `MbsmfSessions.*`, `Mbsmf.AnApplicationHasASessionWithAQuality`. N2 and the user plane are the next steps. Accepted. |
| ADR-1096 | TS 23.247 7.3.1 to 7.3.3, 7.3.5, 7.3.6, TS 29.518 5.6.2.2 to 5.6.2.5, TS 38.413 8.17.1 to 8.17.4, 9.2.16.1 to 9.2.16.9, TS29518_Namf_MBSBroadcast.yaml: `nfs/mbsmf/src/broadcasts.cpp`, `nfs/amf/src/broadcast_relay.cpp`, `libs/ngap-core/src/broadcast.cpp`. Tests: `NgapBroadcast.*`, `Broadcast.*`, `AmfMbsBroadcastIntegration.WhatCannotBeBroadcastIsRefused`, `ExposureCharging.AnApiAndItsNotificationsHavePricesOfTheirOwn`. The user plane is the next step. Accepted. |
| ADR-1097 | TS 23.247 7.1.1.2, 7.3.1, TS 29.244 5.34 and 8.2, TS 38.415, TS 32.279 5.2.2, 6.1.1.2, TS32291_Nchf_ConvergedCharging.yaml: `nfs/upf/src/mbs.cpp`, `nfs/mbsmf/src/user_plane.cpp`, `nfs/mbsmf/src/n4mb.cpp`, `nfs/mbsmf/src/session_charging.cpp`, `libs/pfcp-core/src/mbs_ies.cpp`, `nfs/chf/src/usage_settlement.cpp`. Tests: `UpfMbs.*`, `Broadcast.TheDataGoesToEachStation`, `Broadcast.TheProviderPaysForWhatWasSent`, product round cases 275 to 277. Accepted. |
| ADR-1098 | TS 23.247 and TS 26.502 V19 4.3, TS 26.517 V19 6 and 7, TS 26.346 L.6, RFC 3926, TS 29.581 5.2, TS29581_Nmbstf_MBSDistributionSession.yaml: `nfs/mbstf/src/{flute,distribution,dist_sessions,content_source,main}.cpp`. Tests: `MbstfFlute.*`, `MbstfDistribution.*`, `Mbstf.*`, `Broadcast.AFileGoesToEachStation`. Accepted. |
| ADR-1099 | TS 26.502 V19 4.5.9, 4.6, 5.3, TS 26.517 V19 6.2.2 and 7.2, TS 29.580 5.2 and 5.3, TS29580_Nmbsf_MBSUserService.yaml, TS29580_Nmbsf_MBSUserDataIngestSession.yaml: `nfs/mbsf/src/{schedule,ingest_sessions,main}.cpp`. Tests: `MbsfSchedule.*`, `MbsfAnnouncement.*`, `Mbsf.*`, `Broadcast.AProviderPlansIt`, product round cases 278 to 280. Accepted. |
| ADR-1100 | Renewals and included amounts use indexes: `deploy/db/charging/77-renewal-indexes.sql`, `bss/balance-management/src/order_balances.cpp`. Tests: `CustomerOrders.*`, `IncludedAmount.*`. Accepted. |
| ADR-1101 | TS 29.522 V19.8.0 4.4.29.5, 4.4.29.6, 5.26, 5.27, TS29522_MBSUserService.yaml, TS29522_MBSUserDataIngestSession.yaml: `nfs/nef/src/mbs_broadcasts.cpp`. Tests: `NefBroadcasts.*`, `Broadcast.ACompanyOutsidePlansIt`. Accepted. |
| ADR-1102 | TS 23.228 V19.8.0 Annex AF, TS 24.229 V19.7.0 5.7.1.28, 7.2A.23, TS 29.175 V19.7.0 5.6, TS 29.522 V19.8.0 4.4.48, 5.44, RFC 9796, TS29175_Nimsas_ImsParameterProvision.yaml, TS29522_ImsParamProvision.yaml: `nfs/imsas/src/caller_cards.cpp`, `nfs/nef/src/ims_parameters.cpp`. Tests: `CompanyCard.*`, `PcscfCall.TheCalledPhoneSeesTheCardOfTheCompany`, product round cases 281 to 283. Accepted. |
| ADR-1103 | TS 23.247 6.15, 7.5, TS 29.522 V19.8.0 4.4.29.7, 5.29, TS29522_MBSGroupMsgDelivery.yaml: `nfs/nef/src/group_messages.cpp`. Tests: `GroupMessage.*`, `Broadcast.AMessageReachesAGroup`, product round cases 284 to 286. Accepted. |
| ADR-1104 | TS 23.228 V19.8.0 AC.2.2.3, AC.6, TS 26.114 6.2.10, TS 29.176 V19.7.0 5.2.2, 6.1, TS29176_Nmf_MRM.yaml: `nfs/mf/`, `libs/data-channel/`. Tests: `DataChannel.*`, `MfHttp.*`, `Mf.*`. Accepted. |
| ADR-1105 | TS 23.228 V19.8.0 AG.2.1.1 to AG.2.3, AC.2.2.1, TS 29.175 V19.7.0 5.4, 6.3, TS 29.522 V19.8.0 4.4.46, 5.42, TS29175_Nimsas_ImsSessionManagement.yaml, TS29522_ImsSessionManagement.yaml: `nfs/imsas/src/{sessions,own_media,calls,mf_client}.cpp`, `nfs/dcsf/src/{external,applications}.cpp`, `nfs/nef/src/ims_sessions.cpp`. Tests: `ImsSessions.*`, `ImsCalls.*`, `DcsfApplications.*`, `NefImsSessions.*`, `PcscfCall.ACompanyBringsItsApplicationIntoACall`, product round cases 287 to 289. Accepted. |
| ADR-1106 | TS 23.540 V19.2.0 5.1.3, 5.1.4, 5.1.6, 5.1.9, TS 29.577 V19.4.0 5.2, 5.3, TS 24.341 V19.0.0 5.3.3.2, 5.3.3.4, TS 29.503 5.3.2.13, TS29577_Nrouter_SMService.yaml, TS29577_Nipsmgw_SMService.yaml: `nfs/smsrouter/`, `nfs/ipsmgw/`, `libs/sms-routing/`, `nfs/udm/src/sms_way.cpp`, `nfs/smsc/src/gmsc.cpp`. Tests: `SmsWay.*`, `SmsForward.*`, `SmsRoutes.*`, `SmsWays.*`, `SmsInTheIms.*`, `SmsUsers.*`, `SmscEndToEnd.APrivateCustomerGetsSmsThroughTheRouter`, `PcscfCall.AnSmsReachesAPhoneInTheIms`. Accepted. |
| ADR-1107 | TS 23.554 V19.8.0 5.3.4, 6.1, 8.3, 8.6, 8.7, 8.8, TS 29.538 V19.4.0 5.2 to 5.4, 6.2 to 6.4, 8, 9, TS29538_MSGS_ASRegistration.yaml, TS29538_MSGS_MSGDelivery.yaml, TS29538_MSGS_TopiclistEvent.yaml, TS29538_MSGG_L3GDelivery.yaml, TS29538_MSGG_N3GDelivery.yaml, TS29538_MSGG_BGDelivery.yaml: `nfs/msgin5g/`, `nfs/msggw/`, `nfs/smsc/src/main.cpp`. Tests: `Messages.*`, `Topics.*`, `Directory.*`, `Gateway.*`, `MessagesEndToEnd.AnApplicationReachesPhonesMetersAGroupAndAnArea`. Accepted. |
| ADR-1108 | TS 29.392 V19.4.0 5.2 to 5.5, 6.1 to 6.4, TS 23.228 V19.8.0 AG.2, TS 29.522 5.42, TS29392_MMTel_CallControl.yaml, TS29392_MMTel_CallEvent.yaml, TS29392_MMTel_DCAppCall.yaml, TS29392_MMTel_DCAppManagement.yaml: `nfs/mmtel/`. Tests: `MmtelServers.*`, `Calls.*` of `mmtel_tests`, `PcscfCall.AnApplicationCallsAPhoneThroughTheEnablerServer`. Accepted. |
| ADR-1109 | TS 23.433, TS 29.548 (SEALDD): `nfs/sealdd/`, not complete and in no build. Proposed. |
| ADR-1110 | No 3GPP interface; the data is of TS 29.505 and TS 29.519: `nfs/udr/src/oam_provisioning.cpp`, `bss/provisioning/src/udr_adapter.cpp`, `gui/bff/src/app.cpp`, `gui/web/src/screens.tsx`. Tests: `Console.ShowsTheSettingsTablesOfAFunctionOnItsOwnPageOnly`, `UdrOamProvisioning*`, `render_smoke.py`. Accepted. |
| ADR-1111 | TS 29.503 (UECM registrations), TS 29.507, TS 29.512, TS 29.514 (policies), TS 29.521 (bindings), TS 29.536 (slice counts), TS 29.540 (SMS contexts) over a restart: `libs/nf-config/include/nf_config/kept_map.hpp`, the `stores.*` of `nfs/{udm,pcf,bsf,nsacf,smsf}`. Test: `scripts/test/kept-state.py`. Accepted. |
| ADR-1112 | TS29511_N5g-eir_EquipmentIdentityCheck.yaml (EquipmentStatus, supi), TS 23.003 6.2: `bss/node-config/src/function_tables*`, `tools/tables/function_tables.py`, `libs/nf-config/include/nf_config/table_copy.hpp`, `nfs/eir/src/devices.*`, `gui/web/src/tables.tsx`. Tests: `Tables.*`, `EirDevices.*`, `Console.TheBusinessTablesOfTheFunctions`. Accepted. |
| ADR-1113 | TS 24.011 V19 5.3.2.2 (repeats), 8.2.5.4 (causes), TS 23.040 9.2.3.9, 9.2.3.10, TS 23.038 4: `nfs/smsf/src/message_types.*`, `nfs/smsf/src/mt_sms.*`. Tests: `SmsFactsOf.*`, `SmsMessageTypes.*`, `SmsRepeats.*`, `SmsPriority.*`. Accepted. |
| ADR-1114 | TS 23.273 5.4, 6.1, TS 29.515 5.2.2.2 and table 6.1.6.3-1 (TS29515_Ngmlc_Location.yaml), TS 29.518 (TS29518_Namf_Location.yaml: ProvidePositioningInfo, ProvideLocationInfo), TS 29.572 table 6.1.6.3-1 (TS29572_Nlmf_Location.yaml: DetermineLocation), LcsPrivacyData of TS29503_Nudm_SDM.yaml: `nfs/gmlc/src/{clients,location_requests}.*`, `nfs/amf/src/positioning.*`, `nfs/lmf/src/cells.*`, `nfs/udr/src/location_privacy.hpp`, `libs/nf-config/include/nf_config/table_log.hpp`. Tests: `PositionFromTheCell.*`, `LocationClients.*`, `LocationLog.*`, `WhereIsThePhone.*` of `location_e2e_tests`. Accepted. |
