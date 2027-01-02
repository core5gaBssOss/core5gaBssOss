## ADR-1094: MB-SMF: group identities for broadcast and multicast services

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, step A of five that the user approved).

**Context.** An application that wants to send one stream to many phones at once first needs an identity for the group, a TMGI (TS 23.247 V19.3.0 7.1.1). The NEF had the API for it (`/3gpp-mbs-tmgi`, TS 29.522 4.4.29.2) and answered 501, because there was no MB-SMF.

**Decision.** A new function `nfs/mbsmf` serves `Nmbsmf_TMGI` (TS 29.532 V19.3.0), and the NEF uses it.

- **Given out for a time.** A consumer asks for 1 to 255 identities and gets all of them or none, with one end. It can renew them before that, or give them back. What is not renewed ends by itself.
- **Used again late.** The search starts after the last identity given out, also after a restart. So phones that still listen to an old group do not get the stream of a new one.
- **Ranges** of the operator's networks (`tmgi_ranges`), an optional network ID of a private network, the lifetime and the limits are typed settings on the operator screens. Lifetime and limits count at once; the ranges and areas are in the profile at the NRF and need a restart.
- **The NEF finds the MB-SMF at the NRF**, by the service area of the application when it names one. When no MB-SMF serves all of the area it answers `MBS_SERVICE_AREA_TOO_LARGE`, or `MBS_SERVICE_AREA_NOT_SUPPORTED` when none serves any of it.
- **The NEF knows whose identity it is.** An application function can renew and give back only its own. It hears of the end of those that it let go (`ExpiryNotif`).
- **Money.** The requests are charged as all APIs of the NEF (ADR-0897): product "Broadcast group", rating group 28. The check of who may use an application's name now reads the body of this API, too.

**Rejected alternatives.**

- *Let only the consumer that got an identity renew it at the MB-SMF.* TS 29.532 refuses only what is unknown or over. After the change of a NEF instance, its successor could not renew. The check of the application is in the NEF.
- *The first free identity.* Then one that was just given back would come first.
- *The address of the MB-SMF as a setting of the NEF.* With several MB-SMFs the area decides, and the NRF knows the areas.

**Limits.**

- No sessions yet: `Nmbsmf_MBSSession`, the AMF and the UPF are the next steps. An identity alone sends nothing.
- The NEF keeps in memory which application has which identity, as all of its documents. After a restart of the NEF an application asks for new ones, and the old ones end at the MB-SMF by themselves.
- Two MB-SMFs of one network need ranges of their own. They do not share what they gave out.
- The NEF refuses a geographical area or a civic address: it has no map. It reads ranges of tracking areas of an MB-SMF by start and end, not by pattern. It has no Websocket delivery and no test notification.
- The NEF looks for ended identities at its interval `store_sweep_interval_seconds`, so the notification comes up to that much later.

**Verified.** 2027-01-02: `mbsmf_tests`, 10 of 10 (7 of the rules, 3 with the real nrf, nef and mbsmf over mTLS with tokens). An application gets three identities, the MB-SMF restarts and still knows them, one is renewed, one is given back, and the application hears of the end of the others only. The test also found that the NRF refused the MB-SMF after a restart, because its certificate did not name its type; `gen-lab-pki.sh` now writes `mb-smf` into it. The live settings test on a running system (`node-config-cluster.py`), 129 of 129: the MB-SMF takes a new limit without a restart and refuses a bad lifetime. Not tried: on the test machine.
