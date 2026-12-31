## ADR-1062: An application server orders the quality of a phone's connection at the edge site

**Date:** 2026-12-31. **Status:** Accepted. Second part of step 5 of ADR-1032.

**Context.** A cloud game or a remote control at an edge site needs a connection with a known quality. The core gives it over the NEF (`AsSessionWithQoS`, TS 29.122), but an application server at an edge site speaks with its EES: `Eees_SessionWithQoS`, TS 29.558 V19.8.0 5.6.

**Decision:**

- The EES serves `/sessions` in `nfs/ees/src/qos_sessions.cpp`: order, read, change and end. It orders the quality at the NEF, with the same names of quality that the operator has set up there (`qosReference`).
- **A session exists only when the core has given it.** If the core refuses a change, what was given before stays.
- News of the core go on to the server that ordered it.
- When a server is not registered any more, its sessions end at the core too.
- **Charging** by TS 32.257 table 5.2.4.1.2-1: each order and each change, with the rating group `session_with_qos_rating_group`. The provider pays.

**Not done.**

- The phone is named by its IP address only. A phone by number or a group needs the EES to follow its data session (5.6.2.2.2 step 2a).
- `trafFilterInfo`, `maxbrUl` and `maxbrDl` are refused: `AsSessionWithQoS` has no attribute for a wished bit rate, the quality name decides.
- With `mode` IEC the CHF is asked and paid before the core. If the core then refuses, the money is not given back. An operator who does not want that uses PEC, which reports what was given.
- When the core ends a session, the server hears it, but the session stays here until the server ends it.

**Rejected alternative.** *To let the server speak with the NEF itself*: it would need a contract and an identity at the core, and the EES could not end its sessions with its registration.

**Verified:** `EesQos.WhatItCannotDoIsRefusedAndTheRestGoesToTheCore`; with the real EES, a real CHF and Valkey and a scripted NEF `Ees.AnApplicationServerOrdersTheQualityOfAConnection`. Not tried with a real PCF and a phone.
