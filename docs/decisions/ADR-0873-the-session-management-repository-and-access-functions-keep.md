## ADR-0873: The session management, repository and access functions keep their state over a restart

**Date:** 2026-12-23. **Status:** Accepted. Closes gap OPS-02 of ADR-0860. Builds on ADR-0872.

**Context.** The SMF, the NRF and most of the AMF kept their state in memory. A restart of the SMF ended every PDU session
and left the charging sessions open at the CHF. The UPF sent each usage report once: with the SMF away it was lost, and so
was the money. The user set the limit: the service is back within 60 seconds.

**Decision.**

- SMF and NRF settings `redis_url`, `redis_mode`, `redis_pool_size` and `state_name`. With a `redis_url` the state is kept
  in Valkey; the compose lab and the Helm charts set it. Empty, as in `config/`, keeps it in memory as before.
- The SMF keeps its sessions, N4 sessions, addresses, event subscriptions and open charging sessions. The NRF keeps the
  profiles and subscriptions. The AMF keeps its UE contexts and subscriptions (`keep_ue_contexts`, on).
- While Valkey is away the functions go on, and write the changes when it is back.
- An SMF that starts again asks the UPF to keep its sessions (TS 29.244 6.2.6, Session Retention Information), and the UPF
  says which it still has. Traffic does not stop. A session the UPF no longer has is released and set up again (ADR-0872).
- The UPF repeats a usage report until it is answered (TS 29.244 6.4): settings `report_retry_seconds` (3) and
  `report_retries` (20). The SMF stores a report before it acknowledges it, and sends one the CHF did not get again after a
  restart with the same invocation number, so nothing is lost or charged twice.
- The AMF keeps the stored downlink NAS COUNT 32 ahead of the used one. Killed, it goes on above every COUNT it used. Before,
  the phone dropped its messages as replays (TS 24.501 4.4.3.2), and a session could not be released for two minutes.
- The AMF serves a REGISTRATION REQUEST on a connection that the phone already has (TS 24.501 5.5.1.2.8). Before, it
  ignored it, for example after a SERVICE REJECT, until the phone's timers ended.
- A SERVICE REQUEST that cannot be verified gets a SERVICE REJECT with cause #9 (TS 24.501 4.4.4.3), not silence.
- SERVICE ACCEPT and REGISTRATION ACCEPT name the PDU sessions the AMF has, and sessions the phone no longer has are
  released (TS 24.501 5.5.1.3.4, 5.6.1.4). Before, the phone's own list came back, and it kept sessions that were gone.
- AMF setting `default_dnn`, for a session request without a data network (TS 23.501 5.6.1). Before, it was dropped.
- Valkey writes to disk every second (compose). In Helm the operator brings the Valkey.
- The Helm charts of AMF, SMF and NRF stop the old pod before they start the new one.

**Not done (disclosed).**

- What a UPF counted since its last report is lost when the UPF itself dies. Its sessions are set up again, not restored.
- A crash between the CHF's Create answer and its storage leaves a charging session open at the CHF.
- A crash in the middle of a release charges the last reported usage. A Release that the CHF did not take is not repeated.
- With `usage_reporting_mode` other than `cumulative`, the charging Update at the end of a service data flow is not
  repeated after a crash.
- A power failure can lose the last second of Valkey's writes.
- Valkey's files on disk are not encrypted. They hold what Valkey already had in memory, with the phones' KAMF. Use an
  encrypted volume.
- Two running functions with the same `state_name` damage each other's state. Nothing detects it.
- The lawful interception tasks of the AMF and SMF are not kept: the ADMF must send them again.
- The SMF needs a fixed N4 address. With a new one the UPF does not know it and the sessions are set up again.
- A phone that sends pending uplink data with a registration update on an open connection gets no user plane from that
  message; the Accept tells it so.
- Each change is written while the store is locked. The cost with many sessions was not measured (PERF-01).

**Effect on an existing network.** To switch it on: create the Valkey passwords (`scripts/gen-lab-pki.sh smf nrf`), restart
Valkey, set `redis_url`. Unlike before, the NRF then lists functions that registered before its restart, until their
heartbeat is overdue.

**Verified (2026-12-23).**

- `scripts/test/restarts-in-containers.sh` (last run): UERANSIM's phone and gNB, with ten pings a second. All programs are
  killed with SIGKILL. SMF away for 5 s: sessions back after 5.4 s, longest gap in the traffic 0.1 s. NRF: 0.4 s, gap
  0.1 s. AMF, with a new gNB: traffic after 4.2 s. The whole site with its Valkey: traffic after 8.6 s, in a new session.
- The same run: the UPF counted 5,556,184 octets, and the charging record has 5,556,184. The UPF sent five usage reports,
  and the SMF of before and after the restart took all five.
- `state_recovery_tests`: the stores, replay, retention and retransmission. `AmfRestart`,
  `AmfRegistrationUpdate.ARegistrationOnTheConnectionOfARejectedServiceRequestIsServed`.
- UERANSIM's gNB does not connect again by itself, so the test starts it again with the AMF.
- Not tried: thousands of sessions; a Valkey cluster; an operator's Kubernetes; a commercial phone or gNB; a restart of the
  CHF's databases; a power failure.

**Rejected alternative.** Asking the UPF, UDM and CHF for the lost state after a restart: they do not have all of it, such as
the phone's session ID and the charging invocation number.
