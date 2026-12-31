## ADR-1048: A price can ask for any parameter of a PFCP message

**Date:** 2026-12-31. **Status:** Accepted: part of the user's rule of 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** ADR-1044, ADR-1046 and ADR-1047 reach HTTP operations, NGAP and SIP. What the user plane measures (volumes, durations, packets, quality) and what it is told to do is in PFCP (TS 29.244), between the SMF and its UPFs.

**Decision:** The SMF takes rules of `told_parameters` for the PFCP messages between it and a UPF.

| Member of a rule | For PFCP |
|---|---|
| `operation` | `PFCP Session-Report-Request`: the message's name in Table 7.3-1, with a hyphen for each space |
| `parameter` | `message:/Usage-Report-Session-Report-Request/Volume-Measurement/total`: the names of Table 8.1.2-1, group by group |
| `subject` | as in ADR-1044, or `ue`: the customer of the session |

- **The names** of all 25 messages and 400 information elements come from the tables of TS 29.244 V19.6.0 by `tools/pfcp/gen_names.py`, none by hand. A misspelt one is refused when the rule is set.
- **Values:** volumes in octets, packets, rates in kbit/s, seconds, identifiers and causes are numbers; addresses, tunnels and slices have their parts; a network instance or application is text. Everything else is hexadecimal.
- **Who it is** comes from the SMF's own SEID of the session. The set-up comes before the session has a customer, so it waits for that; at most 1,000 messages wait, then the oldest goes.
- A request is told together with its answer, so one that no UPF answered says nothing.
- Without a rule for a message it is not looked at.

**Not done:**
- That an element belongs to the message or group of the rule is not checked: such a rule is taken and never says anything.
- Of several elements with one name in a message, such as usage reports of several rating groups, only the first counts.
- Messages that go through another SMF (N38, N16a), and the SMF's answers to a UPF's reports, are not looked at.
- An uplink classifier's own session has no customer here.
- NAS is ADR-1050.

**Rejected alternatives.** *At the UPF*: it does not know the customer. *Only the usage*: the CHF has it already; the rule says any parameter.

**Verified:** `PfcpJson.*` in `test_pfcp_core.cpp`; `SmfToldMessages.ThePriceLearnsWhatTheUserPlaneSays` (`test_smf_no_grant.cpp`): a real SMF, NRF and PCF with a scripted UPF and CHF, of which the CHF gets the reported octets, the first quota and the UPF's cause, 31 December 2026. Not tried: a price in the real CHF for it, and the load.
