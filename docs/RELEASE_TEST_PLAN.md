# Test plan of each release

This plan grows with every release. It is the plan for the run on the test machine (TESTMASTER) and mandatory for all future releases
(user-directed, 2026-12-29; [ADR-0968](decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md), [ADR-0969](decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)).

## The rule

1. **Every new capability brings its cases.** What a release adds and can be sold or charged gets a product in the README and at least one case here, before the tag. A release has never fewer cases than the one before.
2. **100,000 customers, 50,000 consumer and 50,000 enterprise**, each in one test case. All cases have the same number of customers of both segments.
3. **The CDRs are divided equally** over the cases, whatever their total: 2, 5, 10 or 20 million.
4. **2 million CDRs with every case before the tag.** Then, if there is time before the next release, 8 million more.
5. **One table for each release** in this file. The tables of earlier releases stay, so releases can be compared.
6. A case that cannot run is named in the release notes with the reason. A wrong charge, balance or bill stops the release.

The shares follow from the number of cases, so they are worked out again for each release: customers for each case and segment = 50,000 / cases, CDRs for each case and
segment = total / (2 x cases). When that leaves a remainder, two cases differ by one at most.

## The steps for a release

1. List what the release adds (CHANGELOG, new ADRs) and write a case for each: `CASES` in `scripts/e2e-voice/product_round.py`, with a charge worked out by hand.
2. Add the product to the README and the table of the release here.
3. Run the cases small (`scripts/test/products-in-containers.sh`), then on the test machine by [`RUN.md`](../scripts/e2e-voice/RUN.md).
4. Write the results into the table: customers, CDRs and wrong charges for each case and segment.

## Cases by release

| Release | Cases | Customers | Consumer / enterprise | CDRs | State |
|---|---|---|---|---|---|
| v0.4.0 | 107 | 121,400 | 90,700 / 30,700 | 2,000,000 in the main run, 21,400 in the cases | running |
| v0.5.0 | 125 planned, more if the release adds more | 100,000 | 50,000 / 50,000 | 2,000,000, then 10,000,000 | planned |

v0.4.0 began before the rule: its main run has nine products for 80,000 consumer and 20,000 enterprise customers, and the cases have customers of their own.

### v0.4.0

| Product | Cases | Consumers | Enterprise customers |
|---|---|---|---|
| 24-hour pass | 4 | 400 | 400 |
| 1-hour pass | 2 | 200 | 200 |
| 7-day pass | 2 | 200 | 200 |
| Data 10 GB | 4 | 400 | 400 |
| Data 100 MB | 3 | 300 | 300 |
| price per data network | 5 | 500 | 500 |
| price per UPF | 3 | 300 | 300 |
| price per slice | 8 | 800 | 800 |
| two slices, one price | 3 | 300 | 300 |
| slice and data network | 4 | 400 | 400 |
| calls on a slice | 2 | 200 | 200 |
| price per access | 8 | 800 | 800 |
| roaming | 5 | 500 | 500 |
| calls | 8 | 800 | 800 |
| data, minutes and SMS as one | 4 | 400 | 400 |
| SMS 100 | 4 | 400 | 400 |
| MMS 100 | 4 | 400 | 400 |
| edge services | 3 | 300 | 300 |
| nearby discovery | 3 | 300 | 300 |
| API calls | 3 | 300 | 300 |
| 4G data | 5 | 500 | 500 |
| all services | 20 | 2000 | 2000 |
| **All** | **107** | **10,700** | **10,700** |

The [README](../README.md) has each case with its two prices.

### v0.5.0, planned

The 107 cases above, and at least these 18:

| New cases | Cases |
|---|---|
| 2G calls and 3G calls, by length | 4 |
| Speed steps of 100, 10 and 1 Mbps | 3 |
| Company hierarchy: limits of company, department and employee, each kept and each reached | 6 |
| Analytics as a product, by kind | 3 |
| Day pass with one fixed price, used a little and used fully | 2 |

| Total CDRs, with 125 cases | Customers for each case | CDRs for each case and segment |
|---|---|---|
| 2,000,000 | 400 consumer, 400 enterprise | 8,000 |
| 5,000,000 | 400 consumer, 400 enterprise | 20,000 |
| 10,000,000 | 400 consumer, 400 enterprise | 40,000 |
| 20,000,000 | 400 consumer, 400 enterprise | 80,000 |
