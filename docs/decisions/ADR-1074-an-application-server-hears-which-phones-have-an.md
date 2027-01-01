## ADR-1074: An application server hears which phones have an application for it

**Date:** 2027-01-01. **Status:** Accepted. Fifth part of step 5 of ADR-1032.

**Context.** A phone's edge client tells the EES which applications the phone has (ADR-1052). An application server can subscribe to that, to prepare itself or to reach its customers: `Eees_AppClientInformation`, TS 29.558 V19.8.0 5.5, TS 23.558 8.6.4.

**Decision:**

- The EES serves `/subscriptions` in `nfs/ees/src/client_news.cpp`: make, read, replace, change and end. The server hears when a phone with an application for it registers, or changes that application. A phone that only renews its registration gives no message. With `immRep` the server also hears of the phones that are there already, up to 100 in a message.
- **Only the applications that the server itself serves**, by the same rule that finds servers for a phone (ADR-0927). The standard has no such limit; without it a game company would learn who has a bank's application.
- Filters: application, kind of application, preferred provider, phone. They narrow the list and never widen it.
- **Nobody may ask until the operator says so**: `client_info_providers` names the providers on the operator screen. It is empty at first. A subscription ends with the registration of its server, at its `expTime`, or after `maxReportNbr` messages.

**Charging.** TS 32.257 V19.0.0: the EES reports the subscription, its change and each message to the CHF, for the server's provider. `client_information_rating_group` gives it a price; 0 records it without one.

**Not done.**

- The subscriber is not asked for consent. The operator is responsible for it when it allows a provider, since the provider gets the phone's number.
- Refused, not ignored: filters for service area, place, quality values, opening hours and bundles; periodic messages; triggers other than the registration of a phone.
- The place of the phone (`ueLocInfs`) is not in a message; ADR-1061 is the way to ask for it.
- There is no message when a phone leaves: the file wants at least one application in each message.
- A message that the server does not take is not repeated.

**Rejected alternative.** *To show every application of the phone to an allowed server*: the standard permits it, but the provider does not need it.

**Verified** (2027-01-01): `EesClientNews.*`; with the real EES, a real CHF and Valkey `Ees.AnApplicationServerLearnsWhichPhonesHaveAClientForIt`: who may ask, phones that are there already, one that comes, one whose application changes, filters, the limit of messages, and the charges. All 37 tests of `ees_tests` pass. Not tried with a phone.
