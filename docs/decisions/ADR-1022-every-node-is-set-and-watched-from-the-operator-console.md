## ADR-1022: Every node is set and watched from the operator console

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: all nodes in the GUI, a central dashboard, the database settings of each node, in v0.5.0). Not built yet.

**Context.** Checked in the code on 2026-12-30:

- 65 components have a settings file and a schema, and 47 can be changed in the console when it runs on the host. In Compose the console offers only the product catalogue.
- In `make lab-up` the nodes read `deploy/docker/lab/config`, but the console writes to `config`, which is mounted read-only there. A change did not reach a node.
- After a change someone must restart the node by hand, and the console does not say which node still runs with old settings.
- No screen shows which nodes run. 27 components have database settings, spread over their long forms.

**Decision:**

1. **All nodes.** Each component can be changed, except the example `hello-nf`. The lawful interception nodes appear only for operators with a right of their own (`li_config:read`, `li_config:change`). What decides who may use the console is locked in the console's own settings.
2. **The right file.** The console writes the file that the node reads, in the host, Compose and lab layout. An environment variable that wins over a setting is shown next to it.
3. **Restart.** A node notices that its file has changed only when an operator asks for the restart: it then stops in order and its supervisor starts it with the new file. The request needs a second person, like a change.
4. **Dashboard.** The console asks every node's metrics address every few seconds and shows: running or not, since when, requests and errors, its registration at the NRF, whether its settings are newer than its start, and its databases.
5. **Databases.** One screen shows the database settings of all nodes, node by node: address, pool, mode, user. It tests whether each database answers. A node that keeps its data in memory says so. Passwords are never shown.

**Rejected.**

- Grafana as the dashboard: it does not know the settings, the versions or the approvals, and its licence is AGPL.
- The console with access to the Docker socket or the Kubernetes API to restart nodes: whoever breaks into the console would own the machine.

**Limits.**

- In Helm the settings are ConfigMaps: the console cannot write them. There it shows the settings and the state only.
