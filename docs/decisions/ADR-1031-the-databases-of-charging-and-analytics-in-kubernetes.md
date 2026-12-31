## ADR-1031: The databases of charging and analytics in Kubernetes

**Date:** 2026-12-31. **Status:** Accepted (point 11 of ADR-1024), second step.

**Context.** ADR-1030 installs 14 nodes. The CHF, the analytics, the event functions, the UDSF and lawful interception need databases that had no chart.

**Decision:**

- **Four charts, with the servers of Compose:** `doris` (one server, and the job that makes its tables), `kafka` (three brokers), `valkey-cluster` (six servers) and `postgres-li`, the own database of lawful interception.
- **`scripts/helm/install.sh` installs them for the nodes that need them:** Doris for the CHF, NWDAF and ADRF; Kafka for the MFAF and DCCF; the Valkey Cluster for the UDSF; `postgres-li` for the LI administration.
- **The password of the LI database** is made at the installation and is in a Secret of its own, which only the LI administration and that database read.
- **The billing test runs in a cluster too:** `scripts/test/billing_checks.py kubernetes`.

**Rejected alternatives.**

- *Doris in the chart `databases`.* It needs more memory than all else together, and an installation without charging does not need it.
- *The operators of Doris and Kafka.* As in ADR-1030.

**Limits.**

- As in ADR-1030: one machine, test images made from the programs of the build, no phone.
- Doris is one server, as in Compose. While it starts again, the CHF keeps the records in its journal.
- `customer_products` of the CHF is off as shipped (ADR-0850). Then all customers pay the first price that fits. `docs/operations/kubernetes-installation.md` shows how to turn it on.
- Another password for the LI database is not taken over by a running installation.

**Verified.** 2026-12-31, in a kind cluster (0.33.0) of one machine, with the CHF, catalogue, balances, MFAF, DCCF, ADRF, NWDAF, UDSF, LI-ADMF, LI-MDF and ten nodes of the core:

- `scripts/helm/install.sh` from nothing: 3 min 49 s, 19 nodes ready, none started twice. The cluster used 6.5 GB of memory.
- `scripts/test/kubernetes.py`: 22 checks. Kafka goes on without one broker; the Valkey Cluster is whole 3 seconds after the loss of all six servers. Doris, killed, was back with its rows after 59 seconds; this check was corrected and run by itself after that run, because it had asked the old container.
- `scripts/test/billing_checks.py kubernetes`: all checks. Two customers with their own products, a changed price, repeated requests, records in Doris and bills, to the last decimal.
