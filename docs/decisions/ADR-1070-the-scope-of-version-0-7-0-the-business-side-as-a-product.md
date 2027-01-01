## ADR-1070: The scope of version 0.7.0: the business side as a product of its own

**Date:** 2027-01-01. **Status:** Accepted (user, 2027-01-01: all parts, with the answers below; parts 12 to 14 added by the user the same day). Nothing of it is built.

**The request** (user, 2027-01-01): "in version 0.7.0 - entire BSS areas needs improvements in Dashboard and Provisioning Screens / Customer on boarding etc. There should be a separate BSS areas (customer on boarding / provisioning / etc.) from GUI. This version should have TMFORUM APIs and SID completely covered along with proper integration with charging. This is a bit vague now. Please record it to concentrate it."

**Where we are** (counted in the sources on 2027-01-01, v0.5.0).

- **Screens.** The business work has two menu groups in the console of the network: products (6 entries) and customers (Onboarding, Company limits). There is no search for a customer, no page of a customer, no list of orders, bills, purses or agreements, and no top-up.
- **APIs.** Five TM Forum APIs are served, each in part. TM Forum has 88 numbered APIs and suites with a public repository.

| API | Served | Missing |
|---|---|---|
| TMF620 Product Catalog | offering, price, specification: read, create, delete; change of an offering | catalog, category, import and export, change of price and specification, events |
| TMF632 Party | individual, organization: read, create | change, delete, events |
| TMF640 Service Activation | service: all; hub | monitor |
| TMF651 Agreement | agreement: read, create | change, delete, agreement specification, events |
| TMF654 Prepay Balance | bucket, top-up, adjust, reserve, accumulated balance, in part | transfer, cancel, lists, events |

- **Orders, bills and use** have our own API or tables only: `customerOrder` and `customerChange` of `provisioning`, `customer_bill` and `applied_customer_billing_rate` of the bill run in `balance-management`.
- **Data model.** The tables follow SID names for party, product, agreement, balance and billing rate. Order, service, resource inventory, payment, appointment, ticket and partner settlement have no SID model.

**Scope.**

| # | Part | What it gives |
|---|---|---|
| 1 | **Business console** | An application of its own for shops, care, product managers, billing and partners: own address, menu, dashboard and roles. Same brand and sign-in as the network console. A shop worker cannot reach a network setting, because the server behind it has no route to one |
| 2 | **Business dashboard** | Customers, sales, orders that hang, revenue, top products, balances that run out, bills and failed payments, by segment |
| 3 | **Customer page** | Search by name, number, SIM or company. One page with products, balance, included amounts, use, charges and why, bills, orders, tickets, and each action. Each bill with its details as a PDF, on the screen and over the API (user) |
| 4 | **Onboarding** | Guided in steps for a person and for a company: identity, address, agreement, credit, product, number and SIM or eSIM, payment, order. Many SIMs of a company from a file. Saved and continued later |
| 5 | **Orders and provisioning** | Order, service order and resource order with their states on the screen; where it hangs, retry, cancel, change, undo. Stock of numbers and SIMs |
| 6 | **Product life cycle** | Draft, test with a sample charge, approval, launch date, end of sale, moving customers. Fixes that a package with `renew` ends when its product is out of sale |
| 7 | **Charging together with the business** | One source for product and price; a sale counts for the next charge; use, balance, charge, bill and payment can be followed in both directions; top-up, refund, credit limit, dunning; currencies are compared; each charge has its SID entity |
| 8 | **Bills, payment, partners** | Bill cycles, bill on the screen, as PDF and over TMF678 (`customerBill`, with the PDF in `billDocument`), corrections, taxes; payment with an interface for a payment provider; settlement with roaming and product partners |
| 9 | **TM Forum APIs** | The families below, each from its file, with events, paging, filters and errors as written there |
| 10 | **SID** | A normalized model for all domains the APIs use, generated where possible, with an ERD for each domain and a table that leads from SID entity to API to table to charging field (`docs/CHARGING_MAPPING.md`) |
| 11 | **Test and manual** | 100,000 customers through the real order path; each README product sold on the screen and charged; a manual for each role |
| 12 | **Prepaid and postpaid customers** (user, 2027-01-01: "We need also to have provision for PREPAID and POSTPAID customers") | Both from the first screen to the last, see below |
| 13 | **Dashboards for the whole scope** (user, 2027-01-01: "All the Dashboard should be updated with new scope along with BSS and OSS. Also respective Diagram/Architecture/Deployments etc. in Github - Don't forget!!") | The business console has the BSS dashboard (part 2). The network console gets the OSS one: alarms, performance, capacity, service and resource inventory, orders in the network, changes, with the APIs of wave F. Every function, product, grade and API of this version is on a dashboard, and the system diagram of ADR-1069 has the new blocks |
| 14 | **Diagrams, architecture and deployment on GitHub** (same message) | In the same release: architecture, network, charging, BSS, OSS, security, data model (ERDs) and deployment diagrams, each with a phone copy and a view page; README (only added to), component status, Compose, Helm, installation and upgrade guides. A diagram shows what is built; what is planned is marked as planned. Copies of the release before stay |

