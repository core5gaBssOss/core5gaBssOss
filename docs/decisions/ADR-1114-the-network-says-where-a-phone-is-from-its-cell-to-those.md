## ADR-1114: The network says where a phone is from its cell, to those who may know

**Date:** 2027-01-02. **Status:** Accepted (the user: "GMLC/LMF needs location details to be stored", ADR-1112).

**Context.** GMLC and LMF answered each request for a position with 501. There was no table of cells, clients or results, and nothing on the console.

**Decision.** The way of TS 23.273 6.1, with the position of the phone's cell (method `CELLID`):

- **GMLC**, `RequestLocation`: may this client ask (table `gmlc.client`), does the subscriber agree (`LcsPrivacyData` from the UDM), at which AMF is the phone (Nudm_UECM), and then `Namf_Location_ProvidePositioningInfo` there.
- **AMF:** knows the cell of the phone and asks the LMF, `Nlmf_Location_DetermineLocation`. It adds how old the location is. `ProvideLocationInfo` now tells the location and the radio type, which was empty before.
- **LMF:** the area of the cell, from the table `lmf.cell`. A cell that is not there gives `POSITIONING_FAILED`, never a guess.

Four business tables with their screens (ADR-1112):

| Screen | Table | Who writes |
|---|---|---|
| Positions of the cells | `lmf.cell` | operator |
| Who may locate phones | `gmlc.client`: kind, allowed, not more exact than, requests in a minute, end | operator |
| Who may locate a subscriber | `udr.location_privacy`: for one client or all others, from, until | operator |
| Location requests and positions | `gmlc.location_request` | GMLC, through `nf_config::TableLog` |

**Rules.**

- Who is not in the table, and a subscriber who has said nothing: refused, as shipped. Two settings of the GMLC change it.
- Nobody becomes an emergency service by saying so: the kind has to be in the table. Emergency services do not need the consent of the subscriber.
- **Lawful interception is refused here.** Operators see each request; it has interfaces of its own (TS 33.127).
- A client with "not more exact than" gets the middle of a grid of that size and an uncertainty that still covers the phone.
- Who asks with a phone number gets no SIM identity.
- Positions say something about a person. That screen needs the permission `personal_data:read`, which only the role `auditor` has as shipped. Rows are deleted after `request_log_days`, 30 as shipped.

**Rejected alternatives.**

- *Privacy in a table of the GMLC.* The UDR owns this data in the standard; then two places could disagree. The UDR makes `LcsPrivacyData` from the table, so the UDM gives it to everybody who may ask.
- *The GMLC asks the LMF itself.* Only the AMF knows the cell, and TS 23.273 goes that way.
- *Keep the positions of all phones.* Nobody asked for them, and they are personal data. Only what was requested is kept.

**Limits.**

- One position, now. Later and repeated ones, areas and movement: 501 `UNSUPPORTED_EVENT_TYPE`.
- Cell only: no measurements of the radio (NRPPa) or the phone (LPP), so the result is some hundred metres to some kilometres. NR cells only.
- The last known cell, with its age. The phone is not paged for a newer one.
- The phone cannot ask its user. Consent that needs a question, a code word that the phone checks, or areas where it holds count as no.
- The limit for each minute counts in each running GMLC for itself.
- What waits to be written to the log is in memory: at most 10,000 rows while PostgreSQL is away.
- `MeasureLocation` of the LMF is still 501.

**Verified.** DATE-TO-FILL
