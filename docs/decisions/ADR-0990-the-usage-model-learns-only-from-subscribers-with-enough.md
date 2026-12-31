## ADR-0990: The usage model learns only from subscribers with enough history

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The NWDAF trains its usage model on a limited number of subscribers (ADR-0885). Subscribers with one or two windows of use took places among them, although the model needs a longer series and gets nothing from these.
In a database with many short-lived test customers the places were used up by them, and the count that decides whether there is enough to train on included them too.

**Decision:** the query for the training data, and the count before it, take only subscribers whose first and last window are far enough apart for at least one training example.

- The distance is the number of windows that the model looks back, less one, times the length of a window (`trainable_span`).
- The judgement of a subscriber is not changed: it takes everybody, as before.

**Rejected alternatives.**

- *A higher limit of subscribers.* It costs memory for series that teach nothing, and a larger load run fills it again.
- *Leaving short series out after they are read.* They would have taken the places already.

**Not done.**

- A subscriber with a long idle time between two short uses still takes a place: the idle time splits the series, and each part can be too short.

**Verified.** The conformance tests of the usage model (9 passed), among them one for the distance. 2026-12-30: `scripts/test/analytics-in-containers.sh` on a database with the records of 34,090 earlier test customers, most of them short series: the model trained on 3,968 examples, only the phone with the burst was reported, and its session was held to 3,845 kbit/s of 4,000 until the limit ended. One run.
