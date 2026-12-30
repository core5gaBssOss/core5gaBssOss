## ADR-0984: Sensing (ISAC) waits for a 3GPP architecture

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** The user wants sensing with the 5G radio (Integrated Sensing and Communication) looked at for v0.5.0. Release 19
has TS 22.137 V19.1.0 with requirements. TS 23.501, 23.502, 23.288 and 38.413 of Release 19 do not name the service, and no
OpenAPI file does.

**Decision:** No sensing function, API or product is built. [`docs/ISAC_ANALYSIS.md`](../ISAC_ANALYSIS.md) compares each
requirement with what the core has, and says in which order we build once 3GPP has published stage 2 and the OpenAPI files.

**Rejected alternatives.** *A sensing function with an API of our own:* it would invent names that 3GPP will define otherwise, and
look like conformance. *Sensing under the location service (LMF, GMLC):* TS 22.137 4.2 expects it to work independently of
positioning, and those services are about a UE; an object has none.

**Limits.** Only the texts of Release 19 in our archive were searched. Work on later releases was not read.
