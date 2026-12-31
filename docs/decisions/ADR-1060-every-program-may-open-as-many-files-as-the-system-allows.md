## ADR-1060: Every program may open as many files as the system allows

**Date:** 2026-12-31. **Status:** Accepted. After the second stop of the load run of v0.5.0.

**Context.** The run stopped again, this time with its cause in the log (ADR-1054): "Out of memory", which libcurl also says when a program has no open files left. The CHF had 1,024, the usual limit from Docker and systemd. 97 of 84,955 requests failed.

- The load tool holds 8 Diameter connections. Each has 32 lanes (`diameter_lanes_per_connection`, ADR-0974), and each lane keeps connections of its own to the product catalogue and to the balance system. Each kept connection needs a socket and an event descriptor. That alone comes to 1,024.
- The first stop, at the same place of the run, very probably had this cause too, and not a broken connection.
- The limit is this low only for programs that use `select()`, which can't handle a file number above 1,023. The system allows more on request: 524,288 in Docker. None of our programs uses `select()`.

**Decision:**

- **Every program raises its limit when it starts** to the most that the system allows it, up to 1,048,576, and logs it (`nf_config::raise_open_files_limit`). It is in the reading of the settings, with which every program starts.
- The error text of the SBI client says "Out of memory or open files".
- The CHF logs why `subscriber-management` gave no usable answer; 43 of the 97 failures had no reason in the log.

**Rejected alternatives.**

- *`ulimits` in the Compose file only.* Kubernetes and a program started by hand would keep the low limit.
- *Lanes that share their connections.* They would wait for each other, which ADR-0974 removed.

**Limits.**

- Nothing refuses a peer when the files are used up at the higher limit, and no measured value shows how many are open.
- A database or another program that is not ours keeps its own limit.

**Verified:** `ChfDiameterLanes.EveryLaneOfEightPeersCanWorkAtTheSameTime`: the CHF and the balance system start with a limit of 256, 8 peers begin 256 calls at once, one for each lane, and end them. All are served, no money stays held and the balance is right to the cent. The CHF had 1,270 files open, more than the 1,024 of the load run. The program before this change fails the test with "Out of memory", as in the load run.
