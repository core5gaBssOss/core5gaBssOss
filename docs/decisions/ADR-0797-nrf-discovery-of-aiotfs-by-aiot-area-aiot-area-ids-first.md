## ADR-0797: NRF discovery of AIOTFs by AIoT area (aiot-area-ids), first step of Ambient IoT

**Date:** 2026-12-13. **Status:** Accepted. First implementation step of ADR-0543 (NRF, then NSSF
fields, then the AIOTF NF, then `Nadm_Sec`, then AIoT charging).

**Context.** TS 23.369 V19.5.0 5.3.1: "The NEF determines AIOTF instances(s) by providing the NRF
with Target Area information and the NRF returning AIOTF instance(s) that match the provided Target
Area information, or by using local configuration." Stage 3 is TS 29.510 V19.8.0: the discovery
query parameter `aiot-area-ids`, array(AiotAreaId), feature Query-AIoT (table 6.2.3.2.3.1-1, feature
59 of table 6.1.9-1), and the NFProfile attribute `aiotfInfoList`, a map of `AiotfInfo` whose one
attribute is `aiotAreaIDList` (TS29510_Nnrf_NFManagement.yaml). `AiotAreaId` is `plmnId`
(required), `nid`, `aiotAreaCode` (required, `^[A-Fa-f0-9]{6}$`), TS29571_CommonData.yaml.

Already in place on main: `AIOTF` is an accepted NF type (`nfs/nrf/src/main.cpp`) and the NRF
stores a registered NFProfile as sent, so an AIOTF profile with `aiotfInfoList` registers today.
What was missing was the discovery filter.

**Decision.**
- `nfs/nrf/src/aiot_discovery.{hpp,cpp}`: `parse_aiot_area_ids` and `profile_serves_aiot_areas`.
  The NFDiscover handler applies them when `aiot-area-ids` is present. A malformed value is a 400
  `MANDATORY_IE_INCORRECT` with `invalidParams` `query aiot-area-ids` (as for
  `requester-plmn-list`, ADR-0613), counted as a discovery input failure (TS 28.552).
- **Encoding (maintainer decision 2026-12-13).** The value is a JSON array, as TS 29.501 V19.5.0
  5.3.13 requires for "JSON objects and arrays of JSON objects" in a query ("formatted using the
  JSON syntax ... by including a 'content:' block ... 'application/json'"), the way `snssais` is
  declared. The REL-19 YAML instead declares `aiot-area-ids` with `style: form, explode: false`,
  which TS 29.501 5.3.13 reserves for arrays of simple types and OpenAPI does not define for
  objects. Recorded here as a conflict between the YAML and TS 29.501; a form-style value is
  rejected with 400.
- **Matching (maintainer decision 2026-12-13).** An AIOTF matches only if it serves **all** the
  listed areas: every requested AiotAreaId must be in the union of `aiotAreaIDList` over the
  profile's `aiotfInfoList` entries. This is this project's reading of TS 29.510's "the list of
  Area IDs that is required to be supported by the AIOTF to be discovered"; the text does not say
  "all" or "at least one" (compare `pra-id-list`, which says "at least one"). Equality: `plmnId`
  mcc and mnc, `nid` (both absent, or equal), `aiotAreaCode`; hex values compared ignoring case.
  A profile without `aiotfInfoList` matches nothing when the parameter is given.

**Disclosed.**
- `aiot-device-id` (ADM discovery, same feature Query-AIoT) is not implemented; it is the next NRF
  step of ADR-0543. The parameter is ignored today, as before.
- Query-AIoT is not advertised in the NRF's supportedFeatures, since the NRF advertises none.
- Registration does not validate `aiotfInfoList` against the schema; a malformed list simply never
  matches.

**Verified.** `nrf_discovery_authz_tests` gains `test_nrf_aiot_discovery.cpp` (5 tests, pure
logic). `integration_tests` gains `test_nrf_aiot_discovery_e2e.cpp` (2 tests, real nrf process over
TLS 1.3 + mTLS HTTP/2 with an NRF token): two AIOTFs, discovery by one area returns both, by two
areas only the one serving both, by an unserved area none, without the parameter both; a form-style
value is a 400 naming `query aiot-area-ids`. Measured 2026-12-13 on mastermindAI, built from this branch
against CI runner 1's libraries: unit 5/5 passed; e2e 2/2 passed on the branch and 0/2 against
main's nrf (both fail without the change). The full `nrf_discovery_authz_tests` and
`integration_tests` executables were not run locally; the CI train runs them.

**Rejected alternatives.**
- *Form style as the YAML declares.* No defined serialisation for objects; any choice (for example
  comma-joined fields) would be invented, and TS 29.501 5.3.13 says JSON.
- *Match when at least one area is served.* Possible reading; not chosen by the maintainer. One
  function to change if a later TS 29.510 version says otherwise.
