## ADR-0985: The CHF speaks CAP the way an MSC does

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** An MSC asks the CHF over CAP (TS 29.078) before a 2G or 3G call starts, and reports how long it lasted. While we wrote a
second CAP client for the product tests, from the specification and not with our own library, we found that the CHF had only ever worked
with our own test client. Both used the same encoder, so both had the same faults. A real MSC could not have completed a charged call:

- The granted time and the reported time must be octet strings that hold the BER of the values. Ours were not.
- An InitialDP without `calledPartyNumber` was refused. The specification has it as optional, and a call from a mobile has
  `calledPartyBCDNumber` in its place.
- The CHF never sent Continue. The MSC holds the call until it hears one (11.11).
- The CHF kept one call for each association. An MSC has all its calls on a few associations, so a second call took the place of the first.
- A call without money got a granted time of 0, which is not allowed (1 to 864,000), and a call whose money ran out got no answer.
- `releaseIfdurationExceeded` was set, so an MSC would have cut each call at the end of its first grant.

**Decision:**

- The encoder follows the ASN.1. A conformance test compares it with octets written by hand.
- Each call is a TCAP dialogue with its own transaction ID, at most 65,536 on an association.
- A call that may start gets RequestReportBCSMEvent, ApplyCharging and Continue. One that may not start, or gets no further time, gets
  ReleaseCall, and the CHF settles it at once. A call that nobody answered costs nothing.
- An offering with a price for data only does not price a call: the call is refused. Until now it started with a time of 0 and cost the full
  price of the data.
- At the end of a grant the MSC reports and the call goes on; the CHF gives more time or releases it.
- The CHF also takes the last report in a TC-End, and forgets a call that the MSC aborts; the supervision of ADR-0955 settles it.
- The scripted MSC of the traffic generator does the same, and the CHF tests use it.

**Consequence.** Charged amounts of earlier test runs are right: they come from the same rating as before. The statement "2G and 3G calls work" was
true for our own client only. The traffic generator and the CHF must be of the same release.

**Verified.** `CapOperations.ChargingTravelsInOctetStringsAsAnMscExpects` and `InitialDpArgNeedsOnlyItsServiceKey` use octets written by hand.
`ChfCapCalls.AnMscHasSeveralCallsAtOnce`: two calls on one association, one of them from a mobile, are charged right, and a customer without
money gets a ReleaseCall. `ReleaseCdrAmount.ACallWithAPriceForDataOnlyIsRefused`. All 932 conformance tests, the 8 call tests, 7 billing
tests, 5 tests of the traffic generator and 20 others for CAP, MAP and limits pass. The second client, in Python, made 24 calls of 1 and 10 minutes on the real
CHF, as part of 123 product cases with 738 customers: 0 wrong. No load run and no TSan yet.

**Limits.** No real MSC was available. An MSC gets no limit if the CHF is lost in the middle of a call: the call goes on until it ends by itself.
One thread serves all calls of an association one after the other, so a busy MSC needs several associations. The destination number of
a call from a mobile is not read, so it cannot have its own price. CAP for SMS and GPRS is not built.

**Rejected alternatives.** *Accepting the old encoding too:* nothing but our own tools sent it. *Release at the end of each grant:* safe when the CHF
is lost, but it cuts every call that is longer than one grant.
