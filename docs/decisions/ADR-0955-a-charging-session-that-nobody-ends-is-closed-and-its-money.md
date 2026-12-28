## ADR-0955: A charging session that nobody ends is closed and its money given back

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** In the pilot the balance system stood still for 15 seconds, five times. 293 clients gave up after 5 seconds. The CHF went on, held money for
their calls when the balance answered, and kept it: no request came for these calls any more. The CHF had a time limit only for SMS (ADR-0862). It also knew a
Diameter session, and what it had reported, only in the memory of its connection, so a lost connection or a CHF that died left money held as well, and
the reported usage was lost. RFC 8506 (clause 7, table 6) has the state "Session supervision timer Tcc expired: Release reserved units".

**Decision.**

1. Each Diameter (Gy, Ro) and CAP session has a deadline in Valkey (`chf:credit:deadlines`), moved by each of its requests. A CHF closes the sessions whose
   time is over, also those of another CHF or of itself before a restart. Only one closes a session; if it dies meanwhile, another does it a minute later.
2. The units granted over Diameter carry Validity-Time (RFC 8506 clause 8.33): the product's own, or `credit_session_validity_seconds` (900 as shipped, 0 =
   no supervision, as before). The client must report again within that time. The deadline is twice the Validity-Time (clause 13). CAP has no
   such field: twice the setting or twice the charging period, whichever is longer.
3. A closed session costs what its requests reported. The rest goes back, and the final CDR is written as at a normal end, before the session is
   forgotten. The usage is summed in Valkey (`UsageIntervalLedger`), each CC-Request-Number once.
4. A later CCR-Update or CCR-Termination of a closed session gets DIAMETER_UNKNOWN_SESSION_ID. A later CAP report gets no new period and is not charged.
5. The IMS-GWF honours Validity-Time (Ro) and `validityTime` (Nchf): it reports before the time is over.
6. A connection forgets its sessions when they end. It kept the Session-Id of every session until it closed, which grows without limit under load.

**Not conformant, not done (disclosed).** Sessions over Nchf (SMF, SMSF, IMS-GWF over Nchf) have no such limit; the SMF restores its sessions after a restart, and SMS has its
own limit. A Diameter client that ignores Validity-Time and reports less often than twice that time loses its session. A session is still bound to its
connection for its own requests: after a reconnect the client gets DIAMETER_UNKNOWN_SESSION_ID, and the CHF closes the session on its deadline. The CDR of a
closed session does not say that it was closed by the time limit; the log and `chf_credit_session_timeout_total` do. Sessions opened by a CHF before this
change are not known here.

**Verified (2026-12-28).** With real NRF, CHF, product-catalog and balance processes, 3 of 3 runs. `ChfCreditSession.ACallThatNobodyEndsIsClosedOnWhatItReportedAlsoAfterTheChfDied`: a call
reports 240 s, its connection and then the CHF end (SIGKILL), and the next CHF debits those 240 s, gives the rest back and bills it; a call that keeps reporting
is not closed; a silent one is, without a debit. `ChfCreditSession.ACamelCallWithoutAFinalReportIsClosedOnItsLastReport`: the same for CAP, with the deadline set to
the past by the test. The CHF from before this change fails the first (3 EUR stay held). `ImsGwf.UnitsAreRenewedBeforeTheirValidityEnds` for the client. A
crash while a session is being closed is not tested.

**Rejected alternatives.** Close the sessions of a connection when it ends: a client may come back, and RFC 6733 does not bind a session to a connection.
Charge all that was held: the subscriber would pay for what nobody reported. A timer in the memory of the CHF: gone with the process, which is one of the
cases.
