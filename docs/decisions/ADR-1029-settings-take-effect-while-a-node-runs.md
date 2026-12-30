## ADR-1029: Settings take effect while a node runs

**Date:** 2026-12-30. **Status:** Accepted (point 9 of ADR-1024). First step: the way, and four settings of every node.

**Context.** With ADR-1022 an operator changes the settings of a node in the console, but each change waits for a restart, and a restart ends what the node does at that moment.

**Decision:**

- **How a node hears of it.** A node reports every ten seconds and says which version of its settings it has seen. When there is a newer one, the node-config service answers with it.
- **What it takes.** A program registers the settings that it can take at any time, with the code that takes them (`nf_config::on_change`). Settings that belong together are taken together. The code can refuse a value; then nothing has changed, and the old value runs on. A node that refuses a value would not start with it either, so it cannot be restarted until an operator has corrected it.
- **What it cannot take** waits for a restart, as before. The node names these settings, and what it refused and why. The console shows both, and which settings of a node need no restart. A node counts as having the new version only when nothing waits.
- **Every node with an SBI server** takes four settings now: `max_tps` and `tps_burst` (the most requests in a second; more get 503), `sbi_alternatives` (the instances that take over from each other) and `scp_base_url`. The first two were known to the programs, but in no settings file and on no screen; now they are, with 0 for "no limit".

- **The SEPP** takes `partner_requests_per_second` and, for each partner, `allowed_services`: a service is closed to a partner at once. Other changes of its partners need a restart, and it says so.
- **The PCF** takes the tables `dnn_policy_decisions`, `default_session_ambr`, `media_component_policies` and `policy_counter_actions`, all four or none. A session has the policy it was given until the PCF decides on it again.
- **The EIR** takes its `equipment_lists`: a stolen phone is blocked at its next check, without a restart.

**Rejected alternatives.**

- *The service calls the node.* Each node would need a route for it, and the service a way to every node. The report goes the right way already.
- *A node restarts itself for each change.* It would end calls and sessions for a changed number.
- *All settings at once.* Most of them are read once at the start, into objects that others hold. Each needs its own look, NF by NF.

**Limits.**

- All other settings still need a restart. The next ones: slices, analytics and traffic influence of the PCF, and limits, which operators change most.
- A change reaches the copies of a node within ten seconds, but not at the same moment.
- After a change of `sbi_alternatives` a node asks the first instance of each group again.
- The nodes of the lawful interception delivery (`li-mdf`, `li-mdf3`) have no SBI server and take none of the four.

