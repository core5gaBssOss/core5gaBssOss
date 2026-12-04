## ADR-0667: SBI HTTP/2 server keeps at most one read outstanding per connection, so concurrent streams no longer drop the connection

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The E2E load run on mastermind-007 (2026-12-04) provisioned subscribers through
`POST /provisioning/v1/customerOrder`, 8 requests at a time. The provisioning server dropped its
HTTP/2 connection about every 95 requests:

- every in-flight stream failed together, in blocks of 8 consecutive orders;
- the client saw `RemoteProtocolError`, `EndOfStream` and `SSLError`;
- the server logged nothing;
- some orders completed server-side although the client got no response (989 completed against
  935 HTTP 201s in a 1,000-order batch).

The server is `libs/sbi-core/src/http2_server.cpp`, which every NF and BSS service uses.

The cause is in its `Connection`:

- **Read loop:** `do_read()` completes, then feeds nghttp2, then calls `do_write()`.
- **Write path:** `do_write()` ends in `do_read()` whenever the session still wants to read. That
  happens both when there is nothing to write and when a write completes.
- **The out-of-band write:** since ADR-0239, handlers run on the worker pool and submit their
  response back onto the strand with `do_write()`. That happens while the read loop's own
  `async_read_some` is still pending.

The second `do_read()` therefore starts a second concurrent `async_read_some` on the same
`ssl::stream`. ADR-0239 serialized writes against writes only, never reads against reads. Two
overlapping reads corrupt the TLS engine's state, and the connection fails on either side.

**Decision.** `Connection` keeps a `read_in_flight_` flag:

- `do_read()` returns at once when a read is already outstanding;
- the read completion handler clears the flag first.

The flag lives on the connection's strand, like `socket_op_in_flight_` and `write_pending_`. A
`do_write()` that ends while a read is pending now relies on that pending read, which is already
the one the session wants.

Nothing else changes:

- Concurrent read and write per connection stay allowed. That is ADR-0239's deliberate choice; the
  stronger read/write guard deadlocked.
- The TSan suppression for the asio/OpenSSL engine stays as it is.

**Rejected alternatives.**

- *Serialize reads and writes.* This is the guard ADR-0239 tried and reverted. A response queued
  behind a read that waits for the client's next frame deadlocks a one-request-at-a-time client.
- *Only call `do_read()` from the read completion handler.* This would need its own reasoning about
  when the session stops wanting to read after a write. The flag changes no existing path except
  the duplicate read.
- *Client-side retries.* The load-run client already retries, idempotently. That hides the drop
  but not the orders that complete with no response.

**Verified** (2026-12-04):

- **Standalone reproduction.** A server built from this repo's `http2_server.cpp` with one
  `POST /echo` route (2 ms handler) ran under `sbi_core::run_multi_threaded` on a 24-thread host.
  The client was `curl --http2 -Z --parallel-max 8` with mTLS, so every request was a stream of
  one connection.

  | Server | Requests, parallel streams | 201 | Failed | Connections |
  |---|---|---|---|---|
  | before | 2,000 at 8 (run 1) | 1,326 | 674 | 135 |
  | before | 2,000 at 8 (run 2) | 1,240 | 760 | 139 |
  | after | 2,000 at 8 | 2,000 | 0 | 1 |
  | after | 10,000 at 8 | 10,000 | 0 | 1 |
  | after | 10,000 at 64 | 10,000 | 0 | 1 |

  The "before" failures are curl `(55) SSL_read: SSL_ERROR_SYSCALL` and
  `SSL_write: SSL_ERROR_ZERO_RETURN`.
- **Regression test.** `SbiServerConcurrentStreams.OneConnectionCarriesAllStreamsWithoutDropping`
  (`tests/integration/test_sbi_server_concurrent_streams.cpp`) sends 2,000 POSTs, 8 streams at a
  time, multiplexed by libcurl on one HTTP/2 connection. It asserts:
  - every response is 201 over HTTP/2;
  - there are no failures;
  - there is exactly one connection.

  It was built standalone against the previous and the fixed `http2_server.cpp`, 3 runs each, with
  the NF worker count (24) and with 8 workers:
  - previous: failed 3 of 3 with each worker count (about 850 failures and 150 reconnects per
    24-worker run);
  - fixed: passed 3 of 3.

  With 4 workers the race did not show, so the test uses at least 8. CI is its first run inside the
  project build.
- **E2E.** Re-running the mastermind-007 provisioning batch at 8 concurrent orders with the fixed
  server is the end-to-end check. It has not been run yet.
