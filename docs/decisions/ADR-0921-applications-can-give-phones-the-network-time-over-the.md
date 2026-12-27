## ADR-0921: Applications can give phones the network time over the radio, N89

**Date:** 2026-12-26. **Status:** Accepted. Reference point N89, step 8 of the N1 to N100 program.
Builds on [ADR-0498](archive/ADR-0498-tsctsf-increment-1-ntsctsf-qosandtscassistance-for-af.md) (TSCTSF),
[ADR-0899](ADR-0899-the-nef-asks-the-amfs-how-many-ues-are-in-an-area.md) (areas at the AMF) and
[ADR-0917](ADR-0917-the-pcf-of-a-session-tells-the-pcf-of-its-ue-n43.md) (policy changes reach the gNB).

**Context.** A gNB can give phones an exact time, for example for power grids or factory machines. An application function may ask for
this for its phones, in an area and for a period. The NEF already offered this API (`ASTI`), but only stored the request.

**The procedures.** TS 23.502 V19.9.0 4.15.9.4 (steps 1 to 9); TS 23.501 V19.8.0 5.27.1.9 to 5.27.1.11; TS 29.565 V19.7.0 5.4 and 6.3;
TS 29.522 V19.7.0 4.4.24.3; TS 29.518 (event `PRESENCE_IN_AOI_REPORT`); TS 29.521 (the PCF for a UE); TS 29.534 and TS 29.507 (feature
`AccessStratumTime`); TS 38.413 9.3.1.220. The APIs come from `TS29565_Ntsctsf_ASTI.yaml`, `TS29522_ASTI.yaml`,
`TS29518_Namf_EventExposure.yaml`, `TS29521_Nbsf_Management.yaml`, `TS29534_Npcf_AMPolicyAuthorization.yaml` and
`TS29507_Npcf_AMPolicyControl.yaml`.

**Decision.**

- The TSCTSF serves `Ntsctsf_ASTI`. The subscription of each UE at the UDM decides whether it may have the time, how exact, where and
  when. Without an answer of the UDM nothing is given.
- For a request with an area the TSCTSF subscribes at every AMF that may serve it (N89), and looks for new AMFs regularly. Only UEs in the
  area get the time.
- The PCF registers at the BSF as the PCF for the UE, and the BSF tells the TSCTSF, also when the UE registers later. The TSCTSF gives the
  setting to that PCF.
- When several applications ask for one UE, the time is on if any of them wants it, with the smallest error budget.
- The PCF changes the policy at the AMF. The AMF tells the gNB at once, and again at each new connection and handover. When the policy no
  longer has a setting, the gNB is told "disabled".
- The application hears when the time goes on or off for each UE. It never sees a SUPI; a group member without a GPSI is left out.
- A start time in the past means now. When the stop time comes, the configuration ends as if it had been deleted.
- What a PCF or an NF did not take is tried again every second.

**Verified** on 2026-12-26. `AmfTimeDistribution.AnApplicationTurnsTheTimeOverTheRadioOnAndOff` with real NRF, UDR, UDM, AUSF, PCF, SMF, AMF,
BSF, TSCTSF and NEF and a test gNB: the gNB gets the error budget, has it again after the phone was idle, and is told "disabled" when the
area no longer has the phone. Rules without processes: `TsctsfTime.*`, `TsctsfAmfs.*`, `PcfAccessTime.*`, `AmfAccessTime.*`, `NefTime.*` and
`AmfEventExposure.PresenceInAnAreaIsReportedWhenItChanges`.

**Not done (disclosed).**

- No clock quality and no timing status of the gNB (feature `NetTimeSyncStatus`, TS 23.502 4.15.9.5): `clkQltDetLvl` and `clkQltAcptCri`
  are dropped.
- The AMF doesn't use the time setting of the subscription alone (without an application).
- No PTP (`Ntsctsf_TimeSynchronization`). The older time synchronization APIs of the NEF still only store.
- Configurations are held in memory. After a restart of the TSCTSF the application has to replace its configuration, and the PCF keeps
  the old setting until the UE deregisters.
- At the NEF an area is tracking areas; countries and geographical areas are refused. The NEF knows one TSCTSF, from its settings.
- The PCF stores the other members of an application AM context (throughput, coverage) and doesn't act on them.
- Tested with a test gNB only. No real gNB has given out time.

**Rejected alternative.** To let the TSCTSF tell the AMF directly: it is shorter, but TS 23.502 gives the decision to the PCF, and only the
PCF can join the requests of several applications.
