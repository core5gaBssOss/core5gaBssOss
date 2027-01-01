## ADR-1080: An allowed server hears which phones travel together

**Date:** 2027-01-01. **Status:** Accepted. Step 3 of the ADAES, approved by the user on 2027-01-01 (ADR-1078 and ADR-1079 are steps 1 and 2). Only one of its five analytics has a source of data here; the others are left out, see "Not done".

**Context.** Step 3 was location accuracy (TS 23.436 V19.5.0 8.5), server to server performance (8.13), collision detection (8.14), groups by location (8.15) and energy (8.18). This core knows in which cell a phone is, from the location reports of the AMF. It measures no position in metres, no speed, no delay and no energy.

**Decision:**

- **Group route analytics** (8.15, `SS_ADAE_LocationRelatedUeGroupAnalytics`, `GROUP_ROUTE`): a server names 2 to 100 phones and hears which of them travel together. It hears it in a period, once, or when it changes. It is not told where they are or were.
- **The source** is `UE_MOBILITY` of the NWDAF, fetched from the NEF in each period. The cells are held in memory only, and only while a subscription needs them.
- **Two permissions, both closed at first**, because who travels with whom is private:
  - `group_consumers` of the ADAES names the NF instances that may ask. Empty: nobody.
  - `network_area_consumers` of the NEF names the NF instances, by their access token, that are told cells in a fetch although `hide_network_area` is on. Notifications still hide them.

**Own choices, because the standard is silent:**

- **Together** means: at the same time in the same cell, in two cells or more, and for four fifths of the time that is known of both. So neighbours who stay at home are not a group.
- A group begins with one phone, and each other phone of it travels with that one. `routeId` is a number within one report. It does not name a route on a map.
- With no group the report has only its `analyticsId`.

**Charging.** No charging specification names an ADAES. Not charged.

**Not done, for want of a real source.** Each can follow when its source exists:

| Analytics | What is missing |
|---|---|
| Deviation of a group member (8.15) | speed, direction and distance; only cells are known |
| Location accuracy (8.5) | positions with an accuracy; the LMF measures none (ADR-0189) |
| Collision detection (8.14) | positions in metres and speeds |
| Server to server performance (8.13) | the servers' own measurement, which TS 23.436 8.13.2 leaves out of 3GPP scope |
| Energy (8.18) | measured energy; the NWDAF has only a model with figures that were set |

Also not done: group IDs, areas, application profiles, predictions. The consent of a customer is not asked by the ADAES itself. A phone that changes its cell rarely is in no group.

**Rejected alternatives.** *Showing the network area to all applications*: more than one server needs. *Recognizing the ADAES at the NEF by its AF ID*: that is in the path, and anybody can write it there. *Making up positions from the centre of a cell* for collisions and deviation: figures that look measured and are not.

**Verified** (2027-01-01): `Adaes.AnApplicationServerHearsWhoTravelsTogether` with the real NRF and ADAES and a scripted NEF (403 for a server that is not named, no cell in a report, PUT and PATCH); `NefAnalytics.OnlyWhomTheOperatorNamesFetchesTheCellsOfAPhone`; `AdaesGroups.WhoTravelsTogether`. `nef_analytics_exposure_tests` (9) and `nef_analytics_e2e_tests` (1, with the real NEF and NWDAF) pass. Not tried: the ADAES with the real NEF, NWDAF and AMF together, or with phones that move.
