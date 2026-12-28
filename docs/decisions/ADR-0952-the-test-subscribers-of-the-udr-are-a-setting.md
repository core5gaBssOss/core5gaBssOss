## ADR-0952: The test subscribers of the UDR are a setting

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** Each start of the UDR wrote the test data of ADR-0069, ADR-0383 and the later ADRs that add a resource: two test subscribers,
IMSI 999700000000001 and 999700000000002, and general test documents. In the pilot these are customers 1 and 2. The first restart of the UDR
gave them the test keys, sequence numbers and subscription data, and customer 1 could not register: "AUTN validation MAC mismatch". No setting
turned it off.

**Decision.**

1. The UDR writes the test data only when `test_data` is true (`UDR_TEST_DATA`). Without the setting it writes none.
2. `config/udr.json` has it on, because the tests and the lab's phones use the two test subscribers; so has the compose lab. The Helm chart has
   it off.
3. When it is on, the UDR logs a warning that names the two subscribers.
4. `scripts/e2e-voice/RUN.md` turns it off for the load run.

**Not done (disclosed).** With the setting on, a customer with one of the two numbers is still overwritten at each start, also in the compose lab. Turning it
off removes nothing: what an earlier start wrote stays, and those two customers have to be loaded again. The Group ID and routing ID tables have
no other way to be filled than this test data or SQL.

**Verified (2026-12-28).** `UdrOamProvisioningIntegration.AStartWithoutTestDataLeavesTheCustomersAsTheyAre` with real NRF and UDR processes and
PostgreSQL: a customer's keys stay over a start with the setting off, and the test subscriber is back after a start with it on.

**Rejected alternatives.** Write only rows that are missing: a restarted lab would keep the sequence numbers that the tests expect to be reset, and a
real network would still get two subscribers whose keys are public. Off in `config/udr.json`: every test and lab script that uses the two would need its own setting.
