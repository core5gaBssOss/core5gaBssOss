## ADR-0897: API calls through the NEF are charged at the CHF

**Date:** 2026-12-25. **Status:** Accepted. Reference point N44, step 8 of the N1 to N100 program.

**Context.** The CHF accepts charging information of the NEF, but the NEF never sent any. So an operator could open the network to
application functions (AF) and not earn anything with it, nor see in the records who used what.

**The procedures**, TS 32.254 clause 5.4.2: API invocation and API notification, each as PEC (5.4.2.6, 5.4.2.7: serve, then report)
and as IEC (5.4.2.2, 5.4.2.4: ask the CHF first).

**Decision.**

- NEF setting `exposure_charging`: `enabled` (off as shipped), `chf_base_url`, `mode` (`PEC` or `IEC`), `no_answer` (`reject` or
  `allow`, for IEC), `rating_group`, `apis`, `charge` (invocations, notifications), and the times and limits of the sending.
- The customer is the AF: the subscriber of the request is the AF identifier in the path, or the identity in the access token for an
  API whose path has none. TS 32.254 table 6.2a.1.2.1.1 allows that for the subscriber identifier.
- One call or notification is one service specific unit of the rating group, so an operator prices it in the product catalogue as an
  SMS. A PEC call that failed is recorded with no unit and costs nothing. Without a rating group there is a record and no price.
- With IEC an AF without credit gets 403 with the cause `QUOTA_EXCEEDED` (TS 29.122). A notification that is not granted is dropped.
- All northbound APIs (`3gpp-*`) are charged at one place: the SBI server can run a function around each handler. No API can be
  forgotten, and a new one is charged from its first day.
- NEF setting `application_functions`: the AF identifiers that each caller may use, by the identity in its access token. Another one
  gets 403 with the cause `REQUEST_NOT_AUTHORIZED` (TS 29.522). Before, any caller could use the resources of any AF, and with
  charging it would let the other one pay. It covers all northbound APIs, charged or not.
- The sender of single events that the AMF used for registrations (ADR-0895) is now in `libs/sbi-core`, and both NFs use it.

**Verified** on 2026-12-25: 6 new unit tests and 6 new integration tests with the real NRF, NEF and CHF, a scripted AF, UDM, catalogue and
balance: calls and notifications are paid once and by the AF, a failed call is free, a call while the CHF is down is charged later,
an AF without credit is refused and gets no notification, a caller cannot name another AF. The 168 integration tests of NEF, UDM,
SMS and registration charging and SCP pass. ThreadSanitizer reports nothing on the new ones.

**Not done (disclosed).**

- ECUR (5.4.2.3, 5.4.2.5) is not built. So with IEC a call that is granted and then fails is paid; PEC does not have that.
- As shipped `application_functions` is empty and nothing is checked; with charging on, the NEF warns about that when it starts.
- Not sent: `aPITargetNetworkFunction`, `aPIReference`, `aPIContent` (it can hold personal data), the charging identifier and the
  internal identifiers. `aPIOperation` holds the HTTP method and the path pattern, not the operation name of the YAML.
- A request that the NEF refuses before a handler runs (no token, unknown path) is not recorded. Nor is one whose handler ends with
  an exception.
- Charged notifications are the two kinds the NEF sends itself: monitoring reports and QoS events.
- Events that wait when the NEF stops are lost. The CAPIF core function (5.4.2.8) does not charge.

**Rejected alternatives.** Charging in each of the 239 handlers: one would be missed. ECUR through the sessions of the CHF: they
count units of one only for SMS today, so it needs work in the CHF first. The phone as the customer: TS 32.254 names the AF.
