# Test plan of each release

This plan grows with every release. It is the plan for the run on the test machine (TESTMASTER) and mandatory for all future releases
(user-directed, 2026-12-29; [ADR-0968](decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md), [ADR-0969](decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)).

## The rule

1. **Every new capability brings its cases.** What a release adds and can be sold or charged gets a product in the README and at least one case here, before the tag. A release has never fewer cases than the one before.
2. **100,000 customers, 50,000 consumer and 50,000 enterprise**, each in one test case. All cases have the same number of customers of both segments.
3. **The CDRs are divided equally** over the cases, whatever their total: 2, 5, 10 or 20 million.
4. **2 million CDRs with every case before the tag.** Then, if there is time before the next release, 8 million more.
5. **One table for each release** in this file. The tables of earlier releases stay, so releases can be compared.
6. **Diagrams and presentations show the totals since the first release**, from the register below.
7. A case that cannot run is named in the release notes with the reason. A wrong charge, balance or bill stops the release.

The shares follow from the number of cases, so they are worked out again for each release: customers for each case and segment = 50,000 / cases, CDRs for each case and
segment = total / (2 x cases). When that leaves a remainder, two cases differ by one at most.

## The steps for a release

1. List what the release adds (CHANGELOG, new ADRs) and write a case for each: `CASES` in `scripts/e2e-voice/product_round.py`, with a charge worked out by hand.
2. Add the product to the README and the table of the release here.
3. Run the cases small (`scripts/test/products-in-containers.sh`), then on the test machine by [`RUN.md`](../scripts/e2e-voice/RUN.md).
4. Write the results into the table: customers, CDRs and wrong charges for each case and segment.
5. Add the run to the total below, then draw the diagrams with the new total.

## Total since the first release

**Diagrams and presentations show these totals, never the figures of the latest release alone** (user-directed, 2026-12-29). They say "since the first release".

| Run | Ended | Customers set up | CDR rows |
|---|---|---|---|
| before v0.3.0 | 5 December 2026 | 99,984 | 10,008,711 |
| v0.3.0 with the AMF of v0.3.1, one run | 10 December 2026 | 200,000 | 19,316,168 |
| v0.3.2 | 14 December 2026 | 200,000 | 21,093,963 |
| v0.3.3 | 24 December 2026 | 1,000,000 | 32,731,356 |
| v0.4.0: main run, product cases, roaming, retest | 29 December 2026 | 143,014 | 2,185,244 |
| v0.4.0: longer run after the release, with the 100,000 customers of the main run | 31 December 2026 | 0 | 8,010,321 |
| **Total** | | **1,642,998** | **93,345,763** |

- A run is added when it has ended and its CDRs are counted, before the diagrams of that release are drawn. In v0.4.0 the main run wrote 2,007,731 rows, the product cases 78,200, roaming 15,000 and the retest with grants of at most 512 MB 84,313, for 21,614 more customers.
- The longer run of v0.4.0 used the 100,000 customers of the main run; its rows are counted from its start (29 December 2026, 16:59Z), after the other runs of v0.4.0 had ended. Of its 2,440,750 calls and SMS 160 failed, 9 of them unexplained, and 371,888 (15 %) started late. No record was written twice and none was left open. EUR 295.912 stayed held for one customer (ADR-1041 repairs it) and EUR 0.05 for each of three.
- Customers are those set up in the UDR and the charging system for the run. In the runs up to v0.3.3 a few hundred phones made the traffic, so most of them had no CDR. Diagrams say "customers set up" and round to 1.6 million.
- The first run ordered 99,999 customers; the saved files prove 99,984, because 15 orders of the last batch failed and no second attempt is saved. The 1,000,000 of v0.3.3 are the number ordered; the result of each order is not saved.
- CDRs are the rows in Doris: those written at the start and during a session too, so they are more than the calls or sessions. Pilots, smoke tests, calibration and rate steps are not counted.
- The figures come from the evidence saved on the test machine, confirmed on 29 December 2026. The v0.3.3 run had 193 sessions without their last record, which v0.4.0 repairs (ADR-0861, ADR-0880).

## Cases by release

| Release | Cases | Customers | Consumer / enterprise | CDRs | State |
|---|---|---|---|---|---|
| v0.4.0 | 107 | 143,014 | 101,507 / 41,507 | 2,007,731 in the main run, 78,200 in the cases, 15,000 in roaming, 84,313 in the retest | passed; limits in the README |
| v0.5.0 | 250, more if the release adds more | 100,000 | 50,000 / 50,000 | 2,110,000, then 10,000,000 | planned |
| v0.6.0 | 298, more when a capability adds more | 100,000 | 50,000 / 50,000 | 2,110,000, then 10,000,000 | planned |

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

The 107 cases above, and these 143:

