# NRF NFDiscovery: this project vs free5GC v3.4.4

ADR-0329. Method fixed in `docs/BENCHMARK_METHOD.md` **before** these numbers existed. Reproduce
with `scripts/run-free5gc-comparison.sh`.

## Result

Median of 3 runs, 15 s each after 2 s warmup. Every run verified all-200; any run recording a
non-200 is refused rather than reported.

| Case | System | Throughput (req/s) | p50 ms | p99 ms | p99.9 ms |
|---|---|---:|---:|---:|---:|
| closed-loop c1 | **this project** | **1932** | 0.310 | 2.536 | 3.030 |
| closed-loop c1 | free5GC | 1061 | 0.910 | **1.618** | **2.227** |
| closed-loop c8 | **this project** | **10363** | 0.565 | 3.987 | 5.404 |
| closed-loop c8 | free5GC | 3551 | 2.106 | 4.702 | 6.739 |
| closed-loop c32 | **this project** | **16401** | 1.748 | 4.921 | 7.758 |
| closed-loop c32 | free5GC | 3988 | 7.251 | 21.484 | 28.041 |
| open-loop 2000 rps | this project | 2000 | 0.445 | 2.917 | 4.265 |
| open-loop 2000 rps | free5GC | 2000 | 1.076 | 2.981 | 10.831 |

Throughput ratio: **1.82x at c1, 2.92x at c8, 4.11x at c32.**

**free5GC is better at one thing here and it is not buried:** at concurrency 1 its p99 (1.618 ms)
and p99.9 (2.227 ms) beat this project's (2.536 / 3.030 ms), despite lower throughput. Our tail at
low concurrency is worse than theirs. At c32 that reverses sharply -- their p99 is 21.5 ms against
our 4.9 ms.

Neither system saturated at the 2000 rps open-loop rate; both delivered it. The latency at that
fixed rate is the coordinated-omission-corrected comparison, and it favours this project at p50
(0.445 vs 1.076 ms) with a much closer p99 (2.917 vs 2.981 ms).

## What this measures

One path -- `SearchNFInstances` -- on one machine. It is **not** a general claim that this project
is faster than free5GC. AMF registration, PDU session establishment and user-plane throughput are
not measured, because they need UERANSIM and the `gtp5g` kernel module, and installing a kernel
module on the developer's machine was out of scope. Nothing here says anything about those paths.

## Why free5GC's number is what it is

**free5GC's NRF performs one MongoDB query per discovery request** -- measured, not assumed: 2004
Mongo query opcounters for 2003 discovery requests. This project's NRF holds NF profiles in
process. That is a real architectural difference, not a handicap imposed by the test setup, and it
was deliberately not neutralised: it is part of what free5GC is. A reader should weigh the ratio
knowing that a durable, restart-surviving, horizontally-shareable profile store is being compared
against an in-process map that is none of those things. This project's own state-externalisation
work (P11) would move it toward free5GC's design, and would cost some of this margin.

## Conditions

- 11th Gen Intel Core i7-11370H, 8 cores, 15.4 GiB, Linux 7.0.0-30.
- Both systems: HTTP/2 over TLS, OAuth2 bearer validated per request, identical query string, one
  UDM and one AMF registered, same `sbi-loadgen` binary, loopback, load generator on the same host.
- This project built **Release**. free5GC is its published v3.4.4 release image.
- Firefox was resident during the runs and is recorded in `environment.txt`. The machine was not
  otherwise quiesced.

## Checks that were run before believing any of this

- **Build type.** `CMAKE_BUILD_TYPE=Release`. The default `build/` tree is Debug, and ADR-0263's
  earlier baseline was measured there without disclosing it -- see that ADR's correction.
- **The load generator is not the bottleneck.** Two generator processes at concurrency 16 each
  aggregated 16349 req/s against one process at concurrency 32's 16435 req/s -- effectively
  identical, so the single generator was not the limit and these are the server's numbers.
- **Connections are reused,** so the mTLS asymmetry amortises: concurrency 8 produced 9 established
  connections carrying ~10258 requests each, not a handshake per request.
- **All-200 enforced.** One intermediate run recorded 12358 req/s of 401s after a token expired --
  a good-looking number measuring the rejection path. The guard refused it.

