## ADR-0947: The speed limit of a session without a subscribed one is a setting of the PCF

**Date:** 2026-12-28. **Status:** Accepted. Found by the comparison with free5GC (gap PERF-01 of ADR-0860), for v0.4.0.

**Context.** The SMF's request for a session policy has no `subsSessAmbr`. The PCF then authorizes a Session-AMBR of 1 Gbps each way, which was
written in its code. The UPF enforces it, so one phone got 978 Mbit/s of TCP however fast the machine was, and an operator could not change it.

**Decision.** `config/pcf.json` has `default_session_ambr` with `uplink` and `downlink`, each a BitRate of `TS29571_CommonData.yaml`. It is on the
PCF's screen of the operator GUI. As shipped, and without the key, it is 1 Gbps each way as before. A value that is no BitRate, or zero, stops the PCF
at start. A rate from a spending limit or from the analytics applies as before.

**Not done (disclosed).**

- The SMF does not send the `sessionAmbr` of the subscriber's session data to the PCF, so all sessions without another policy have this one limit.
- The limit of a UE for the AMF (`ueAmbr`, N15) without a subscribed one stays 1 Gbps in the PCF's code.
- The new setting was not tried in a browser.

**Verified (2026-12-28).** `PcfDnnPolicy.TheSessionLimitWithoutASubscribedOneIsASetting`: the shipped value, other values, six refused ones. With real
programs and a simulated phone: at 100 Gbps one phone gets more than 1 Gbit/s ([figures](../BENCHMARK_RESULTS.md)), at 1 Gbps 978 Mbit/s.

**Rejected alternatives.** A higher number in the code: it is an operator's decision. No limit when none is subscribed: `authSessAmbr` is what the SMF
gives the UPF and the phone, so each session needs a value.
