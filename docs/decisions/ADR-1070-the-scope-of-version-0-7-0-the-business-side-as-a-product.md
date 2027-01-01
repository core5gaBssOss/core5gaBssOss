## ADR-1070: The scope of version 0.7.0: the business side as a product of its own

**Date:** 2027-01-01. **Status:** Proposed. The direction is the user's; the details below are a proposal and wait for the user's answers. Nothing of it is built.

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

**Proposed scope.**

| # | Part | What it gives |
|---|---|---|
| 1 | **Business console** | An application of its own for shops, care, product managers, billing and partners: own address, menu, dashboard and roles. Same brand and sign-in as the network console. A shop worker cannot reach a network setting, because the server behind it has no route to one |
| 2 | **Business dashboard** | Customers, sales, orders that hang, revenue, top products, balances that run out, bills and failed payments, by segment |
| 3 | **Customer page** | Search by name, number, SIM or company. One page with products, balance, included amounts, use, charges and why, bills, orders, tickets, and each action |
| 4 | **Onboarding** | Guided in steps for a person and for a company: identity, address, agreement, credit, product, number and SIM or eSIM, payment, order. Many SIMs of a company from a file. Saved and continued later |
| 5 | **Orders and provisioning** | Order, service order and resource order with their states on the screen; where it hangs, retry, cancel, change, undo. Stock of numbers and SIMs |
| 6 | **Product life cycle** | Draft, test with a sample charge, approval, launch date, end of sale, moving customers. Fixes that a package with `renew` ends when its product is out of sale |
| 7 | **Charging together with the business** | One source for product and price; a sale counts for the next charge; use, balance, charge, bill and payment can be followed in both directions; top-up, refund, credit limit, dunning; currencies are compared; each charge has its SID entity |
| 8 | **Bills, payment, partners** | Bill cycles, bill on the screen and as a file, corrections, taxes; payment with an interface for a payment provider; settlement with roaming and product partners |
| 9 | **TM Forum APIs** | The families below, each from its file, with events, paging, filters and errors as written there |
| 10 | **SID** | A normalized model for all domains the APIs use, generated where possible, with an ERD for each domain and a table that leads from SID entity to API to table to charging field (`docs/CHARGING_MAPPING.md`) |
| 11 | **Test and manual** | 100,000 customers through the real order path; each README product sold on the screen and charged; a manual for each role |

**Proposed order of the APIs.**

| Wave | APIs |
|---|---|
| A: complete what exists | 620, 632, 640, 651, 654 |
| B: customer, order, money | 622, 629, 635, 637, 666, 669, 670, 672, 676, 677, 678, 679 |
| C: service and resource | 633, 634, 638, 639, 641, 645, 652, 664, 685, 687, 702, 716 |
| D: sale and care | 621, 646, 648, 658, 663, 667, 671, 673, 674, 675, 680, 681, 683, 684, 699, 700, 701, 760 |
| E: partners and revenue | 668, 735, 736, 737, 738, 767, 771, 931, 936, 937 |
| F: operation and the rest | 628, 642, 649, 653, 655, 656, 657, 688, 696, 697, 703, 717, 720, 724, 730, 921 and the remaining ones |

TMF723 (Policy) and TMF727 (Service Usage) have no public repository: they need the files from a TM Forum member account. TMF644 (Privacy), 662, 691 and the test APIs 704 to 710 are in wave F.

**"Completely covered" means, as proposed:** every operation and event of an API file is served or is listed as not served with its reason; every mandatory field is stored; a test is derived from the file; each API has a screen or a named user. Certification by TM Forum is something else, and the user would have to order it.

**Questions for the user.**

1. Business console as an application of its own (proposed), or a separate area in the same console?
2. All waves in v0.7.0, or A to C with the screens first and D to F after it (proposed)?
3. Version 4 of the APIs as today (proposed for A), or version 5 where TM Forum has one?
4. Which payment and identity-check providers? Until there is one, an interface and a simulated provider.
5. Which countries, taxes and languages first?

**What it needs first.** v0.6.0, because settings in tables (ADR-1053) are the base. A TM Forum member account for SID itself: the full SID model is not in the public repositories, only what the API files contain.

**Consequences.** Each new function starts with its list of procedures for the user to approve. Everything in `deploy/db/charging` that is released stays and is changed by migrations only. Work on it does not delay v0.5.0 or v0.6.0.

**Rejected alternatives.** *Improving the two menu groups where they are*: business and network people would stay in one application with one server that can reach both. *Starting with all 88 APIs at once*: many would have no data and no user.
