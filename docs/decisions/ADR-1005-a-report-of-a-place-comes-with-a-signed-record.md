## ADR-1005: A report of a place comes with a signed record

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The product "Proof of place" ([`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md), 24) sells a record that a truck was at a place at a time. The NEF reports a place to an application (TS 29.122 MonitoringEvent, `LOCATION_REPORTING`), but the application cannot
prove to others that the report is real.

**Decision:** with the setting `signed_location_reports` the NEF sends such a report with a header `Location-Proof`: a JWS (RFC 7515, ES256) of the whole notification, with the AF as its audience. The notification stays as TS 29.122 has it. Whoever has the certificate of
the NEF can check the record, also years later. Each report is charged as a notification (TS 32.254), so each proof has its price. It is off by default.

**Limits.**

- `Location-Proof` is our own header, no standard has it.
- The place is what the network reports, a cell for most phones. The record proves what the network said, not that the network was right.
- It is signed with the key that the setting names, by default that of the NEF's TLS certificate. An operator who sells proofs needs a key of its own that is kept for as long as they count.
- No time-stamping service (RFC 3161) confirms the time.

**Verified.** `NefCharging.AReportOfAPlaceComesWithARecordThatOthersCanCheck`: the record is checked with the certificate, it holds the notification as sent, a changed one is refused, and it is charged once.

**Rejected alternatives.**

- **A new API for proofs:** the standard one already gives the place and its charge.
- **Fields in the notification:** they would not be of TS 29.122.
