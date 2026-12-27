## ADR-0927: The EES registers edge application servers and is charged for it on N49

**Date:** 2026-12-27. **Status:** Accepted. Reference point N49, step 8 of the N1 to N100 program.
Builds on ADR-0897 (charging of API calls on N44), whose way of sending events it uses.

**Context.** N49 is between the Edge Enabler Server (EES) and the CHF. The CHF accepted edge charging, but there was no EES.

**The procedures.** TS 32.257 V19.0.0 5.2.4.2.2 (registration of an edge application server, EAS) and 5.2.4.2.3 (discovery), each as IEC and
as PEC, with the charging information of table 6.3.1.1.2-1. What is charged: TS 29.558 V19.8.0 5.2.2 (`TS29558_Eees_EASRegistration.yaml`)
and TS 24.558 V19.5.0 5.3.2.2 (`TS24558_Eees_EASDiscovery.yaml`, request-discovery).

**Decision.**

- **A new function, `nfs/ees`.** Application servers register, renew, change and remove themselves; a phone asks which of them it can use.
  The registrations are in Valkey, and one that isn't renewed in time is gone.
- **The provider of the server pays**, for the registration and for each server that a phone is shown. TS 32.257 5.2.4.1.1 calls both
  services "provided by ECSP to ASP". The account is `provId` of the server, or who registered it.
- **IEC: nothing without the CHF's consent.** A server whose provider's account is empty can't register and isn't shown to phones. PEC,
  the default, answers first and reports afterwards.
- **A filter the EES can't apply is refused** and named in the answer, because an answer without it would be wrong. These are application
  groups, schedules, geographical areas and bundles.
- Only who registered a server can read, change or remove it. `providers` says which callers may act for which provider.
- At the NRF the EES is an `AF`: TS 29.510 has no type for it. On the bill it is "Edge services".

TS 32.257 has no subscriber identifier in its tables. The CHF needs an account, so the request carries the provider there too, as the NEF
does with the application function (ADR-0897).

The Helm script for the lab certificates did not give the UCMF and the CBCF their Valkey passwords. It does now, for the EES as well.

**Verified** on 2026-12-27.

- `EesDiscovery.*`, `EesRegistration.*`, `EesCharging.*`: the filters, the profile, the charging information and the settings.
- `Ees.*`: real NRF, CHF and EES with a scripted balance. Each test ends on the money: registration and discovery, a provider without
  credit, reporting afterwards, a restart, a registration that runs out, and callers that may not.

**Not done (disclosed).**

- **Two of the 19 APIs of an EES** (TS 23.558 table 6.7.2-2). No registration of the phone's client, no subscription to changes, no move of
  an application to another server (ACR), no UE location or QoS for servers; so these aren't charged either.
- **No Edge Configuration Server**, so a phone has to know the EES. No real edge client was tried, and a phone needs a token of the NRF:
  the sign-in of TS 33.558 isn't built.
- The phone's place counts only when its request has it. Schedules, KPIs and geographical areas of a server are kept but not looked at.
- Charging of the edge infrastructure's use and of server deployment (TS 32.257 5.2.2 and 5.2.3) isn't built: an EES doesn't do that.
- Events that wait for the CHF are lost when the EES stops, as at the NEF.
