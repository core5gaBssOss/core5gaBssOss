## ADR-1076: Edge sites tell each other the common server of a group

**Date:** 2027-01-01. **Status:** Accepted. Sixth and last part of step 5 of ADR-1032.

**Context.** Phones of one group, such as a team in a game, must use the same application server although they are at different edge sites. With an ECS, the ECS keeps that server (ADR-1045). Without one, an EES refused to settle it. The standard has a second way: the EES that settles it announces it to the others. `Eees_CommonEASAnnouncement`, TS 29.558 V19.8.0 5.14, TS 23.558 V19.10.0 8.19.

**Decision:**

- `nfs/ees/src/group_servers.cpp`. An EES **without an ECS but with partner sites** (`peer_ees`) settles the common server when the first phone chooses one, and announces it to each partner. A partner that does not answer is asked again about every ten seconds, also after a restart.
- It serves `/declare` for the partners. Only a partner with its own token may announce, and only in its own name.
- **Two sites at the same moment:** the site with the smaller EES ID holds, at both sites. Each one decides that alone, from the two IDs, so they agree without another message. The standard leaves this open.
- **A phone can ask for the server of its group** (`appGroupProfile` in the discovery, TS 23.558 8.5.2.2): it gets the common one, or, when there is none yet, the servers of that application.
- With an ECS nothing changes: the ECS keeps it, and an announcement is refused (403).

**Charging.** TS 32.257 V19.0.0 names none for it. A server at another site that the discovery gives is not charged here, as its provider has no account at this site that we know of.

**Not done.**

- The standard has no message that ends a common server. Each site forgets it after `registration_max_lifetime_seconds`, and the site that settled it when the server leaves. Until then a partner can send phones to a server that is gone.
- When a site's choice gives way, phones that play there already are not told and not moved.
- The answer does not say which phones are connected (`grpConnInfo`); the performance and network of the server (`serviceKpisList`, `ednInfo`) are neither sent nor used.
- `e2eRespTime` and `expectedSvcArea` in the discovery are refused, and so is `appGroupProfile` with an ECS or in a subscription.
- The list of sites that a phone brings (`eesList`) is not used: an EES believes its own list only.

**Rejected alternatives.** *The first one holds*: the clocks of two sites differ, and the message has no time. *To announce with an ECS too*: two places could then disagree.

**Verified** (2027-01-01): `EesGroups.*`; with the real EES, a real CHF and Valkey and a scripted partner `Ees.AGroupPlaysTogetherAlthoughItsPhonesAreAtTwoSites`: who may announce, a phone that joins the group, a partner that is down, a restart, and two choices at once. All 39 tests of `ees_tests` pass. Not tried with two real EESs or a phone.