# The whole core against free5GC v4.3.0, first part

2026-12-25, gap PERF-01, [ADR-0889](decisions/ADR-0889-charging-answers-do-not-wait-for-doris-and-the-core.md). The rules are in
[`BENCHMARK_METHOD.md`](BENCHMARK_METHOD.md), every run is in [`results/free5gc-v4.3.0`](results/free5gc-v4.3.0), the scripts are
in `scripts/benchmark/free5gc`.

## 100 phones register at once

Milliseconds. Three runs each; each figure is run 1 / 2 / 3.

| | until the last one | per phone, median | per phone, 95 % |
|---|---|---|---|
| ours: TLS with client certificates, OAuth2 | 230 / 233 / 225 | 185 / 179 / 174 | 207 / 206 / 203 |
| free5GC: `http`, OAuth2 (as it comes) | 722 / 582 / 655 | 528 / 499 / 572 | 595 / 558 / 639 |
| free5GC: `https`, no OAuth2 | 621 / 603 / 596 | 447 / 431 / 420 | 491 / 479 / 460 |

## The same, and each sets up an IPv4 session

| | all registered | all sessions | per session, median | per session, 95 % |
|---|---|---|---|---|
| ours | 236 / 245 / 213 | 296 / 323 / 291 | 182 / 212 / 184 | 264 / 291 / 261 |
| free5GC | not measured yet | not measured yet | | |

Before ADR-0889 ours needed 6588 and 6445 ms for all sessions (`first-look`).

## Memory, MiB

| | programs at rest | after 100 registrations | databases after |
|---|---|---|---|
| ours | 307 / 246 / 251 | 419 / 350 / 347 | 3098 / 2455 / 2437 |
| free5GC `http` | 270 / 111 / 161 | 376 / 211 / 243 | 178 / 90 / 128 |
| free5GC `https` | 111 / 109 / 110 | 204 / 196 / 194 | 91 / 90 / 90 |

Ours includes a BSF, an NSACF, the product catalogue and the balances, which free5GC does not have here, and its databases
include Doris. The first run of a kind is higher where the programs' files were not in the disk cache yet. Docker counts a part
of that cache.

## Conditions

Intel Core Ultra 9 275HX, 30 GiB, Linux 7.0.0-56. Release build of ours; free5GC's published images, digests in each run's
`programs.txt`. No CI job on the machine, less than 2 % CPU before each run. No run of these rounds was invalid.

## What this does not say

free5GC's sessions and the speed of data are not measured yet: they need its kernel module. 100 phones are few, and all came
from one simulated gNB.

# The whole core against free5GC v4.3.0, all cases

2026-12-28, gap PERF-01, for v0.4.0. This is the full comparison: registrations, sessions, data and memory, with the core that v0.4.0 is
made from (`89841d0d`). It is newer than the first part above. The rules, with each change and its reason, are in
[`BENCHMARK_METHOD.md`](BENCHMARK_METHOD.md); every run is in [`results/free5gc-v4.3.0/v0.4.0`](results/free5gc-v4.3.0/v0.4.0).

**In short.** Ours registers 100 phones in about half of free5GC's time or less, and moves 13 to 22 % more TCP data. free5GC needs
less processor time for each gigabyte and much less memory, and with `https` its single session is a little quicker.
free5GC's SMF crashed in 7 of 24 runs in which several phones asked for sessions at once, `data-first` included; ours in none of 9.

## 100 phones at once, milliseconds

Median of three runs, with the three runs in brackets.

| | ours: TLS with client certificates, OAuth2 | free5GC: `http`, OAuth2 | free5GC: `https`, no OAuth2 |
|---|---|---|---|
| Registration only: until the last one | **249** (269, 249, 244) | 704 (744, 617, 704) | 497 (475, 497, 637) |
| per phone, median | **212** (235, 212, 204) | 514 (530, 510, 514) | 428 (396, 428, 463) |
| per phone, 95 % | **230** (253, 230, 223) | 566 (611, 566, 564) | 475 (445, 475, 507) |
| With a session each: all registered | **274** (248, 289, 274) | 647 (665, 627, 647) | 685 (572, 685, 751) |
| all sessions up | **315** (315, 333, 312) | 508 (508, 483, 581) | 487 (483, 515, 487) |
| per session, median | 206 (206, 222, 186) | 248 (248, 270, 247) | **192** (200, 186, 192) |
| per session, 95 % | 280 (280, 299, 261) | 313 (313, 331, 296) | **222** (286, 219, 222) |

