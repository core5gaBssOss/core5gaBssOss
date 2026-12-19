## ADR-0805: The UDM's MAP listener closes only after its accept thread is joined

**Date:** 2026-12-18. **Status:** Proposed.

**Context.** `udm::MapServer::~MapServer` closed its listening `ss7_core::SctpSocket` while its
accept thread was still blocked in `accept()`, and joined that thread afterwards. The close writes
the fd (`fd_ = -1`) while the accept thread reads it. That is a data race, and the fd number can
be reused under the blocked call. It is the same pattern ThreadSanitizer reported for the CHF's
CAP listener in train 3 (ADR-0786 update). The MAP listener is off by default
(`map_server_port: 0`), so no shutdown test exercised it.

**Decision:** the destructor wakes the blocked `accept()` with `SctpSocket::wake()`, joins the
accept thread, and only then closes the socket.

- `wake()` is `shutdown(2)` without closing and without writing the fd. It is added to
  libs/ss7-core by the commit that #206 also carries, cherry-picked unchanged; the two copies
  merge cleanly.
- A new test, `UdmShutdown.SigtermWithTheMapListenerOnExitsCleanly`, starts the UDM with the MAP
  listener on (`UDM_MAP_SERVER_PORT`), sends SIGTERM, and expects a prompt exit 0. Under TSan a
  race report makes the process exit 66.

**Rejected alternatives.**

- **Keep `close()` and make `fd_` atomic:** the read would no longer race, but closing an fd that
  another thread is blocked on still lets the number be reused under it.
- **Leave it, since the listener is off by default:** a lab or deployment that enables the MAP
  interface would carry the race.

**Verified** (2026-12-18, local TSan build: Debug, `5GC_ENABLE_TSAN`, `setarch -R`, `ctest -j1`).

- **Before the fix** (main's `map_server.cpp`): the new test failed 3 of 3 runs, each with a data
  race in `ss7_core::SctpSocket::close_if_open` (sctp_socket.cpp:93).
- **After the fix:** `ctest -R UdmShutdown` passed 2/2 in 3 of 3 runs, with no TSan report.
- **Not run here:** the full ctest suite, and a non-TSan run of the new test.