| Product | Cases |
|---|---|
| tracking of goods | 3 |
| drone services | 4 |
| vehicle services | 4 |
| analytics | 4 |
| 2G and 3G calls | 6 |
| day pass, one price | 2 |
| company limits | 22 |
| speed steps | 4 |
| partner applications | 4 |
| drone traffic management | 3 |
| connected vehicle services | 3 |
| team groups | 3 |
| fleet places | 3 |
| team video and night data | 3 |
| speed watch | 3 |
| team keys | 3 |
| broadcast group | 3 |
| broadcast session | 3 |
| broadcast on the air | 3 |
| broadcast data | 3 |
| planned broadcast | 3 |
| company card | 3 |
| group message | 3 |
| live app | 3 |
| private SMS | 3 |
| machine message | 3 |
| app call | 3 |
| drone operator package | 10 |
| vehicle fleet package | 12 |
| warehouse package | 10 |
| partner package, a price for each API | 5 |
| 7-day pass, one price | 2 |
| 30-day pass, one price | 2 |
| drone day pass, one price | 3 |
| smart company | 14 |
| drone delivery | 6 |
| remote driving | 6 |
| rescue team | 8 |
| event pass, one price | 3 |
| travel pass, one price | 3 |

The first part has 2,110,000 CDRs and not 2,000,000: the 10 GB cases write 21 CDRs for each session, and each of their customers has at least one session. `equal_plan.py --total 2110000` prints the plan. A small run in containers (22,680 CDRs, 1,080 customers, 84 CDRs for each case and segment) was right on 2026-12-30: 0 charges and 0 balances wrong.

The first 135 were tried on 2026-12-30 with 3 customers for each case and segment on the real CHF, in containers: 810 customers and 113 bills, 0 wrong.

All 250 were tried on 2026-12-30 with 3 customers for each case and segment on the real CHF, in containers: 1,500 customers and 194 bills, 0 wrong.

**Kinds of customers** (user, 2027-01-01: "make sure that all the above types customers are part of TESTING with TESTMASTER"), in each release, on TESTMASTER:

| Kind | From | What is checked |
|---|---|---|
| Prepaid, consumer and enterprise | v0.5.0 | half of the customers of each case, product and package: charge, balance to the cent, stop at the end of the money |
| Postpaid, consumer and enterprise | v0.5.0 | the other half: charge, untouched balance, and the bill of each person ([ADR-1071](decisions/ADR-1071-a-shared-balance-also-pays-for-a-postpaid-member-and-the.md)) |
| Members of a shared balance or purse, prepaid and postpaid | v0.5.0 | who pays, the limit of each, and that nothing is paid twice |
| Postpaid by grade: Bronze, Silver, Gold, Platinum, VIP | v0.7.0 | 10,000 customers of each grade in the 100,000, half consumer and half enterprise. Lowest and highest credit limit of the range, one unit above it, warning, stop, payment and back; VIP beyond every range with its warning amount |
| Changes | v0.7.0 | prepaid to postpaid and back, a new grade during a session, a changed range, a company with several grades |

In v0.7.0 each product is tested with prepaid and with each grade. The 100,000 customers are then divided equally between prepaid and postpaid, and the postpaid ones equally between the five grades: 50,000 and 5 x 10,000. Grades do not exist before v0.7.0.

**Patterns of use**, in each release after the cases ([ADR-1000](decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)): `scripts/test/patterns-in-containers.sh`, and on the test machine `usage_patterns.py` as in RUN.md. Nine patterns: day, random, twice, last cent, rush, limit, product, pause, crash.

**The 53 products of [`PRODUCT_IDEAS.md`](PRODUCT_IDEAS.md)**, in each release after the patterns: `scripts/test/ideas-in-containers.sh` plays each for a consumer and an enterprise and compares every charge, share, purse and balance (ADR-1001 to ADR-1004). On the test machine `idea_products.py run --times 100` as in RUN.md: 100 consumers and 100 enterprises for each product, 17,000 customers in all.
Tried on 2026-12-30: 180 customers, 727 charges, 0 wrong, after the fault that the rush had found was repaired.

**The 55 packages of [`PRODUCT_PACKAGES.md`](PRODUCT_PACKAGES.md)**, in each release after these products: `scripts/test/packages-in-containers.sh`
buys each, uses every included amount inside, to its last unit and beyond, and once more after the renewal (ADR-1006). In the load run each
is bought 100 times: 16,800 customers. A package is for consumers or for enterprises, so it has 100 cases of its segment.

**Transfer time of a volume** (from v0.6.0, ADR-1086): `NwdafTransferTime.*`, `NwdafTransferTimeE2e.*`, and on the test machine ask for 10 MB downlink in the area of both cells, with phones in each.

