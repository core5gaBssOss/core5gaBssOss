# free5GC comparison: method, fixed before any number was seen

ADR-0329. This file was written and committed **before the first comparison run**, deliberately.
ADR-0049 mandates that this project *exceed* free5GC, and a benchmark run under a mandate to win is
exactly where a thumb lands on the scale without anyone noticing. So the rules are recorded first.

## Commitments

1. **The result is published in whichever direction it lands.** If free5GC is faster, the ADR says
   free5GC is faster, in the same words it would have used the other way.
2. **No tuning of this project after seeing free5GC's numbers** without saying so explicitly in the
   ADR, including what was changed and what the number was before.
3. **Any configuration asymmetry that could not be removed is listed below**, not discovered later
   by a reader.

## Scope

NRF `SearchNFInstances` (NFDiscovery) only -- the path this project's own baseline (ADR-0263)
already measures, and the hottest SBI path in a real core. AMF registration and PDU session
establishment need UERANSIM and the `gtp5g` kernel module; installing a kernel module on the
developer's machine is out of scope, so those are simply not measured rather than approximated.

## What is held equal

| Axis | Setting |
|---|---|
| Transport | HTTP/2 over TLS on both. free5GC configured `scheme: https` rather than its default `http`. |
| Authorization | OAuth2 bearer validated per request on both. free5GC `oauth: true` (its default). |
| Query | `?target-nf-type=UDM&requester-nf-type=AMF`, byte-identical on both. |
| Registered profiles | One UDM and one AMF in each NRF, same fields, so discovery serialises comparable payloads. |
| Load generator | The same `tools/sbi-loadgen` binary drives both. |
| Placement | Load generator and system under test on one host, over loopback, for both. |
| Repeats | 3 runs per case; median and spread reported, not a single run. |
| Build | This project built **Release**. free5GC's published image is a release build. |

## Known asymmetries, stated rather than hidden

- **mTLS.** This project's NRF requires a client certificate; free5GC's does server-side TLS only.
  Handshake cost amortises across a run only if the load generator reuses connections -- verified
  explicitly, not assumed (see the connection-reuse check in the results).
- **MongoDB.** free5GC's NRF stores NF profiles in MongoDB; this project's holds them in process.
  This is a **design difference, not an unfairness**, and is not neutralised. But whether free5GC's
  discovery path performs a database round trip per request is determined and stated, so no reader
  assumes otherwise.
- **Token issuance.** free5GC requires the token requester to be a registered NF; this project's
  NRF does not. This affects obtaining a token, not the per-request discovery path being measured.
- **Go vs C++ runtime.** Not an asymmetry to correct -- it is part of what each system is.

## What would invalidate a run, and is checked

- A Debug build of this project. `CMAKE_BUILD_TYPE` is recorded in `environment.txt` for every run.
  **ADR-0263's existing baseline was measured on a Debug build and did not say so** -- that is what
  prompted this check existing at all.
- Any non-200 response. The run is refused rather than reported (the existing baseline script
  already does this, after a run once measured the 401 path at full speed).
- The load generator, not the server, being the bottleneck. Checked by running two generator
  processes at the same total concurrency and comparing aggregate throughput to one; if aggregate
  rises, closed-loop numbers above that point are the client's and are not reported as the
  server's.
- Anything else resident on the machine. `environment.txt` records it.

# The whole core against free5GC v4.3.0 (gap PERF-01), fixed before any number was seen

2026-12-24. The commitments above hold: the result is published whichever way it lands, raw output included, and nothing is
tuned after the first look without saying so.

## What is measured

| | Case | Figure |
|---|---|---|
| 1 | 100 simulated phones register, all at once | time until the last one is registered; median and 95th percentile per phone |
| 2 | the same, and each sets up one IPv4 session as soon as it is registered | the same for the session, from the request to the accept |
| 3 | one phone, TCP and UDP, down and up, 60 s each | Mbit/s, loss, CPU seconds of the user plane per gigabyte |
| 4 | the same with 10 phones | the same |
| 5 | all programs at rest, and after case 2 | memory |

Three runs of each case, each from a fresh start and with empty stores. Median and spread are reported, and every run is kept.

## What is held equal

- One machine, one after the other, nothing else running. CI is off the machine during a run.
- The same simulator (our fork of UERANSIM at the pinned commit), the same number of phones, 5G-AKA, null-scheme SUCI,
  128-NEA2 and 128-NIA2, one slice, one data network, one PDR pair and one rate limit that is not reached.
- Every program in a container on one Docker network.
- SBI security: ours always has TLS with client certificates and OAuth2. free5GC v4.3.0 cannot have both: with `https` and
  `oauth: true` its NRF asks for client certificates, which its other programs do not send (found when setting it up, before
  any measurement). So it is measured twice, as it comes (`http`, OAuth2) and with `https` without OAuth2.
