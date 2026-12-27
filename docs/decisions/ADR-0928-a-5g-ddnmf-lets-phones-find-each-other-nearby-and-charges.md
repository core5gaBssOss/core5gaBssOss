## ADR-0928: A 5G DDNMF lets phones find each other nearby and charges it on N48

**Date:** 2026-12-27. **Status:** Accepted. Reference point N48, step 8 of the N1 to N100 program.
Builds on ADR-0906 (keys from AKMA), ADR-0911 (keys from GBA) and ADR-0926 (the library `event_charging`).

**Context.** N48 is between the 5G Direct Discovery Name Management Function (5G DDNMF) and the CHF. The CHF accepted ProSe charging, but
there was no 5G DDNMF. With 5G ProSe direct discovery a phone announces a code by radio, and phones near it recognise it without the
network in between. The 5G DDNMF gives out these codes, and it checks what a phone says it has heard.

**The procedures.** TS 24.554 V19.6.0, open discovery with model A: 6.2.2 (announce request), 6.2.4 (monitor request) and 6.2.8 (match
report), as XML on PC3a (10.5). Stage 2: TS 23.304 V19.6.0 4.3.2 and 6.3.1. Security: TS 33.503 V19.3.0 5.2.3 and 6.1.3.1. Charging: TS
32.277 V19.2.0 5.4.2.2 with the charging
information of table 6.5.2.1.1.

**Decision.**

- **A new function, `nfs/ddnmf`.** The code of an announcing phone has 184 bits by TS 23.003 24.3. The part that is this network's own holds
  the application, who announces, and the version of the metadata. A listening phone gets a mask for the application, so one filter finds
  everybody who announces it.
- **A phone signs in with the key of its SIM**, from AKMA or GBA, in TLS 1.3 with a pre-shared key (TS 33.535 B.1.3.2.2, TS 33.222
  5.4.0.2). The network knows who it is from that key alone; nothing in the message says it. Without a key there is no connection.
- **A match is believed only if it is real.** The code must be known, the time must be now, and the message integrity code must be that of
  the announcing phone's key (TS 33.503 A.6). The listening phone never gets that key.
- **Each step is charged on its own**: announcing, listening and a match, each with its own rating group, as ECUR, IEC or PEC. With ECUR
  and IEC nothing is given without the CHF's consent. A phone that sends the same request again gets the same answer and pays once.
  Stopping, a refusal and new metadata for a running announcement cost nothing.
- **Who may discover:** the subscriber data of the UDM (`prose-data`) and the setting `applications`, which names the apps, their ProSe
  application IDs, and whether an app may announce, listen, or both. Without the UDM's answer nobody is served.
- The discovery entries are in Valkey, sealed with AES-256-GCM, because they hold the keys. They survive a restart.
- The key sources of the `akma-af` are now the library `app_keys`, which both functions use. On the bill it is "Nearby discovery".

**An error in the specification's file.** `ProSeChargingInformation` of `TS32291_Nchf_ConvergedCharging.yaml` requires `aPIName`, a field
that it doesn't define. The 5G DDNMF doesn't send it, and the CHF doesn't ask for it.

**Rejected.** Storing a code for each listening phone and application: a mask does the same without a lookup of who announces. HTTP Digest,
as for the `akma-af`: TS 33.503 5.2.3 asks for TLS with a pre-shared key.

**Verified** on 2026-12-27.

- `DdnmfCodes.*`, `DdnmfMessages.*`, `DdnmfCharging.*`, `DdnmfPermission.*`: the codes, the integrity code against a value computed apart
  from this code, the XML, the charging information and the subscription.
- `DdnmfService.*`: one phone finds another; forged, old and foreign matches are refused; every refusal has its cause; an entry is renewed,
  changed and stopped; only a phone with its key gets in.
- `Ddnmf.*`: real NRF, UDR, UDM, AAnF, CHF and 5G DDNMF with a scripted balance. Each test ends on the money: the three steps, a restart,
  an empty account, no CHF, and the other two ways of charging.

**Not done (disclosed).**

- **Open discovery with model A in the own network only.** No restricted discovery, no model B, no relays, no country-wide or global
  application IDs, no wildcards, no application-controlled extension, no changes that the network starts.
- **No other network's 5G DDNMF** (TS 29.555): a phone that listens in or for another network is refused.
- **No real phone and no radio**: UERANSIM has no PC5. The tests play the phone. The sign-in with GBA uses the code that the `akma-af`
  tests run, but wasn't run on PC3a.
- One instance, as TS 23.304 V19.6.0 4.3.2.1 assumes: a second one with the same state would see the other's entries only after a restart.
