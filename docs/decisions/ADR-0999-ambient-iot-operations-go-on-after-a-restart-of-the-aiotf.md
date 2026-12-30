## ADR-0999: Ambient IoT operations go on after a restart of the AIOTF

**Date:** 2026-12-30. **Status:** Accepted. Goes into v0.5.0.

**Context.** Running inventories and commands were in memory (ADR-0981). A restart ended them, and the application waited
for a last report that never came.

**Decision:** The AIOTF keeps each running operation in Valkey (`redis_url`, `state_name`) and goes on with it at its next
start: what was asked, the sessions at the gNBs with their Correlation IDs and deadlines, which devices were found, which
have a command and have not answered, and what the application was not told yet.

- It is written before the gNB is asked and after each message. A crash in between can tell the application about a device
  twice; it loses no result that was written.
- **No key is kept.** The key of a device's command is asked of the ADM again when its answer comes, with the random numbers
  of the session, which are not secret.
- Deadlines are times of the day. An operation whose time ran out while the AIOTF was down ends at the start, and the
  application is told what is known.
- A gNB that is not in the settings any more has no session; when none is left, the application is told that it is the end.
- With an empty `redis_url` everything is as before.

**Limits.** What a gNB sends while the AIOTF is down is lost, since the AMF does not repeat it; such an operation ends at its
deadline. The whole operation is written each time, so a very large inventory writes much; no load test was made. The data
of a write command and the results are readable in Valkey, for the user `aiotf` only. One instance only: two would both go on
with the same operations.

**Rejected alternatives.** *Telling the application that the operation has failed:* the devices may have done the command
already, and a write or a disable would be repeated. *Keeping the keys, encrypted:* one more secret to manage, for something
that the ADM can give again.

**Verified:** 2026-12-30: `Aiotf.ARestartEndsNoOperation` ends the AIOTF while three devices have a command, starts it again, and
the application gets all three answers and the last report once; an inventory whose gNB says nothing ends at its deadline after a
restart. All 8 tests of `aiotf_tests` pass. The devices and the reader are the test's.
