## ADR-0860: Priority order for the gaps found in the comparison with free5GC v4.3.0

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** A review compared this project (`main` at bc84f0fa, before the v0.4.0 fixes) with free5GC
v4.3.0 and listed 26 gaps. The user asked for them to be built at once and their priority recorded here. P0
blocks a service or a paid pilot, P1 is needed to be level with free5GC, P2 is where we want to be ahead.

**Decision:** Build in this order. A gap is closed only with its evidence, not with its code. "Now" was checked
in the code of v0.4.0 where it names an ADR or says "confirmed"; the other rows repeat the review.

| Order | ID | Pri | Gap to close | Now | Closed when |
|---|---|---|---|---|---|
| 1 | NET-02 | P0 | Routable PFCP identity of the SMF | **closed** 2026-12-27: ADR-0859, ADR-0893; Open5GS's UPF on a second machine | another vendor's PFCP peer works across hosts |
| 2 | BSS-03 | P0 | Charging records survive a CHF crash while Doris is down | closed 2026-12-25, ADR-0861, ADR-0889 | Doris and CHF stopped and restarted: nothing missing or double |
| 3 | BSS-04 | P0 | SMS charging outcomes survive failures | closed 2026-12-25, ADR-0862 | a lost answer leaves no money held; duplicates are charged once |
| 4 | BSS-02 | P0 | Bill what was used, with its currency | CLOSED 2026-12-23: ADR-0849, ADR-0853, ADR-0867 | reserve 5, use 1: ledger, CDR and invoice agree, also after a repeated release |
| 5 | BSS-01 | P0 | Rate each customer from their own products | CLOSED 2026-12-23: ADR-0850 (off by default), ADR-0867 | two customers, same DNN, own prices; an old charge can be rated again as it was |
| 6 | NET-01 | P0 | IPv4 both ways to a real network | **closed** 2026-12-27: ADR-0866, ADR-0893; two machines, with Open5GS's UPF and with ours; what the octets differ by is explained by packets lost on the Wi-Fi | ICMP, TCP and UDP both ways on two hosts, octets equal the usage reports |
| 7 | NET-03 | P0 | The UPF buffers and starts paging | CLOSED 2026-12-23: ADR-0863 (UPF), ADR-0865 (AMF paging), run with a simulated phone | the first downlink packet wakes an idle phone and arrives once |
| 8 | OPS-01 | P0 | A clean installation anyone can repeat | **closed** 2026-12-26: ADR-0874; installed on a second machine from the guide, by a script; upgrade, rollback and upgrade again there, started by a person as one command | a fresh machine carries traffic; a second person repeats it; upgrade and rollback |
| 9 | OPS-02 | P0 | Recovery of one site | CLOSED 2026-12-23: ADR-0873 | restarts under traffic within agreed limits |
| 10 | SEC-01 | P0 | 128-NEA1 and 128-NIA1 | CLOSED 2026-12-24: ADR-0864, published test sets and a UERANSIM phone | known-answer tests and another vendor's phone |
| 11 | SEC-02 | P0 | Certificate and token life cycle | CLOSED 2026-12-24: ADR-0875 | certificates change under load; a wrong peer is refused |
| 12 | BSS-05 | P1 | Customer life cycle | CLOSED 2026-12-24: ADR-0876 | activate, change, suspend, end: right service and price, also when repeated |
| 13 | SLI-01 | P1 | AMF and SMF use the NSSF | CLOSED 2026-12-23: ADR-0869, ADR-0870, ADR-0871 | two slices reach their SMF; refusals carry the right cause |
| 14 | SLI-02 | P1 | Choose the UPF by DNN, slice and area | CLOSED 2026-12-23: ADR-0872 | two DNNs and slices reach their UPF; a lost UPF is handled |
| 15 | SLI-03 | P1 | N9 and local breakout | CLOSED 2026-12-24: ADR-0878 | both paths carry traffic, each flow counted once |
| 16 | QOS-01 | P1 | MBR and GBR per flow | CLOSED 2026-12-24: ADR-0879 | two flows held to their limits, before and after a change |
| 17 | IPV-01 | P1 | IPv6 and IPv4v6 traffic | CLOSED 2026-12-24: ADR-0881 | one session carries both |
| 18 | MOB-01 | P1 | Handover with traffic | CLOSED 2026-12-24: ADR-0882 | N2 and Xn with measured loss and interruption |
| 19 | SBI-01 | P1 | NRF notifications follow the subscription | CLOSED 2026-12-23: ADR-0868 | each subscriber gets only its events |
| 20 | SBI-02 | P1 | SCP, BSF and NEF with real callers | CLOSED 2026-12-24: ADR-0883 | a real BSF lookup, and a path changed by the NEF |
| 21 | NWA-01 | P1 | N3IWF (untrusted access) | CLOSED 2026-12-24: ADR-0884 | another vendor's phone registers and has traffic |
| 22 | NWA-02 | P2 | TNGF (trusted Wi-Fi) | **closed** 2026-12-25: ADR-0886, ADR-0887; phone over simulated Wi-Fi, two access points, exact bill | the same through a trusted gateway |
| 23 | OPS-03 | P2 | Failover between replicas | CLOSED 2026-12-24: ADR-0888, for the CHF | an instance killed under load, nothing charged twice |
| 24 | PERF-01 | P2 | A benchmark against free5GC v4.3.0 | registrations measured (ADR-0889); sessions and data at free5GC are missing | same load and machine, raw results published |
| 25 | ADV-01 | P2 | NWDAF with real inputs | CLOSED 2026-12-24: ADR-0885 | real data changes a real decision |
| 26 | ADV-02 | P2 | Paid voice and SMS end to end | CLOSED 2026-12-25: ADR-0890 | another vendor's peers, media, ledger and bill agree |

The billing rows 2 to 5 come before traffic because they need no second host and money errors cannot be repaired
later. Priorities are those of the review.

**Release (user, 2026-12-23).** v0.4.0 waits for the whole list except SEC-01, which is
exempt. It is not tagged before. Later that day the user asked for SEC-01 too; it is built (ADR-0864).

**Settled by the user (2026-12-23).** Open-source software (Open5GS, free5GC, UERANSIM) counts as the other
vendor's peer. After a restart or failure the service is back within 60 seconds (OPS-02, SEC-02).

**Needs from outside.** NET-01 needs a second host. SEC-01 needs a decision on the licence of the algorithm by whoever uses it: the ETSI
algorithms page asks for a signed Restricted Usage Undertaking and an administrative fee, through the GSMA.
ADR-0864 follows free5GC's `nas` module (Apache-2.0); its copyright licence is not that undertaking.

**Rejected alternatives.** Closing a gap when its code is merged: the review found several that were coded but
never shown to work. Building all at once: one subsystem at a time (CLAUDE.md).