**Prepaid and postpaid.** What exists in v0.5.0: the charging mode is chosen at onboarding; the CHF reserves and takes money of a prepaid customer, and puts the cost of a postpaid one on the bill (ADR-0850); a product for a time needs the balance of a prepaid customer only; the bill run makes the bills. What v0.7.0 adds:

| Step | Prepaid | Postpaid |
|---|---|---|
| Onboarding | First top-up, no credit check | Credit check, credit limit, bill day, address for the bill, way to pay, deposit if the check asks for it |
| Use | Only with money. Warning and stop as today | **Up to the credit limit.** Today nothing stops a postpaid customer: the CHF holds nothing and asks for no limit, except speed steps, an included amount and the limits of a shared balance |
| Money | Top-up on the screen, by voucher, by payment, automatic below an amount; an end date of the balance | Bill, due date, payment, reminder, restriction, suspension, and back after the payment |
| Screen | Balance, top-ups, what was taken | Open amount, credit left, bills with the PDF, payments |
| A company | Shared balance with limits (exists) | One bill for all lines, with a part for each department |
| Change of the mode | To postpaid: credit check, the rest of the balance becomes a credit on the first bill | To prepaid: a last bill first |

A change of the mode counts from the next session: the mode of a running one is pinned at its first charge. The credit limit is held in the same way as a balance, by a reservation before the grant, so that the rule "never more data than was granted" holds for both. Each of the README products is tested with both kinds. Since v0.5.0 the rounds on TESTMASTER mix them (ADR-1071).

**Grades of postpaid customers** (user, 2027-01-01: "Postpaid customers should have grades (Bronze, Silver, Gold, Platinum, VIPs) only VIP has unlimited. Rest of them has ranges (1 to 1000, 1000 to 2000 etc.) which configurable.")

| Grade | Credit limit in a bill cycle, as shipped |
|---|---|
| Bronze | 1 to 1,000 |
| Silver | above 1,000, to 2,000 |
| Gold | above 2,000, to 3,000 |
| Platinum | above 3,000, to 4,000 |
| VIP | unlimited |

Bronze and Silver are the user's figures; Gold and Platinum continue them and are a proposal.

