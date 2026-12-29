## ADR-0969: From v0.5.0 the test cases and the CDRs are spread equally over all customers

**Date:** 2026-12-29. **Status:** Accepted; the traffic for it is to be built for v0.5.0.

**Context.** The v0.4.0 run has 80,000 consumer and 20,000 enterprise customers on nine bundles of unequal size, and its product cases stand beside it with one charge for each customer.
The user does not want that again: the cases are to cover all 100,000 customers, half consumer and half enterprise, and the CDRs are to be divided equally, whatever their number.

**Decision:** Every customer of the main run belongs to one test case. All cases have the same number of consumers, of enterprise customers and of CDRs. The plan is 125 cases.

| Final CDRs in all | Customers for each case | CDRs for each case and segment | CDRs for each customer |
|---|---|---|---|
| 2,000,000 | 400 consumer, 400 enterprise | 8,000 | 20 |
| 5,000,000 | 400 consumer, 400 enterprise | 20,000 | 50 |
| 10,000,000 | 400 consumer, 400 enterprise | 40,000 | 100 |
| 20,000,000 | 400 consumer, 400 enterprise | 80,000 | 200 |

- 125 cases divide 100,000 customers and each of these totals without a remainder. 107 exist; 18 are to be added, among them 2G and 3G calls, the three speed steps, the company hierarchy, analytics and a pass with one fixed price for the day.
- Counted is the final CDR of a session or event. A long session writes more records, so the rows in Doris are more than the total.
- With another number of cases the counts of two cases differ by one at most. The checks fail when a case has more or fewer.
- The run reports customers, CDRs, charges and wrong charges for each case and segment.

**Rejected alternatives.**

- *The same number of requests in place of CDRs.* A call of an hour needs sixty requests, an SMS one: calls would have a few customers' worth of charges only.
- *107 cases as they are.* 467 or 468 customers in each work too, but the 18 missing cases are products or services that the main traffic had and the product round does not.

**Limits.** Equal shares are for coverage; they are not the mix of a real network, where data and SMS outnumber the rest. The radio side stays simulated: 250 phones at once, so most cases reach the CHF as the network functions' requests, not from a phone.

**Verified.** Nothing yet: this is the plan for v0.5.0. The v0.4.0 run keeps its own mix.
