## ADR-0866: The UPF receive buffer on N3 is a setting and its losses are counted

**Date:** 2026-12-23. **Status:** Accepted. Part of gap NET-01 of ADR-0860.

**Context.** The first run that sent TCP and UDP in both directions between a phone and a data network compared the
octets at the phone's interface with the UPF's usage report. The uplink differed. The missing packets were exactly
those the kernel dropped at the UPF's N3 socket (38 in one run): its receive buffer had the system's default size, and
a TCP burst filled it. The loss came before every count, so no metric showed it.

**Decision.**

1. `n3_receive_buffer_kilobytes` in `config/upf.json`, default 8192, 208 to 1048576, on the operator screen of N3. The
   UPF sets it with `SO_RCVBUFFORCE`, which `net.core.rmem_max` does not limit; without that right it falls back to
   `SO_RCVBUF` and logs a warning with the size it got.
2. The counter `upf_n3_receive_dropped_packets_total` shows what is still lost there. These packets are not in any usage
   report and are not charged.
3. `scripts/test/traffic-in-containers.sh` runs the whole chain with charging: ICMP, TCP and UDP both ways, then
   compares the phone's interface counters, the downlink octets on the N3 wire, the UPF's final usage report and the
   charging records in Doris. The containers are shared with the idle-phone test (`scripts/test/phone-in-containers.sh`).

**Not done (disclosed).**

- NET-01 stays open: it asks for two hosts, and this is one.
- When the simulator's own receive buffer drops downlink packets, the phone has fewer than the UPF sent. The script
  compares the usage report with the packets counted on the N3 wire, and prints the simulator's drops.
- One phone. The N3 receive path is still one thread and one packet per system call; its limit is not measured (PERF-01).
- The test does not run in CI: it needs UERANSIM, which is not in this repository.

**Verified (2026-12-23).** Two runs of the script passed. In the second: 30,094,671 octets uplink at the phone and
in the usage report; 29,987,029 downlink on the N3 wire, at the phone and in the report; 60,081,700 in the charging
records; no drops in the core. Before the change, two runs failed with 28 and 38 uplink packets lost. `UpfN6Config.TheN3ReceiveBufferIsCheckedAndHasADefault` runs in CI.

**Rejected alternatives.** Asking operators to raise `net.core.rmem_default`: it changes every socket on the host, and a
forgotten step loses traffic silently.
