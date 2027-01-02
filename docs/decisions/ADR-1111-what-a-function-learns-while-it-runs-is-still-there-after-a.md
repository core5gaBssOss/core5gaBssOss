## ADR-1111: What a function learns while it runs is still there after a crash

**Date:** 2027-01-02. **Status:** Accepted (the user: "add databases for the working data of UDM, PCF, BSF, NSACF and SMSF to v0.6.0, before step J"; "add databases for all 22 NFs").

**Context.** An audit of all 78 functions found 22 that forget everything when they are restarted, among them UDM, PCF, BSF, NSACF and SMSF: who is registered where, the running policies, which PCF has a session, how many phones a slice has, which phone can get SMS. The architecture (ADR-1049) says that running data is in Valkey.

**Decision.**

- `nf_config::KeptMap` (`libs/nf-config`): a map in memory that writes each change to Valkey first, and is filled from there at the start. UDM, PCF, BSF, NSACF and SMSF use it for 38 stores; then LMF, GMLC, NSSF, SCP and the event subscriptions of the UPF for 10 more. IDs go on after a restart, so none is given twice.
- **`docs/CAPABILITY_MAP.md`**, made from the code by `tools/capabilities/capability_map.py`: each function, its capabilities, tables, screens and tests, and what is missing. CI refuses an old one.
- **`scripts/test/kept-state.py`**: starts real functions, gives them data, kills them (SIGKILL), starts them again and asks. Each of the 22 gets its case when it is converted.

**Rejected alternatives.**

- *PostgreSQL for this data.* It changes with each registration and session; the same choice as ADR-0873.
- *Read Valkey at each request.* One more network trip for each look-up, and no answer while Valkey is away.

**Limits.**

- One running instance of each of these functions: a second one would not see the changes of the first.
- Still only in memory: in the PCF the running deliveries of UE policies, the limits from analytics, the visitors of a roaming partner and the influence data, which it reads from the UDR again.
- While Valkey is away, a change is refused or lost as in ADR-0873.
- **12 of the 22 functions are still to do:** akma-af, dcsf, gba-bsf, hss, imsas, ipsmgw, nssaaf, nswof, pcscf, scscf, sepp, tsctsf. The sessions of the UPF are not kept: the SMF has them.

**Verified.** 2027-01-02: `scripts/test/kept-state.py`, 5 of 5 functions, each killed twice; 119 integration tests of the five functions.