**Groups of an application** (from v0.6.0, ADR-1088): `SealGroups.*`, `SealLan.*`, `SealServices.*`, `SealEvents.*`, `Seal.*`, and on the test machine: an application server makes a group of 20 phones as a 5G LAN, two of them exchange data, one is taken out and the group is ended; the application hears of each step, also when it was away for a minute; each request is charged to the application. The cases of `team groups` are in the product round.

**Places of a fleet** (from v0.6.0, ADR-1090): `SealPlaces.*`, `Seal.TheDispatcherKnowsWhereTheBusesAre`, and on the test machine: an application server follows 20 phones, one goes to another gNB, and the application hears of it, of the area that it left and of who is near; a customer takes the consent back, and the application hears nothing more and finds no history. The cases of `fleet places` are in the product round.

**Quality and night data of a group** (from v0.6.0, ADR-1091): `SealQuality.*`, `SealBackground.*`, `Seal.AGroupGetsItsQualityAndItsNight`, and on the test machine: an application server orders a quality for a group of 20 phones, the gNB gets a flow with this 5QI for each, a phone that joins gets one and a phone that leaves loses it; background data is agreed for the group, and the rating group of the night applies to its phones in these hours and not before. The cases of `team video and night data` are in the product round.

**Watch of data rates** (from v0.6.0, ADR-1091): `SealMeasures.*`, and on the test machine: an application server watches 20 phones that send at a known speed, the reported average is within 10 percent of that, and when the speed falls below the limit the application hears of it once.

**Users and keys of an application** (from v0.6.0, ADR-1092): `SealOwnUsers.*`, `SealKeys.*`, `Seal.ACompanyBringsItsUsersAndTheirKeys`, and on the test machine: 1,000 users in one configuration, a group of them, a key for each, a restart of the server, and no key in clear in Valkey or in a log.

**Group identities for broadcast and multicast** (from v0.6.0, ADR-1094): `MbsmfTmgis.*`, `NefMbsmfSelection.*`, `Mbsmf.*`, and on the test machine: 100 applications hold 50 identities each, no identity twice, the MB-SMF restarts in between, and each application hears of the end of those that it did not renew.

**Broadcast and multicast sessions** (from v0.6.0, ADR-1095): `MbsPolicy.*`, `MbsmfSessions.*`, `Mbsmf.AnApplicationHasASessionWithAQuality`, and on the test machine: 100 applications have 10 sessions each in areas of their own, a third is changed, the PCF stops and no session is made without it, the MB-SMF restarts in between, and each application hears of the end of each session whose identity it did not renew.

**Three servers of the records database** (from v0.6.0, ADR-1085): `scripts/test/migrate-cdr-key.py`, and on the test machine, under load: one server of Doris is killed and started again. No acknowledged record is missing on any server, and the CHF goes on charging. Before the run: three times the disk space of the records and 9 GB of memory for Doris.

**Orders that break off** (from v0.6.0, ADR-1084): `CustomerOrders.AnOrderThatBreaksOffLeavesMoneyAndProductTogether`, and on the test
machine the customer or the balance management is stopped for a minute while customers buy; afterwards no purchase is open
(`balance_mgmt.order_operation`), and each price stands for one product.

Drone sessions have their own three tests, with the real AMF, SMF, NEF and PCF and a simulated drone, USS, UPF and CHF (`ChargedDroneSession` in `drone_authentication_tests`): a session that
is authorized and charged, one that is refused and costs nothing, and one that ends during use because the USS takes the authorization back and pays for what it used
([ADR-0971](decisions/ADR-0971-a-drone-is-authenticated-by-its-uss-at-registration-or-when.md)). They are not part of the load run.

**Edge near you, new in v0.6.0** (ADR-1032): `ecs_tests`. A phone asks for its edge site by place and by application, is told of the next site when it moves, and hears
nothing when nothing changes for it. The ECS is not charged; the discovery at the site it names is one of the edge services cases above.

**Where a real phone is, and the customer's consent, new in v0.6.0** (ADR-1064, ADR-1065): `integration_tests` `NefLocation.*`, with a phone that registers at the real AMF. In the installation, with a UERANSIM phone: an application asks for the place; the drone server, the vehicle server and "Proof of place" get it from the phone, not from a simulated core; without consent nobody gets it.

**Operator console, new look in v0.6.0** (ADR-1066): `render_smoke.py` opens every page of every function. In the installation: change one setting of three functions, approve it as a second person and see it at the function; make a product from the page of the UAE, buy it and compare the charge.

**A name for each application, new in v0.6.0** (ADR-1063): `integration_tests` `NefUeIdentity.*`. With a phone: two applications ask for the phone at the same address and get two names; the location service accepts the name.

**The short way to the server, new in v0.6.0** (ADR-1073): `ees_tests` `EesInfluences.*` and `Ees.AnApplicationServerHasPhonesLedToIt`. A server has phones led to it, changes them, moves to another address and ends it; a provider that is not allowed gets nothing. With a phone: its packets to the server leave at the edge site.

