# ransim -- UERANSIM-based RAN/UE simulator

Arms-length external test tool, not part of this project's own source tree. See
`docs/DECISIONS.md` ADR-0016 for the full rationale (license, why it's fetched instead of
vendored, why it's a separate directory, current scope/deferred items).

## What this is

[UERANSIM](https://github.com/aligungr/UERANSIM) (tag `v3.3.0`, commit
`6bf5a1a96aaef6ae8778b9d8b477ac6e2bbf8156`), an open-source, 3GPP-Release-15-conformant 5G-SA UE
and gNodeB simulator: real NGAP (N2) and NAS (N1) control-plane messages, real GTP-U (N3) user
plane. The NR radio interface itself is simulated over UDP loopback, not real RF.

**Update 2026-12-06 (ADR-0747): UERANSIM is now modified.** `fetch-and-build.sh` fetches the project's
public AGPL-3.0 fork, https://github.com/core5gaBssOss/UERANSIM, at `34f8db07`: upstream v3.3.0
(commit below) plus the network-requested PDU session modification patch for voice phase 2
(ADR-0745). The patched source is public in the fork, as AGPL-3.0 section 13 requires; none of it is
in this repository. A `vendor/UERANSIM` built from upstream v3.3.0 must be deleted and re-fetched
(the script stops and says so). The paragraph below describes the unmodified setup of ADR-0016.

**Update 2026-12-24 (ADR-0881):** the script now fetches `0b8ae57f` (branch `ipv6-pdu-sessions`): the
commit above plus IPv6 and IPv4v6 sessions in the UE and the gNB.

**Update 2026-12-24 (ADR-0882):** the script now fetches `0ce2bf05` (branch `handover`): upstream v3.4.0 instead of
v3.3.0, with the patches above and handover between two gNBs. The gNB of v3.3.0 answers no phone that comes back from
idle. Delete `vendor/UERANSIM` and run the script again. New gNB commands: `nr-cli <gnb> -e "handover <ue-id>
<target-nci> [--xn <address>] [--direct] [--no-forwarding] [--prepare-only]"` and `handover-cancel <ue-id>`. The link
between two gNBs is a format of this simulator, not XnAP.

**Update 2026-12-24 (ADR-0883):** the script now fetches `306389f6` (same branch): the gNB takes a new uplink tunnel from a
PDU Session Resource Modify Request, which the SMF sends when a UPF near the gNB joins or leaves the session. Delete
`vendor/UERANSIM` and run the script again.

**Update 2026-12-25 (gap PERF-01):** the script now fetches `2f342002` (same branch): a phone without a cell searches again as
soon as it has the cell's system information, not 2.5 s later, so many phones started at once also register at once. And the
gNB no longer crashes or loses a phone's first message when many phones appear at the same moment: two threads used its table
of phones without a lock (also in the original UERANSIM v3.4.0).

**Update 2026-12-25 (ADR-0890):** the script now fetches `f41c57db` (branch `sms`): with `smsSocket: <path>` in its
configuration a phone asks for SMS over NAS and passes the SMS messages (CP, TS 24.011) between the network and a program at
that Unix datagram socket (the program's own is `<path>.sms`). A phone in idle does not send. Used by
`scripts/test/sms-in-containers.sh`. Delete `vendor/UERANSIM` and run the script again.

**License: AGPL-3.0** (dual-licensed with a commercial option by its author). We run it
**unmodified**, as its own separate process, talking standard protocols (NGAP/SCTP, NAS, GTP-U)
to our NFs over the wire -- never linked into any binary in `libs/` or `nfs/`. Do not vendor its
source into this repository, do not copy code from it into `libs/`/`nfs/`, and do not modify the
checked-out copy in `vendor/` and redistribute that modified copy -- any of those would change the
license analysis in ADR-0016.

## Layout

- `fetch-and-build.sh` -- clones the pinned commit into `vendor/UERANSIM/` (gitignored, not
  committed) and builds it there.
- `vendor/` -- gitignored. Created by `fetch-and-build.sh`. Not part of this repository's git
  history.
- `config/gnb.yaml`, `config/ue.yaml` -- the lab config `nr-gnb`/`nr-ue` need. Both are in the
  repository (an earlier version of this section said they were not; corrected 2026-11-10,
  ADR-0572 v0.2.0 item 1). What they point at, checked against the repo on 2026-11-10 by reading,
  not by running:
  - `gnb.yaml` `amfConfigs` = `127.0.0.5:38412`, the AMF's `ngap_bind_address`/`ngap_bind_port`
    in `config/amf.json`; PLMN 999/70, TAC 1, S-NSSAI sst 1 / sd 1.
  - `ue.yaml` SUPI `imsi-999700000000001` with the TS 35.207 Test Set 1 K/OP/AMF, the subscriber
    the UDR seeds (`nfs/udr/src/main.cpp`); one `IPv4` session on DNN `internet`, which is the
    SMF's `ue_ipv4_pools` entry in `config/smf.json`.
- **What drives the UE in this project's tests.** The integration tests do not use UERANSIM; they
  use the project's own NAS/NGAP driver, `tests/integration/ue_nas_driver.cpp`, so registration,
  PDU session establishment and N2/Xn handover are proven against the project's own codec. Nothing
  in CI runs UERANSIM. A recorded UERANSIM registration and PDU session run against the core is
  below, under "Recorded run" (ADR-0572, v0.2.0 item 5); it was done once by hand, not in CI.

## Usage

```
./fetch-and-build.sh
cd vendor/UERANSIM/build
./nr-gnb -c ../../../config/gnb.yaml
./nr-ue  -c ../../../config/ue.yaml   # separate terminal
```

## Prerequisites

`cmake`, a C++17 compiler, and `libsctp-dev` (Ubuntu/Debian package name; UERANSIM's NGAP
transport is real SCTP, not simulated).

For user-plane traffic (`uesimtun0`), `nr-ue` must run as root. It creates the TUN device and runs
`ip rule` / `ip route` itself, so file capabilities on the binary are not enough.

On Ubuntu 26.04 one more file is needed. `nr-ue` opens `/etc/iproute2/rt_tables` (UERANSIM v3.3.0
appends a routing table per UE). Ubuntu 26.04 ships that file only as
`/usr/share/iproute2/rt_tables`, with no `/etc/iproute2/`. Without it, the UE registers and
establishes its PDU session, then logs
`TUN configuration failure [Could not open '/etc/iproute2/rt_tables']` and passes no traffic. Create
the local copy once, as root:

    mkdir -p /etc/iproute2 && cp -n /usr/share/iproute2/rt_tables /etc/iproute2/rt_tables

This was found on mastermind-007 on 2026-12-04 during the E2E CDR run.

## Recorded run (2026-11-16)

One manual run of UERANSIM v3.3.0 (the pinned commit above, built unmodified by
`fetch-and-build.sh`) against the core's NFs as local processes. It shows that a third-party gNB and
UE complete NG Setup, 5G-AKA registration and a PDU session establishment against this core's
AMF/AUSF/UDM/UDR/SMF/PCF. It does **not** show user-plane traffic (see "Not shown" below).

What ran: `nrf udr udm ausf pcf nssf smf upf amf` from `build/` (binaries last compiled
2026-11-15; the exact commit they were built from was not recorded, so this is not tied to a git
SHA), started with `.claude/skills/run-5gc-r19/driver.sh up nrf udr udm ausf pcf nssf smf upf amf`.
SBI ports are shifted by +10000 by that driver; the AMF's NGAP listener (`127.0.0.5:38412`) is not,
which is what `config/gnb.yaml` points at. Datastores: Postgres for the UDR on 5437 and Valkey on
6379 (local containers). Run from `simulators/ransim/`:

```
vendor/UERANSIM/build/nr-gnb -c config/gnb.yaml
vendor/UERANSIM/build/nr-ue  -c config/ue.yaml        # as a normal user, not sudo
vendor/UERANSIM/build/nr-cli imsi-999700000000001 -e ps-list
```

`nr-gnb` (excerpt, full lines kept):

```
[2026-11-16 12:36:16.356] [sctp] [info] SCTP connection established (127.0.0.5:38412)
[2026-11-16 12:36:16.357] [ngap] [debug] Sending NG Setup Request
[2026-11-16 12:36:16.360] [ngap] [debug] NG Setup Response received
[2026-11-16 12:36:16.360] [ngap] [info] NG Setup procedure is successful
```

`nr-ue` (filtered to the NAS procedure lines; timestamps are local time):

```
[2026-11-16 12:36:26.796] [nas] [debug] Sending Initial Registration
[2026-11-16 12:36:26.858] [nas] [debug] Authentication Request received
[2026-11-16 12:36:26.858] [nas] [debug] Sending Authentication Failure due to SQN out of range
[2026-11-16 12:36:26.869] [nas] [debug] Authentication Request received
[2026-11-16 12:36:26.872] [nas] [debug] Security Mode Command received
[2026-11-16 12:36:26.878] [nas] [debug] Registration accept received
[2026-11-16 12:36:26.878] [nas] [info] Initial Registration is successful
[2026-11-16 12:36:26.878] [nas] [debug] Sending PDU Session Establishment Request
[2026-11-16 12:36:27.166] [nas] [debug] PDU Session Establishment Accept received
[2026-11-16 12:36:27.166] [nas] [info] PDU Session establishment is successful PSI[1]
[2026-11-16 12:36:27.166] [app] [error] TUN interface could not be setup. Permission denied. Please run the UE with 'sudo'
```

`nr-cli ... -e ps-list` after that:

```
PDU Session1:
 state: PS-ACTIVE
 session-type: IPv4
 apn: internet
 s-nssai:
  sst: 0x01
  sd: 0x000001
 emergency: false
 address: 10.45.0.1
 ambr: up[1Gb/s] down[1Gb/s]
 data-pending: false
```

`10.45.0.1` is from the SMF's `internet` pool. The AMF log shows the matching steps (SQN
resynchronisation, RegistrationAccept, RegistrationComplete verified, AM Policy Association with
the PCF, SM context established with the SMF), and the SMF logs "PDU Session Establishment Accept
delivered to AMF".

Observations:

- The first Authentication Request carried an SQN the UE rejected (`Received SQN [FF9BB4D0B607]`,
  `SQN-MS [000000000000]`, "Sending Authentication Failure due to SQN out of range"). The AMF
  answered with its SQN resynchronisation retry and the second challenge succeeded. This is the
  AMF's handling of an AUTS failure working as designed, not an error. Why the first challenge's
  SQN was out of range was not investigated (not looked into: the seeded SQN versus the UE's
  configured one).
- Registration took about 82 ms and PDU session establishment about 288 ms in this run. Single
  run, loopback, debug logging: not a performance measurement.

Not shown, a gap:

- **No user plane.** `nr-ue` logged `TUN interface could not be setup. Permission denied. Please run
  the UE with 'sudo'`, so no `uesimtun0`, no ping or traffic through the UPF. As a local process the
  UPF also has no XDP datapath (`run-5gc-r19` skill), so N3 forwarding is not exercised either way.
  Establishing the PDU session (N1/N2/N11/N4 signalling) is what this run proves; data transfer is
  not proven by it.
- One UE, one run, IPv4 only, no deregistration, handover, or paging.

## Recorded run (2026-12-02, after ADR-0659)

Two manual runs of the same UERANSIM v3.3.0 against the core's NFs as local processes, built from
branch `fix/ngap-aper-asn1c-fork` on top of `1ed0e79c` with the NGAP codec generated by the
mouse07410 asn1c fork (ADR-0659), uncommitted working tree at the time. Same driver command, NFs,
ports, datastores and configs as the 2026-11-16 run above.

Why it was rerun: with v0.2.0 (`731b4d27`) the PDU session failed. ADR-0643 moved the PDU Session
Establishment Accept into an NGAP PDU Session Resource Setup Request, and `nr-gnb` logged "Unable to
decode a PDU session resource setup request transfer. Ignoring the relevant item", because the
transfer was not standard Aligned PER (ADR-0659). The 2026-11-16 run predates ADR-0643 and did not
exercise that message.

`nr-gnb` (second run, the `[ngap]`/`[gtp]` lines):

```
[2026-12-02 21:52:48.155] [ngap] [info] NG Setup procedure is successful
[2026-12-02 21:52:51.141] [ngap] [debug] Initial NAS message received from UE[1]
[2026-12-02 21:52:51.702] [ngap] [info] PDU session resource(s) setup for UE[1] count[1]
[2026-12-02 21:52:51.702] [gtp] [error] PDU session resource could not be created, UE context with ID[1] not found
```

`nr-ue` (second run, last lines):

```
[2026-12-02 21:52:51.338] [nas] [info] Initial Registration is successful
[2026-12-02 21:52:51.702] [nas] [debug] PDU Session Establishment Accept received
[2026-12-02 21:52:51.702] [nas] [info] PDU Session establishment is successful PSI[1]
[2026-12-02 21:52:51.702] [app] [error] TUN interface could not be setup. Permission denied. Please run the UE with 'sudo'
```

`nr-cli imsi-999700000000001 -e ps-list`: `state: PS-ACTIVE`, `session-type: IPv4`, `apn: internet`,
`sst: 0x01`, `sd: 0x000001`, `address: 10.45.0.2`, `ambr: up[1Gb/s] down[1Gb/s]`. (The first run got
10.45.0.1.)

The core's side of TS 23.502 4.3.2.2.1, first run: the AMF logged "sent PDUSessionResourceSetupRequest
(122 bytes) ... (TS 23.502 4.3.2.2.1 step 12)"; the SMF logged "N4 Session Establishment succeeded"
(step 10) and, after the gNB's PDU Session Resource Setup Response, "PDU_RES_SETUP_RSP real N4
Session Modification succeeded (UP F-SEID=0x1, new gNB TEID=0x1)" (steps 14-16). So the gNB decoded
the SMF's transfer, answered with its own DL tunnel, and the SMF decoded that and updated the UPF.

Not shown, gaps:

- **No user plane, for two reasons.** (1) As on 2026-11-16, `nr-ue` ran without sudo, so it had no
  TUN interface. (2) `nr-gnb`'s GTP layer reported "UE context with ID[1] not found" for the PDU
  session. The AMF never sends an NGAP Initial Context Setup Request (TS 38.413 8.3.1): the
  Registration Accept goes in a Downlink NAS Transport, so the gNB holds no UE context. That this
  is why UERANSIM's GTP layer has no context was inferred from its log, not from its source. The gNB
  still answered the PDU Session Resource Setup Request with a Setup Response. This is an AMF gap
  open before ADR-0659, not caused by it.
- Two runs, one UE, IPv4 only, no deregistration, handover or paging. Timings not measured.
