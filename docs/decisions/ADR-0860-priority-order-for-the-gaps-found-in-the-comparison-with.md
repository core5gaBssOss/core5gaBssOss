## ADR-0860: Priority order for the gaps found in the comparison with free5GC v4.3.0

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** A review compared this project (`main` at bc84f0fa, before the v0.4.0 fixes) with free5GC
v4.3.0 and listed 26 gaps. The user asked for them to be built at once and their priority recorded here. P0
blocks a service or a paid pilot, P1 is needed to be level with free5GC, P2 is where we want to be ahead.

**Decision:** Build in this order. A gap is closed only with its evidence, not with its code. "Now" was checked
in the code of v0.4.0 where it names an ADR or says "confirmed"; the other rows repeat the review.

| Order | ID | Pri | Gap to close | Now | Closed when |
|---|---|---|---|---|---|
| 1 | NET-02 | P0 | Routable PFCP identity of the SMF | built, ADR-0859 | another vendor's PFCP peer works across hosts |
| 2 | BSS-03 | P0 | Charging records survive a CHF crash while Doris is down | built, ADR-0861 | Doris and CHF stopped and restarted: nothing missing or double |
| 3 | BSS-04 | P0 | SMS charging outcomes survive failures | open, confirmed (ADR-0848: lost after the retries) | a lost answer leaves no money held; duplicates are charged once |
| 4 | BSS-02 | P0 | Bill what was used, with its currency | built, ADR-0849 and ADR-0853 | reserve 5, use 1: ledger, CDR and invoice agree, also after a repeated release |
| 5 | BSS-01 | P0 | Rate each customer from their own products | built, ADR-0850, off by default | two customers, same DNN, own prices; an old charge can be rated again as it was |
| 6 | NET-01 | P0 | IPv4 both ways to a real network | both directions coded; echo replies missing in the first run (ADR-0744) | ICMP, TCP and UDP both ways on two hosts, octets equal the usage reports |
| 7 | NET-03 | P0 | The UPF buffers and starts paging | open, confirmed (the UPF has no buffering) | the first downlink packet wakes an idle phone and arrives once |
| 8 | OPS-01 | P0 | A clean installation anyone can repeat | Compose and Helm exist | a fresh machine carries traffic; a second person repeats it; upgrade and rollback |
| 9 | OPS-02 | P0 | Recovery of one site | NRF, AMF and SMF state is in memory | restarts under traffic within agreed limits |
| 10 | SEC-01 | P0 | 128-NEA1 and 128-NIA1 | 128-NEA2 and 128-NIA2 work; the provider needs the licensed SAGE package (ADR-0479) | known-answer tests and another vendor's phone |
| 11 | SEC-02 | P0 | Certificate and token life cycle | mTLS and OAuth2 exist | certificates change under load; a wrong peer is refused |
| 12 | BSS-05 | P1 | Customer life cycle | activation exists | activate, change, suspend, end: right service and price, also when repeated |
| 13 | SLI-01 | P1 | AMF and SMF use the NSSF | open, confirmed (no caller) | two slices reach their SMF; refusals carry the right cause |
| 14 | SLI-02 | P1 | Choose the UPF by DNN, slice and area | open, confirmed (the first UPF found) | two DNNs and slices reach their UPF; a lost UPF is handled |
| 15 | SLI-03 | P1 | N9 and local breakout | open | both paths carry traffic, each flow counted once |
| 16 | QOS-01 | P1 | MBR and GBR per flow | Session-AMBR only (ADR-0846) | two flows held to their limits, before and after a change |
| 17 | IPV-01 | P1 | IPv6 and IPv4v6 traffic | the control plane only | one session carries both |
| 18 | MOB-01 | P1 | Handover with traffic | N2 signalling tested | N2 and Xn with measured loss and interruption |
| 19 | SBI-01 | P1 | NRF notifications follow the subscription | open, confirmed (`subscrCond` ignored) | each subscriber gets only its events |
| 20 | SBI-02 | P1 | SCP, BSF and NEF with real callers | the NFs exist | a real BSF lookup, and a path changed by the NEF |
| 21 | NWA-01 | P1 | N3IWF (untrusted access) | planned (ADR-0550) | another vendor's phone registers and has traffic |
| 22 | NWA-02 | P2 | TNGF (trusted Wi-Fi) | planned (ADR-0550) | the same through a trusted gateway |
| 23 | OPS-03 | P2 | Failover between replicas | two NSSF replicas tried | an instance killed under load, nothing charged twice |
| 24 | PERF-01 | P2 | A benchmark against free5GC v4.3.0 | the old one used v3.4.4 | same load and machine, raw results published |
| 25 | ADV-01 | P2 | NWDAF with real inputs | some inputs simulated | real data changes a real decision |
| 26 | ADV-02 | P2 | Paid voice and SMS end to end | built; only our own peers | another vendor's peers, media, ledger and bill agree |

The billing rows 2 to 5 come before traffic because they need no second host and money errors cannot be repaired
later. Priorities are those of the review.

**Release (user, 2026-12-23).** v0.4.0 waits for the whole list except SEC-01, which is
exempt and goes into its release notes as a known gap: TS 33.501 requires 128-NEA1 and 128-NIA1. It is not tagged before.

**Settled by the user (2026-12-23).** Open-source software (Open5GS, free5GC, UERANSIM) counts as the other
vendor's peer. After a restart or failure the service is back within 60 seconds (OPS-02, SEC-02).

**Needs from outside.** NET-01 needs a second host. SEC-01 needs a licence for the algorithm: the ETSI
algorithms page asks for a signed Restricted Usage Undertaking and an administrative fee, through the GSMA.
free5GC's `nas` module (Apache-2.0) contains an implementation, but its copyright licence is not that
undertaking, so it is not taken over (ADR-0479).

**Rejected alternatives.** Closing a gap when its code is merged: the review found several that were coded but
never shown to work. Building all at once: one subsystem at a time (CLAUDE.md).