**Which version runs, new in v0.6.0** (ADR-1075): sign in to the console; the sign-in page and each screen show the version of the release. After `make lab-upgrade` and `make lab-rollback` they show the version that runs.

**Play together at two sites, new in v0.6.0** (ADR-1076): `ees_tests` `EesGroups.*` and `Ees.AGroupPlaysTogetherAlthoughItsPhonesAreAtTwoSites`. With two edge servers and no ECS: two phones of one group get the same server.

**Details of a move, new in v0.6.0** (ADR-1077): `ees_tests` `Ees.TheNextServerHearsTheDetailsOfAMove`, `Ees.TheServerInTheCloudHearsWhichEesAPhoneHad` and `EesCloud.*`. With two edge servers: a phone starts a move with an expected time, and the next server hears it.

**A full site sheds load, new in v0.6.0** (ADR-1078): `adaes_tests`. With two edge servers, an ECS and an ADAES: set `max_connections` of the data network, put more phones on the site, and the share above the limit moves to the other site; the analytics show the new load. Below the limit nothing moves.

**An application server asks for its figures, new in v0.6.0** (ADR-1079): `adaes_tests`. With the real NEF, NWDAF, NSACF and UPF: subscribe for the data rates of a phone while it downloads, and compare the average with the volume in its CDRs; subscribe for the usage of a slice, and its busiest hour is that of the test. With CAPIF: call an API as an onboarded application, and the number of calls and failures is the same; without `log_readers` nothing is told.

**Who travels together, new in v0.6.0** (ADR-1080): `adaes_tests`. With the real NEF, NWDAF and AMF: move two phones through the same cells at the same time and a third one elsewhere; the named server hears of a group of two. Another server gets 403, and no report has a cell.

**Know your players, new in v0.6.0** (ADR-1074): `ees_tests` `EesClientNews.*` and `Ees.AnApplicationServerLearnsWhichPhonesHaveAClientForIt`. A server hears of phones with its application and of no other application; a provider that is not allowed gets nothing; the charges are checked to the cent.

**Game boost from the game itself, new in v0.6.0** (ADR-1062): `ees_tests`. A server orders, changes and ends the quality; a change that the core refuses leaves what was there.

**Follow my customer, new in v0.6.0** (ADR-1061): `ees_tests`. A server asks for a place, subscribes and is told of a move; a provider that is not allowed gets nothing; the charges are checked to the cent.

**Play on while you travel, new in v0.6.0** (ADR-1059): `ees_tests`. A game moves to another site with the phone's context; five charges are checked to the cent.

**Always the best server, new in v0.6.0** (ADR-1056): `ees_tests`. A subscribed phone is told when a server comes or changes and when it leaves a server's area; the news cost nothing.

**Edge abroad and Team play, new in v0.6.0** (ADR-1045): `ecs_tests`. A partner sees only the sites its agreement shares and is told of a new one; a
phone without a site here gets the partner's; a second common server for a group is refused with the first. **Prices by any parameter of a function** (ADR-1044): `told_parameters_tests`. **Prices by what the user plane measures** (ADR-1048): `SmfToldMessages`. **Prices by what the phone asks for** (ADR-1050): `NasJson`, `AmfToldMessages`. **Pay by how you call** (ADR-1047): `PcscfToldMessages`; before the tag it needs calls at such a price through the real CHF.

| Total CDRs, with 250 cases | Customers for each case | CDRs for each case and segment |
|---|---|---|
| 2,110,000 | 200 consumer, 200 enterprise | 4,220 |
| 5,000,000 | 200 consumer, 200 enterprise | 10,000 |
| 10,000,000 | 200 consumer, 200 enterprise | 20,000 |
| 20,000,000 | 200 consumer, 200 enterprise | 40,000 |

**Speed steps with an idle session, v0.6.0** (ADR-1067): a phone with an IMS session that is not used and a data session; the steps come at 0.96, 1.92 and 2.96 GB with grants of 1 EUR at 10 EUR per GB, as with the data session alone. A second counter with `countsIdleSessions` true counts both.

**Operator console, v0.5.0** (ADR-1042, ADR-1043, ADR-1066): `render_smoke.py` opens every page of every function. In the installation: change one setting of three functions, approve it as a second person and see it at the function after its restart; make a product from the page of the UAE, buy it and compare the charge; repeat the product round, because the CHF reads every parameter of a message now. Open the databases of the CHF (PostgreSQL and Doris), the UDR and the SMF, compare the number of tables with the server, and see that no row is shown (ADR-1068). During the charging round, open the load of `charging`, `chf_cdr` and the event bus: the rates follow the traffic, the statements have no value in them, and each improvement is true (ADR-1069). Go through the examples of the [manual](console-manual/5-products.md) as it is written.
