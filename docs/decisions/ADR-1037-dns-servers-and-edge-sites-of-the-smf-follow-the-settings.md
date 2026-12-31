## ADR-1037: DNS servers and edge sites of the SMF follow the settings

**Date:** 2026-12-31. **Status:** Accepted (point 9 of ADR-1024), fourth step after ADR-1029, ADR-1035 and ADR-1036.

**Context.** An edge site opens or closes while the network runs. The SMF read `dns` and `edge_discovery` only at its start.

**Decision:** the SMF takes both while it runs, all of it or nothing: a setting that cannot be used is refused, and the one before stays. A session that starts gets the DNS servers and sites there are then. Each piece of work keeps the settings it began with until it ends, so a site cannot disappear in the middle of it.

**Rejected alternatives.**

- *Changing the DNS contexts of running sessions at the EASDF.* With many sessions that is a storm of requests at the moment of the change. It can be added with a limit on the rate.

**Limits.**

- A running session keeps the names of the sites that it started with. When such a site is taken away, the SMF does not release the answers for its names any more: the EASDF gives them to the phone after its own waiting time. The phone then reaches the address on the usual way, without the rule and rating group of the site, until it starts a new session.
- A new site is for new sessions only.
- The UPF that serves a site is set elsewhere and still needs a restart.

**Verified.** `scripts/test/node-config-cluster.py` passes 51 of 51: a running SMF takes both, and refuses an address that is none. `EasdfRules.ASilentSmfDoesNotLeaveThePhoneWithoutAnAnswer`, the edge, I-SMF and offloading tests (19 of 19). Not tried: taking a site away under a running session.
