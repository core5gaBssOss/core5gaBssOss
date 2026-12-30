## ADR-0969: From v0.5.0 the test cases and the CDRs are spread equally over all customers

**Date:** 2026-12-29. **Status:** Accepted; the traffic for it is to be built for v0.5.0.

**Context.** The v0.4.0 run has 80,000 consumer and 20,000 enterprise customers on nine bundles of unequal size, and its product cases stand beside it with one charge for each customer.
The user does not want that again: the cases are to cover all 100,000 customers, half consumer and half enterprise, and the CDRs are to be divided equally, whatever their number.

**Decision:** Every customer of the main run belongs to one test case. All cases have the same number of consumers, of enterprise customers and of CDRs. The plan is 125 cases for v0.5.0; the number grows with each release.

| Final CDRs in all | Customers for each case | CDRs for each case and segment | CDRs for each customer |
|---|---|---|---|
| 2,000,000 | 400 consumer, 400 enterprise | 8,000 | 20 |
| 5,000,000 | 400 consumer, 400 enterprise | 20,000 | 50 |
| 10,000,000 | 400 consumer, 400 enterprise | 40,000 | 100 |
| 20,000,000 | 400 consumer, 400 enterprise | 80,000 | 200 |

- 125 cases divide 100,000 customers and each of these totals without a remainder. 107 exist; 18 are to be added, among them 2G and 3G calls, the three speed steps, the company hierarchy, analytics and a pass with one fixed price for the day.
- Counted are the CDR rows in Doris, as in every run so far, so releases can be compared. A session writes several rows and a message one, so equal rows are not equal sessions: every customer finishes at least one session or event, and a case with long calls gets a larger grant for each request.
- With another number of cases the counts of two cases differ by one at most. The checks fail when a case has more or fewer.
- `docs/RELEASE_TEST_PLAN.md` has the rule and one table for each release. It is not static (user-directed): what a release adds brings its cases before the tag, and a release has never fewer cases than the one before.
- Diagrams and presentations show the customers and CDRs of all runs since the first release (user-directed); the register is in the same file. A run counts once it has ended.
- The run reports customers, CDRs, charges and wrong charges for each case and segment.

**Rejected alternatives.**

- *The same number of finished sessions in place of rows.* In the v0.4.0 pilots 39 of 100 rows were final records, so 2 million finished sessions would be about 5 million rows: a run more than twice as long, and not comparable with the earlier ones.
- *107 cases as they are.* 467 or 468 customers in each work too, but the 18 missing cases are products or services that the main traffic had and the product round does not.

**Limits.** Equal shares are for coverage; they are not the mix of a real network, where data and SMS outnumber the rest. The radio side stays simulated: 250 phones at once, so most cases reach the CHF as the network functions' requests, not from a phone.

**Verified.** `test_product_round.py` fails when the table of cases differs from the cases, or a later release has fewer. The equal traffic itself is not built yet. The v0.4.0 run keeps its own mix.

**Update 2026-12-30.** The equal traffic is built: `scripts/e2e-voice/equal_plan.py` makes the plan and `equal_traffic.py` sends and checks it.
In containers, with the real CHF, product catalogue, balances and Doris (`scripts/test/equal-traffic-in-containers.sh`): all 135 cases for consumers and for enterprise customers, 4 customers and 84 CDRs each, together 1,080 customers and 22,680 CDRs.
0 charges and 0 balances were wrong. Not tried yet: 100,000 customers.