- **Configurable:** names, order, ranges and currency of the grades are data, set on a screen of the business console with approval by a second person. Grades can be added. Ranges may not overlap or leave a gap; the screen refuses it. The upper end belongs to the grade.
- **The limit of a customer** is one amount inside the range of the grade. The grade comes from the credit check at onboarding, and an authorized person can change it, with a reason. An amount outside the range needs another grade.
- **Unlimited is a property of a grade,** and as shipped only VIP has it. The CHF still grants in portions and never more than it granted; only the limit in money is missing. A VIP has a warning amount instead, for care and against fraud, which stops nothing.
- **Changing a range** does not change customers silently: those who would be outside are listed first, and the second person sees the number.
- **Reaching the limit:** warnings at shares that can be set, then the stop, or a slower speed if the product says so. A payment gives credit back at once.
- **A company** has a grade for its account; its departments and people have shares of that limit.
- **A price can depend on the grade,** like on every other fact, so that Gold can pay less than Bronze.
- **In the standard:** the grade is `customerRank` of the SID entity `Customer` ("relative importance of this Customer"), the credit check is `PartyCreditProfile`, and the limit is the `creditLimit` of the account in TMF666. The ranges themselves have no entity in the SID and are our own table.
- **Tests:** for each grade the lowest and the highest amount, one unit above, VIP beyond every range, a change of grade during a session, and two sessions at once at the limit.

**Order of the APIs.**

| Wave | APIs |
|---|---|
| A: complete what exists | 620, 632, 640, 651, 654 |
| B: customer, order, money | 622, 629, 635, 637, 666, 669, 670, 672, 676, 677, 678, 679 |
| C: service and resource | 633, 634, 638, 639, 641, 645, 652, 664, 685, 687, 702, 716, 727 |
| D: sale and care | 621, 646, 648, 658, 663, 667, 671, 673, 674, 675, 680, 681, 683, 684, 699, 700, 701, 723, 760 |
| E: partners and revenue | 668, 735, 736, 737, 738, 767, 771, 931, 936, 937 |
| F: operation and the rest | 628, 642, 649, 653, 655, 656, 657, 688, 696, 697, 703, 717, 720, 724, 730, 921 and the remaining ones |

TMF723 (Policy, v5.0.0-rc2) and TMF727 (Service Usage, v5.0.0-rc1) have no public repository; the user provided the files on 2027-01-01. Both carry the Apache License 2.0 and are release candidates, so they can still change. TMF644 (Privacy), 662, 691 and the test APIs 704 to 710 are in wave F.

**"Completely covered" means, as proposed:** every operation and event of an API file is served or is listed as not served with its reason; every mandatory field is stored; a test is derived from the file; each API has a screen or a named user. Certification by TM Forum is something else, and the user would have to order it.

**Answers of the user** (2027-01-01).

| Question | Answer |
|---|---|
| Own application or an area in the console | An application of its own |
| Order | Screens and waves A to C first, then D to F |
| API version | The five APIs that exist are finished in version 4. New ones use version 5 where TM Forum has it (622, 629, 635 and 678 have it, 676 Payment has version 4 only) |
| Payment and identity check | An interface with a simulated provider |
| Language | English. No country was named: tax rates and rules are settings for each country, none is built in |

**The SID.** The user provided GB922 v26.0.0 as a workbook (TM Forum Approved, 29 May 2026): 10 domains, 368 groups, 1,754 entities, 9,578 attributes, of which 2,702 belong to the entity itself and the others are inherited. 21 of the 76 tables in `deploy/db/charging` have the name of a SID entity today.

- The workbook has names, descriptions, inheritance and which attributes are required. It has **no data types and no relations between entities**. Types and relations come from the API files. Where neither has them, the design says so and asks.
- The patterns domain (624 entities) is abstract. Its entities become columns or kinds of other tables, and not a table each.
- "Covered" means for SID: each of the 1,754 entities is in the mapping table as a table, as part of a table, or as not used, with the reason.
- The workbook is not committed. Its notice allows copies only unchanged and with the notice; derived work that helps an implementation is allowed with the notice. The mapping table carries the notice.

**What it needs first.** v0.6.0, because settings in tables (ADR-1053) are the base.

**Consequences.** Each new function starts with its list of procedures for the user to approve. Everything in `deploy/db/charging` that is released stays and is changed by migrations only. Work on it does not delay v0.5.0 or v0.6.0.

**Rejected alternatives.** *Improving the two menu groups where they are*: business and network people would stay in one application with one server that can reach both. *Starting with all 88 APIs at once*: many would have no data and no user.
