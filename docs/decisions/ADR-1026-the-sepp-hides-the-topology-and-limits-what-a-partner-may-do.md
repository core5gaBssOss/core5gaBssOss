## ADR-1026: The SEPP hides the topology and limits what a partner may do

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** TS 33.501 5.9.3.2 wants more of a SEPP than N32 itself. Four points were missing (ADR-0491): it "shall perform topology hiding by limiting the internal topology information visible to external parties", "shall implement rate-limiting functionalities", "shall reject messages received from the NF ... with JSON including "encBlockIndex"", and is the "single point of access and control to internal NFs". A partner saw the addresses of our NFs in callback URIs, in `Location` and in NF profiles.

**Decision:**

- **A hidden name** takes the place of each internal address on its way to a partner: `https://<name>.hidden.5gc.mnc001.mcc001.3gppnetwork.org/...`. The name is the address itself, encrypted with AES-256-SIV. The key `sepp/topology.key` is one that only the SEPPs of the PLMN have, and it is kept in OpenBao.
- **Internal** is an IP address, a name without a dot, a name in the domain of the own PLMN, and names in `internal_domains`. The names of partners and of outside applications stay as they are.
- **Where:** every JSON string that is a URI, also in the JSON part of a multipart message, and every header. An NF profile or service keeps no IP address and gets a hidden `fqdn`. The `Via` of the own SCPs is left out.
- **Back:** a request to a hidden name goes to the address in it. In a message from a partner, our own hidden names are addresses again before our NF sees them. A changed or invented name leads nowhere: 504.
- **`allowed_services`** of a partner lists the APIs that it may call; others get 403. Without the list all are open. Callbacks are open only at a hidden name, which we gave the partner.
- **`partner_requests_per_second`** counts everything on the N32 port for the partner of the certificate. Above it the answer is 429 with `NF_CONGESTION_RISK` (TS 29.500) and `Retry-After`.
- **`encBlockIndex`** as a key in the JSON of our own NF, however it is escaped: 400.

**Rejected alternatives.**

- A table of random names: lost with a restart, and each SEPP of the PLMN would need it.
- Only leaving out the addresses: the partner could not send its notifications.

**Limits.**

- `smfInfo`, `upfInfo` and similar parts of an NF profile are not changed, and neither are NF instance IDs, which partners need.
- An address inside a body that is not JSON (N1, N2) is not changed.
- Addresses longer than 100 characters become a name that leads nowhere.
- A changed key makes the names that partners have useless: open sessions of roaming phones would lose their callbacks. There is no second, older key.
- The limit is for each SEPP, not for all SEPPs of the PLMN together.
- Roaming intermediaries are still not built.

**Verified.** 2026-12-30: `SeppTopology.*` (8 unit tests), and `SeppEndToEnd.*` with two real SEPPs (6 tests): the partner gets no address, its callback arrives, a forged name and a closed service are refused, and the limit answers 429.