The registration and the session times are counted from the first request of their own kind.

## Data

TCP takes what it gets; median, with the runs in brackets.

| | | ours | free5GC `http` | free5GC `https` |
|---|---|---|---|---|
| 1 phone | TCP down, Mbit/s | **2122** (2111, 2122, 2130) | 1848 (1749, 1848, 1858) | 1836 (1840, 1836, 1735) |
| | TCP up, Mbit/s | **1871** (1846, 1899, 1871) | 1594 (1594, 1598, 1585) | 1578 (1566, 1578, 1591) |
| | processor time of the machine, down / up, s per GB | 36.6 / 33.0 | **23.3 / 23.0** | 23.5 / 23.2 |
| 10 phones | TCP down, Mbit/s | **1953** (1929, 1953, 1954) | 1733 (1722, 1745) | 1733 (1730, 1746, 1733) |
| | TCP up, Mbit/s | **1734** (1728, 1734, 1740) | 1421 (1405, 1436) | 1418 (1420, 1418, 1394) |
| | processor time of the machine, down / up, s per GB | 41.7 / 41.1 | **27.5 / 29.4** | 27.5 / 29.4 |

UDP at 300 Mbit/s for all phones together arrived at each system. free5GC lost nothing. Ours lost 0.003 to 0.018 % up in the runs with
one phone and nothing in the other cases. The machine's time for it, down / up in s per GB:

| | ours | free5GC `http` | free5GC `https` |
|---|---|---|---|
| 1 phone | 31.2 / 40.4 | **28.7 / 25.4** | 29.4 / 25.7 |
| 10 phones | 40.0 / 43.5 | 34.5 / **31.8** | **34.0** / 31.9 |

The machine's time includes the simulator and iperf3 at both. The container of our UPF used 6.2 to 7.7 s per GB of TCP and 3.1 to 5.5 of
UDP. free5GC's container shows 0.01, because its work is done in the kernel, so only the machine's figure compares the two.

## Memory of the programs, MiB

Median of three runs.

| | ours | free5GC `http` | free5GC `https` |
|---|---|---|---|
| at rest (registration runs) | 217 | 149 | **114** |
| after 100 registrations | 348 | 234 | **205** |
| after 100 registrations and sessions | 480 | 278 | **243** |
| databases, after sessions | 2958 | **90** | **89** |

Ours includes a BSF, an NSACF, the product catalogue and the balances, and its databases include Doris.

## Runs that did not count

- **free5GC, 7 runs.** Its SMF ended with `fatal error: concurrent map writes` in `GenerateDefaultPathToUPF`: once with 100 phones, six
  times with 10 phones. Each time the run was repeated, up to three attempts. The third `http` run with 10 phones failed at all three, so
  there are two valid ones. The logs are in the raw results.
- **Ours: none.**

## What free5GC was given

Its defaults could not be measured, or not fairly. Each change is in its favour: no transfer of CDR files (with it 2 of 5 sessions came up,
its issue 591), no quota (with it the data stopped), and a usage report each 80 MB as at ours in the place of each 1000 bytes. So it
**did no online charging of data here, and ours did**. The data runs before the last change are in `data-first`: free5GC reached 1327 to
1376 Mbit/s down with one phone then, and ours stopped at 979 at its own limit of 1 Gbit/s, which is a setting now
([ADR-0947](decisions/ADR-0947-the-speed-limit-of-a-session-without-a-subscribed-one-is-a.md)) and still the shipped value.

## Conditions, and what this does not say

The machine of the first part, one simulated gNB, Release build of ours, free5GC's published images, no CI job on the machine and less than
5 % CPU before each run. free5GC's kernel module is `gtp5g` as the method describes. 100 phones and 10 data flows are few: nothing here
says how either system does with 100,000 phones. The simulator and iperf3 share the processor with the core, so the data figures
are of this machine, not a limit of either core. No real radio and no real phone was used.
