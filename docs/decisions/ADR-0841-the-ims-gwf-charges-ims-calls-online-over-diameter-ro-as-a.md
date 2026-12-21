## ADR-0841: The IMS-GWF charges IMS calls online over Diameter Ro as a SIP AS on ISC

**Date:** 2026-12-21. **Status:** Proposed.

**Context.** Step 4 of the N1-N100 programme (user-approved build order, 2026-12-20) is Diameter Ro.
ADR-0839 gave the CHF its Ro side (TS 32.299 CCR/CCA for IMS voice, per-minute prices scoped
`{"protocol":"Ro"}`); ADR-0840 made the S-CSCF run the served user's initial filter criteria and
route over ISC. Nothing in the IMS yet sends a CCR. TS 32.260 V19.3.0 4.3 places that in the
IMS Gateway Function, "connected to S-CSCF using ISC", which converts SIP into Ro towards the
OCS/CHF. The user decided (2026-12-21) that it reports itself as an AS.

**Decision:** a new NF, `nfs/imsgwf`, a SIP AS on ISC and a Diameter Ro client of the CHF:

- **Session charging with unit reservation (SCUR, TS 32.260 5.3.2.2.1.3.1, table 5.3.1.1).** An
  initial INVITE whose `P-Served-User` says `sescase=orig` (terminating as well when
  `charge_terminating`) is answered 100 Trying. The IMS-GWF then asks the HSS for the served user's
  IMSI and sends a CCR-I, which reserves `requested_seconds` of CC-Time on the configured rating
  group. Only then is the INVITE sent on, back to the S-CSCF on its original dialog identifier.
  The call is record-routed, so the gateway sees its BYE.
  - The seconds count from the 2xx.
  - A CCR-U goes `reauthorise_before_seconds` before the grant is used up, and reports the
    seconds since the last report.
  - A BYE from either side sends a CCR-T with the seconds since the last report.
  - A final answer of 300 or more, or a CANCEL while the CHF is asked, sends a CCR-T with 0
    seconds (5.3.2.2.2.1, 5.3.2.2.2.4). A CANCELled INVITE is answered 487.
- **Refusal and release (5.3.2.3).**
  - A CCR-I with no units (DIAMETER_CREDIT_LIMIT_REACHED, or any other failure) refuses the call
    with 403. That is 5.3.2.3.2 A: RFC 3261 wording, no extra body.
  - With no answer from the CHF, or no IMSI from the HSS, the call is also refused, unless
    `continue_uncharged` is set (RFC 4006 Credit-Control-Failure-Handling: TERMINATE by
    default).
  - DIAMETER_CREDIT_CONTROL_NOT_APPLICABLE (4011) lets the call go on uncharged, without
    record-routing.
  - A refused CCR-U, or Final-Unit-Indication, leaves only the units already granted. When they
    are used up, the gateway sends a BYE to each party with `Reason: SIP;cause=403;text="Credit
    limit reached"` (5.3.2.3.2 B), then a CCR-T.
- **The CCR (TS 32.299 V19.0.0).**
  - Session-Id is `<Origin-Host>;<uuid>` (RFC 6733 8.8), and Service-Context-Id is
    `32260@3gpp.org`.
  - Subscription-Id: END_USER_IMSI (the CHF finds the account by IMSI, ADR-0839) plus the
    served SIP URI.
  - One MSCC per call on `rating_group`: Requested-Service-Unit and Used-Service-Unit as CC-Time.
  - Service-Information / IMS-Information carries:
    - Role-Of-Node (ORIGINATING 0 or TERMINATING 1);
    - **Node-Functionality AS (6)**: 7.2.113 has no IMS-GWF value, and the user chose AS;
    - Calling-Party-Address, Called-Party-Address, and the IMS-Charging-Identifier from
      P-Charging-Vector.
  - AVPs are taken from `diameter_core::dictionary` (vendor 10415). No new AVP codes.
- **The Diameter peer (`ro_client.cpp`).**
  - One TCP connection to the configured CHF: CER/CEA, then DWR every
    `diameter_watchdog_seconds`.
  - Reconnects after 1 s. Answers are matched by hop-by-hop id and wait at most
    `ro_answer_timeout_ms`.
  - A DWR from the CHF gets a DWA; any other request from it is answered 3001
    (DIAMETER_COMMAND_UNSUPPORTED).
- **The IMSI.** Nhss_imsSDM GET `/{imsUeId}/identities/private-identities` (TS 29.562 5.3.2.2.2.3,
  which lists IMS-AS as a consumer), cached for `identity_cache_seconds`.
  - The HSS now lists the IMSI of the identity set (`privateIdentityType: IMSI`) beside each IMPI,
    as the PrivateIdentities schema allows. Before this, it listed only the IMPIs.
- **NRF.** The IMS-GWF registers as NFType `IMS_AS` (TS 29.510).
  - A DNS name has no "_" (RFC 1035 2.3.1), so the NRF's token check now also reads a type's "_"
    as "-". The lab certificate is CN=imsgwf with DNS:imsgwf and DNS:ims-as.
