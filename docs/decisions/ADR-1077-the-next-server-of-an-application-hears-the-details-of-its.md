## ADR-1077: The next server of an application hears the details of its move

**Date:** 2027-01-01. **Status:** Accepted. Third part of step 4 of ADR-1032.

**Context.** When an application moves to another server while it is used (ADR-1059), only the server it leaves heard of it. The next server did not know until when to expect the phone. A server in the cloud, where an application goes when no edge site has one, did not know which EES the phone had. Two services of TS 29.558 V19.8.0 are for that: `Eees_ACRParameterInformation` (5.13, TS 23.558 V19.10.0 8.8.3.9) and `Ecas_SelectedEES` (6A.2, TS 23.558 8.8.3.10).

**Decision:**

- **A phone can say until when it is expected** (`acrParams` when it starts a move). Both servers hear it with the news that the move begins. If the next server is at a partner site (`peer_ees`), the EES sends the details there, after the context of the phone.
- **The EES takes such details from a partner** at `/eees-acr-param/v1/send-acrparamsinfo`, and only from a partner with its own token. Its server hears them if it has subscribed to moves. The news name the phone when its context came before.
- **A server in the cloud is told** which EES the phone had, when a phone or a server sends the application there. The operator names these servers in the new setting `cloud_servers`: no message of the standard says that an address is one in the cloud.

**Charging.** TS 32.257 V19.0.0 names none for either service.

**Not done.**

- **`Eees_EELManagedACR` is deferred and not part of v0.6.0** (decided by the user, 2027-01-01). The EES would have to store the data of an application and copy it to the next site. TS 23.558 8.8.3.6.2.2 leaves that copying "up to implementation and outside the scope", and no API file has that copying. Applications move when the phone or the server starts it.
- A change of a move that runs (`acrModificationParams`) is refused, as before.
- The EES does not wait for the answer of the next server, which could refuse a planned move (TS 23.558 8.8.3.9 step 4).
- Without the ID of the application's client or of the next EES in the request of the phone, a partner site is not told. The log says so.
- What a partner site or a server in the cloud does not take is lost; there is no second try. A cancelled move to the cloud is not taken back: the API has no message for it.
- `Eecs_ACREvents` still waits for an ADAES (ADR-1045).

**Rejected alternative.** *To take every address that is not at an edge site for one in the cloud*: an address of an unknown edge site would look the same.

**Verified** (2027-01-01): `EesCloud.*`; with the real EES, a real CHF and Valkey, and a scripted partner site and cloud server: `Ees.TheNextServerHearsTheDetailsOfAMove` (who may send details, both directions, two servers at one site) and `Ees.TheServerInTheCloudHearsWhichEesAPhoneHad`. All 42 tests of `ees_tests` pass. Not tried with two real EESs, a real cloud server or a phone.
