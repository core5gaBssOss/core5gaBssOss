## ADR-1022: Every node is set and watched from the operator console

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: all nodes in the GUI, a central dashboard, the databases of each node, in v0.5.0; nothing in files but IP addresses and initial configurations; no single point of failure).

**Context.** Checked in the code on 2026-12-30:

- 65 components had a settings file and a schema. The console could change 47 on the host, but in Compose only the product catalogue.
- In `make lab-up` the nodes read `deploy/docker/lab/config`, but the console wrote to `config`, which is mounted read-only there. A change did not reach a node.
- No screen showed which nodes run, which one still has old settings, or whether its databases answer.

**Decision:**

1. **Settings in one distributed place.** A new service, `bss/node-config`, keeps them in an etcd cluster (Apache-2.0) of three members. The service has no state, and two instances run. One member and one instance can fail. Each node has a key space of its own, encrypted with AES-256-GCM.
2. **A node's file** has its addresses and its initial settings; its environment variables count as initial settings too. The node gives them to the service when it starts, and runs with what comes back: the initial settings with the operators' changes. So a new release brings new settings and keeps the changes. The node's own addresses stay as its file has them.
3. **Rights.** The certificate of a node opens only its own settings. Only the console reads and changes those of others. The etcd cluster has a certificate authority of its own, so no network function gets a connection. Only Patroni does, which changes over the PostgreSQL servers (ADR-1023).
4. **All nodes** are in the console. The lawful interception nodes are visible only with rights of their own (`li_config:read` and so on), with their own second person. What decides who may use the console is locked there.
5. **Dashboard.** Every node reports each ten seconds: since when it runs, with which version of the settings, how many requests it answered, refused and failed, and whether each of its databases answers it. A node that is silent for 35 seconds counts as lost.
6. **Databases.** Each node shows its databases: kind, address, name, user. An operator can change them and enter a new password. A password is never shown.
7. **Restart.** An operator asks for it and a second person approves. The instances stop in order, one after the other: the next one only when the one before is back. The supervisor (Compose, Kubernetes) starts them again.

Without the address of the service (`node_config_base_url`) a program runs with its file alone, as the tests do.

**Rejected.**

- The console writes the files of the nodes: that is against the rule on files, and one file on one machine is a single point of failure.
- One PostgreSQL database for the settings: it needs a switchover of its own, while etcd elects a new leader by itself.
- MongoDB: its licence (SSPL) is not an open-source licence of the OSI, which this project needs.
- A node that goes on with its initial settings when the service does not answer: it would undo the operators' changes without a word. It tries for a minute, then ends, and its supervisor starts it again.
- Grafana as the dashboard: it does not know settings, versions or approvals, and its licence is AGPL.
- The console with access to the Docker socket or the Kubernetes API: whoever breaks into the console would own the machines.

**Limits.**

- A change takes effect with a restart. No node reads its settings again while it runs.
- With two of three etcd members lost, nodes go on running, but none can start and nothing can be changed.
- On a host without a supervisor, a node that is told to restart stops and stays stopped.
- Values that only an environment variable sets (such as `CAPIF_ENABLED`) cannot be changed; the dashboard names them.
- Some nodes still write files while they run: the charging journal of the CHF, and the charging spools of the SMSF, the MMSC and the 5G DDNMF. Certificates and keys are files too.
- Another database must already have the data: the console changes the address, it moves nothing.
- No run in Kubernetes: the chart was rendered, not installed. The console's own chart still has no settings file.

**Verified.** 2026-12-30:

- `scripts/test/node-config-cluster.py` with the real programs, 18 checks: with one etcd member and one service instance killed, a setting was changed and the NRF restarted with it at once; with two members down, changes were refused and the NRF went on running.
- `NodeConfig`, `NodeAgent`, `Databases` (12 tests) and `Console` (6 tests: the console against the service).
- `gui/web/scripts/render_smoke.py`: the screens in a browser.
- The etcd cluster of the Compose file started as user 10001 without capabilities.