- **Deployment.**
  - Dockerfile `deploy/docker/imsgwf.Dockerfile`, and a Compose service with the
    `../../config:/build/config:ro` mount (ADR-0453).
  - The lab override puts the CHF's Diameter host on the `chf` service. Adding a service renumbers
    the generated fixed IPs after it, by design of `gen_compose_config.py`.
  - Helm chart `deploy/helm/imsgwf`, one replica. The PKI names are in `gen-lab-pki.sh` and both
    CI calls.
  - Metrics: `imsgwf_calls`, `imsgwf_calls_refused_total`, `imsgwf_calls_released_total`,
    `imsgwf_calls_uncharged_total` and `imsgwf_sip_overload_total`.
- **How a call reaches it.** An iFC (own, in the HSS profile, or a shared set in
  `config/scscf.json`) whose AS is `sip:imsgwf:6070` (the Compose lab) runs it through the
  gateway. The lab keeps `shared_ifc_sets: []`, so the gateway is not in the path yet. See the
  open question below.

**Disclosed stubs, simplifications and non-conformance.**

- **Open question for the user: double charging.** The SMF already charges the voice bearer on
  rating group 2 over Nchf (ADR-0806). An IMS-GWF also charging rating group 2 over Ro would bill
  each call twice, which is why it is not in the lab's call path. The options are:
  - (a) a separate rating group for the IMS-GWF;
  - (b) the IMS-GWF's iFC off by default;
  - (c) bearer rating group 2 zero-rated.
- **Session charging only.** Only INVITE sessions are charged (SCUR):
  - no ECUR or IEC for session-unrelated requests (MESSAGE, SUBSCRIBE; 5.3.2.1, 5.3.2.2.1.3.2);
  - a re-INVITE that changes media is not reported separately;
  - no tariff information (TS 29.658) and no announcements (TS 32.281).
- **No failover.** Calls are held in memory in one replica. A restart loses the open charging
  sessions, and their CCR-T is never sent.
- **One configured CHF peer.** It has no realm routing, no DNS/NAPTR and no secondary peer.
  Diameter runs over plain TCP, as the CHF's Ro side does (ADR-0839). There is no TLS/DTLS
  (RFC 6733 13) and no IPsec.
- **Configuration instead of a per-call choice.** Credit-Control-Failure-Handling is the one
  `continue_uncharged` setting, not taken from the CCA.
- **Terminating charging.** It is off by default (`charge_terminating`).
- **Uncharged calls are not followed.** A call that goes on uncharged (4011 or
  `continue_uncharged`) is not record-routed, so its later requests are not seen.

**Rejected alternatives.**

- **Ro in the S-CSCF.** TS 32.260 4.3 puts the S-CSCF's online charging in an IMS-GWF reached over
  ISC, not in the S-CSCF. Folding it in would also couple the CSCF to the CHF's availability.
- **Nchf_ConvergedCharging from the IMS-GWF.** TS 32.260 says "IMS nodes (except IMS-GWF) may
  consume offline only charging service via Nchf". Step 4 is Ro, and the CHF's Ro side already
  exists.
- **Node-Functionality S-CSCF (0).** The IMS-GWF is not the S-CSCF. AS (6) is the user's choice,
  since the list has no IMS-GWF entry.
- **Charging before the 100 Trying.** The S-CSCF would retransmit, or time out, while the HSS and
  the CHF are asked (RFC 3261 16.2).
- **An empty Requested-Service-Unit.** The CHF passes `requestedUnit.time` to rating only when the
  RSU carries a CC-Time (ADR-0839), so the request names its seconds.

**Verified (2026-12-21, on this branch).**

- `imsgwf_tests`: 12 passed. They run the gateway with a scripted CHF, a scripted HSS and a test
  clock, the CCR encoding, the CCA reading per rating group, and the private-identities reading.
- Three mutations, each caught by the test named:
  - a refused CCR-U that still renews, caught by
    ImsGwf.ARefusedUpdateReleasesTheCallWhenItsUnitsAreUsed;
  - no CCR-T on a failed set-up, caught by ImsGwf.AFailedSetUpEndsTheChargingSession;
  - Node-Functionality 0, caught by
    ImsGwfRo.ACreditControlRequestCarriesTheImsInformationOfAnAs.
- `integration_tests --gtest_filter='ChfRoCharging.*'`: 3 passed. The new
  ChfRoCharging.TheImsGwfClientIsGrantedAndSettledByTheRealChf runs the IMS-GWF's own client
  against the real CHF: CEA, then CCR-I, -U and -T, settled on 330 of 600 s.
- `ctest -R HssIms`: 6 passed, with the IMSI in private-identities.
- `nrf_discovery_authz_tests`: 42 passed, with NrfTokenAuthz.AnNfTypeWithAnUnderscoreMatchesTheCertificateNamedWithAHyphen.
- **A smoke run of the real binaries** (NRF, HSS, product catalog, balance management, CHF,
  IMS-GWF):
  - the IMS-GWF registered (HTTP 201), and its Diameter connection came up;
  - a raw INVITE got 100 Trying, then a CCR-I with `SUPI=imsi-999700000000101` taken from the HSS;
  - with no price configured for rating group 2, it ended in 403 Forbidden.
- A full ctest was not run.
