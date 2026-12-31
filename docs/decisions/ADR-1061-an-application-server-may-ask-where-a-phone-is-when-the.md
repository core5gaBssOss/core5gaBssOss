## ADR-1061: An application server may ask where a phone is, when the operator allows its provider

**Date:** 2026-12-31. **Status:** Accepted. First part of step 5 of ADR-1032.

**Context.** An application server at an edge site often needs to know where its customer is: to choose content, or to prepare a move. `Eees_UELocation` (TS 29.558 V19.8.0 5.3) gives it that. The place of a person is sensitive, and nothing in this core checks yet whether the customer agrees.

**Decision:**

- The EES serves `/fetch` (where is it now) and `/subscriptions` (tell me when it moves) in `nfs/ees/src/places.cpp`. It asks the NEF, and follows a phone once for all who want to know.
- **Nobody may ask until the operator says so**: `location_providers` names the providers on the operator screen. It is empty at first. The caller also needs a registered server of that provider.
- A place is the cell of the phone (`userLocation`), as the NEF gives it.
- **Charging** by TS 32.257 table 5.2.4.1.2-1: each request, subscription and notification, with the rating group `location_rating_group`. The provider pays. A notification is always reported after it, as the table says.

**Not done.**

- *(Since ADR-1065 the NEF checks it.)* **The customer's consent is not checked** at the UDM (TS 29.558 5.3.2.2.3, TS 33.558 5.1.3). The text asks for it where the law or the operator does. An operator who needs it must leave `location_providers` empty until this is built.
- Groups of phones, coarser places than a cell (`gran`), a wished quality (`locQos`), periodic reports and predicted places are refused.
- A notification that is not taken is not repeated; the next move is told.

**Rejected alternative.** *To allow every registered server*: a provider would learn the place of any customer whose number it knows.

**Verified:** `EesPlaces.WhatItCannotDoIsRefused`; with the real program, a real CHF and Valkey and a scripted NEF `Ees.AnApplicationServerLearnsWhereAPhoneIs`: a provider that is not named gets 403, one that is named gets the cell and is told of a move, and five charges are right to the cent. Not tried with the real NEF and a phone.

**Correction (ADR-1064):** until then no report came from a real phone, because the UDM did not ask the AMF. The tests here use a scripted NEF.
