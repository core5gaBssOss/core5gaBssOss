## ADR-1030: One command installs the core in Kubernetes with its databases

**Date:** 2026-12-30. **Status:** Accepted (point 11 of ADR-1024), first step.

**Context.** There is a chart for each node, but only two were ever run in a cluster (ADR-0763). No chart brought the databases, nothing said when a node is ready, and the order of installation was in no script.

**Decision:**

- **`scripts/helm/install.sh`** makes the lab certificates and installs the settings store with its etcd, the databases, then the nodes, and waits until all are ready. Run again, it brings an installation to its release.
- **The chart `databases`** has the same servers as Compose (ADR-1023), with the same scripts: a PostgreSQL pair that Patroni leads through the etcd of the settings store, a Valkey with its replica and three watchers, and a job that makes the schemas. The database image holds the schemas of its release.
- **Readiness.** A node gets requests when it listens. The probe opens the port and closes it; the server no longer calls that a failed TLS handshake.
- **Changed addresses.** A pod that starts again has another address. A Valkey server that starts waits until the watchers have decided who the primary is. When both were gone, the servers keep their roles, and the watchers start again and ask them by name.

**Rejected alternatives.**

- *Operators for PostgreSQL and Valkey.* They bring takeover rules of their own, to be tested beside those of Compose. A deployer with an operator leaves this chart out and gives its servers the same names.
- *One chart with all others inside.* Helm would order nothing in it, and a change of one node would be a new version of everything.

**Found by running it.** Each of these passed `helm lint` and the template checks:

- The schema job and the first start of PostgreSQL made the same databases at the same time; the start failed and began again.
- Both Valkey servers became a replica of the other one: a StatefulSet does not let a pod choose its host name.
- A Valkey server that was back within a second was a second primary beside the one that the watchers made. Its copy was lost to the pair. This was possible in Compose too, when a container got a new address.
- After the loss of both Valkey servers, no program found the primary for a minute.
- The NEF did not start without the CAPIF material, which was made only with the CAPIF.

**Limits.**

- Run in a cluster of one machine (kind) with test images made from the programs of the build, not yet with the release images, nor on several machines.
- 14 nodes: NRF, UDR, UDM, AUSF, NSSF, BSF, PCF, NEF, SCP, EIR, NSACF, UPF, SMF, AMF. The CHF, NWDAF and ADRF need Doris, the MFAF Kafka, the UDSF its Valkey Cluster, the LI function its own PostgreSQL: charts came with ADR-1031.
- No phone was registered in the cluster. N2, N3 and N4 from outside the cluster are not tried.
- Passwords and keys are Kubernetes Secrets, not in OpenBao (ADR-1025). The cluster has to encrypt its Secrets.
- The nodes run once each. When one is lost, its replacement starts; until then its service is not there.
- The pods of the test are deleted, which ends most programs in order. A machine that loses its power is not tried.

**Verified.** 2026-12-30, in a kind cluster (Kubernetes of kind 0.33.0) with one machine:

- `scripts/helm/install.sh` from nothing: 57 seconds, all pods ready, none started twice. The whole cluster used 1.7 GB of memory.
- `scripts/test/kubernetes.py`, 17 checks, three times in a row: a subscriber is read through UDM, UDR and PostgreSQL after the loss of the PostgreSQL primary; Valkey has one primary again 5 seconds after the loss of one server; the NRF knows every node 2 seconds after its own loss.
- `scripts/test/valkey-failover.sh` in Compose with the changed script: 10 of 10.

