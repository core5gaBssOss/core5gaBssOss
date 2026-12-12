## ADR-0758: The SMF's PFCP sequence number wraps within its three octets

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved 2026-12-12: "Fix first, v0.3.3").

**Context.** The v0.3.1 qualification run (ADR-0744) kept 176 CDR/s until 2026-12-07 19:18:18Z,
then fell to a flat 10.6/s. TESTMASTER's tail analysis found the cause. That second, the SMF logged
its first PFCP Session Modification timeout of the run, and every modification after it timed out.
Meanwhile the UPF kept answering about 1,900 modifications a minute without errors. Successful
modifications (16,775,786) plus establishments (1,428) were exactly 16,777,214 = 2^24 - 2.

The code on main explains it:
- `PfcpPeer::allocate_sequence_number()` (`nfs/smf/src/pfcp_peer.cpp`) returned a 32-bit counter
  that never wrapped.
- The PFCP header carries a 3-octet Sequence Number (TS 29.244 V19.6.0 7.2.2.2/7.2.2.3).
  `pfcp_core::encode_header` writes the low 24 bits.
- The UPF copies that value into its response (6.4: "the Sequence Number in the PFCP header of the
  Response message shall be copied from the respective Request message").
- `send_request_and_await_response` waited for the full 32-bit value. From request 2^24 on, no
  response ever matched.

A second defect sat in the same code. Every response was stored in `pending_responses_`, whether or
not a request was waiting for it, and only a waiting caller removed it. A response arriving after
its caller gave up, or one matching nothing, stayed in the map for good. That made the map
unbounded, which breaks "Never repeat these" item 6.

**Decision.**
- `allocate_sequence_number()` hands out 1..0xFFFFFF and wraps back to 1, using a compare-and-swap
  loop on the atomic. TS 29.244 6.4 requires the number to be "unique for each outstanding Request
  message sourced from the same IP/UDP endpoint". 2^24 - 1 values far exceed what is ever
  outstanding (each request waits at most T1 x N1 = 6 s). 0 is skipped: TS 29.244 does not forbid
  it, but skipping costs nothing.
- `PfcpPeer` keeps a set of awaited sequence numbers. The receive thread keeps a response only if its
  number is awaited, and logs and drops it otherwise. A request clears any leftover entry under its
  number when it starts, and removes both entries when it returns. Once the numbers wrap, an old
  late answer can no longer pass for a new request's answer.
- `PfcpPeer(std::uint32_t first_sequence_number)` lets a test start just below the wrap. The
  default constructor starts at 1, as before.

**Disclosed.**
- *The UPF's own counter does not wrap either.* `next_pfcp_sequence_number` in `nfs/upf/src/main.cpp`
  (Session Report Requests) is also a 32-bit counter. The encoder keeps its low 24 bits, and the UPF
  sends those reports without waiting for a matched response, so nothing breaks. Making it wrap is
  left to a UPF PR (one NF per PR).
- *No PFCP request is retried after the wrap fix any differently.* T1 = 2 s and N1 = 3 are unchanged.
- *The 15M qualification of v0.3.1 is unaffected.* Its 15,000,000th CDR was written at
  2026-12-07 16:26:46Z, before the wrap.

**Rejected alternatives.**
- *Mask the awaited key to 24 bits and leave the counter alone.* Matching would work again, but the
  counter would still pass 2^24 and its numbers would repeat silently. Wrapping on purpose states the
  range in one place.
- *Run v0.3.2 as it is and disclose.* A 15M-CDR run uses roughly one PFCP modification per CDR, so it
  would end within about 1.8M requests of the wall. The ADR-0755 user-plane re-activations add more.
  The maintainer chose to fix first.

**Verified.** `tests/integration/test_smf_pfcp_sequence_wrap.cpp` (new target
`smf_pfcp_sequence_wrap_tests`):
- `SmfPfcpSequenceWrap.SequenceNumbersStayWithinThreeOctetsAndWrapToOne`
- `SmfPfcpSequenceWrap.RequestsAcrossTheWrapStillGetTheirResponses`: four Session Modification
  requests from 0xFFFFFE across the wrap, to a loopback stand-in UPF that copies the sequence number.
- `SmfPfcpSequenceWrap.AResponseNobodyAwaitsIsNotKept`

Run locally on 2026-12-12, built against the main checkout's `pfcp_core` and vcpkg libraries: 3/3
passed. With the old counter put back into the same build, the first two failed as expected. The
allocation test got 16777216 and 16777217 instead of 1 and 2. In the round-trip test, "request 2
with sequence number 16777216 got no response" and request 3 the same, after 12 s of T1 retries.
That is the v0.3.1 failure in miniature. CI runs the target, ASan/UBSan and TSan included.

CI, first run (2026-12-12): build 1,721/1,721 passed, these three included. TSan failed
`AResponseNobodyAwaitsIsNotKept` with a data race in `spdlog::logger::should_log`: the
`PfcpPeer` constructor started its receive thread and then made the process's first spdlog call,
which creates the default logger, while the thread was already logging the test's stray datagram.
The constructor now logs before it starts the thread. Reproduced locally with a g++ `-fsanitize=thread` build of the test:
before the change, the race report came in 8 of 8 runs of that test alone; after it, in 0 of 20
(and 0 of 8 runs of all three tests). The race could only bite a process whose first
log line comes from `PfcpPeer`, which the SMF binary never is.