- Charging on in both: usage reports at the same volume. (Changed on 2026-12-27, see below: free5GC without quota.)
- Ours is a Release build; free5GC runs from its published images, tag v4.3.0, with their digests recorded.

- The core's programs find each other over the Docker network, not over a loopback interface, at both.
- Each subscriber starts at the same authentication sequence number (0x23).

## Settled while the scripts were written, before any time was read

- Case 2 was first asked for over the simulator's command line. That stops the phone's radio while it asks, and the first
  request is lost for 16 s. So the phones ask themselves, as the row above says now.
- A phone that heard the cell before its system information searched again only 2.5 s later, so the phones began in two
  groups. The simulator searches again at once now (one change in our fork, the pinned commit is moved to it). A run in which
  the phones do not all begin within 250 ms does not count.
- The simulator can lose a phone's first message between its phone and its gNB, before it reaches the core. Such a run does
  not count and is repeated, and its output is kept. A request that a phone repeats because the core did not answer counts, and
  the phone's time begins at its first request.
- Ours also runs its BSF and its NSACF, and asks both for each session, as `make lab-up` does. free5GC has neither here. The
  usage analytics (NWDAF) are off at ours, free5GC v4.3.0 in this set-up has none.

## Changed after the first look, on 2026-12-25

The first rounds are published too (`first-look`). They showed two things, and all rounds were then done again:

- **Ours needed 6.2 to 6.6 s for 100 sessions at once.** The CHF sent each charging record to Doris by itself and the session
  waited for it, although the record was already in the journal on disk. Records now go in batches when there is a journal
  (ADR-0889). This is a change of the product and its default setting, not of the test. No figure of free5GC's sessions was
  known at that time.
- **The simulator's gNB crashed in about one of three runs**, and sometimes lost a phone's first message: two threads used one
  table without a lock. It is fixed in our fork, for both systems.

## Changed on 2026-12-27, before any valid figure of free5GC's sessions or data

With the settings that free5GC v4.3.0 comes with, neither could be measured. Both changes are in its favour, and ours keeps its full
online charging:

- **Its CHF without the transfer of CDR files** (`cgf`). With it 2 of 5 sessions were set up when they started together: the CHF hangs
  (free5GC issue 591, open). Without it 5 of 5.
- **Its subscribers without a charging rule.** With the rule that its own web console suggests, a phone got no measurable TCP data: each
  grant is 1000 bytes. With grants of 10 MB, 10.8 MB went through; the CHF granted anew and the SMF told the UPF, and nothing more passed. The
  cause was not looked for. The kernel module also has open memory faults in the handling of used-up quota (`gtp5g` issue 188 and pull
  requests 186 and 189), so this is not run on the measuring machine again. Without a rule free5GC still opens a charging session at its
  CHF for each PDU session, but counts no quota.

One phone's log was also not read, as it has no phone number in its lines (`figures.py`); a flow now ends after its time plus 10 s.

## Changed on 2026-12-28, after the first data runs

The first 18 data runs are published too ([`v0.4.0/data-first`](results/free5gc-v4.3.0/v0.4.0/data-first)). They broke two of the rules above, and all were done again:

- **free5GC sent a usage report for nearly every packet.** Its shipped `urrThreshold` is 1000 bytes; ours reports each 80 MB. "Usage reports at the
  same volume" was the rule, so it has 80 MB now. That is in its favour: its programs, the kernel module and Docker's log no longer work on reports.
- **One phone of ours stopped at 978 Mbit/s**, a speed limit of 1 Gbit/s that was written in the code of our PCF. "One rate limit that is not reached"
  was the rule. It is a setting now (ADR-0947) and is 100 Gbit/s in the test, as free5GC's. The product still ships with 1 Gbit/s.

The registrations and sessions were not done again: no phone sends data in them.

## How cases 3 and 4 are run

- UDP is offered at 300 Mbit/s for all phones together, in packets of 1300 bytes. TCP takes what it gets.
- The CPU time is given twice: of the user plane's container, and of the whole machine. free5GC's user plane works in the
  kernel, so its container shows almost nothing; the machine's figure has the simulator and iperf3 in it, at both.

## Known asymmetries

- free5GC's user plane is a kernel module (`gtp5g`, source of 0.10.3 plus the fix for this kernel; the version it reports is changed to
  0.10.2, because free5GC v4.3.0 refuses 0.10.3), ours is a program that uses the kernel's sockets and TUN. This is a
  design difference and is what case 3 shows.
- free5GC's programs do not check the server's certificate; ours do.
- free5GC keeps its state in MongoDB, ours in PostgreSQL and Valkey.
- Our charging writes records to Doris, free5GC's writes CDR files.
- The simulator has a speed limit of its own. If both systems reach the same figure in case 3, it is the simulator's, and is
  reported as such.

## What makes a run invalid

A phone that is not registered or has no session, a restart of a program, an error in an SBI answer, or another load on the
machine (more than 5 % CPU before the start).
