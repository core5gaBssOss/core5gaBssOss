## ADR-1113: The operator decides how each kind of SMS is treated

**Date:** 2027-01-02. **Status:** Accepted (the user: "SMSF you need configure message types priorities").

**Context.** The SMSF treated every SMS alike. Under load a one-time code waited behind advertising, and nobody could limit or refuse a kind of message. It also sent an SMS to a phone once only, although TS 24.011 5.3.2.2 asks for 1, 2 or 3 repeats when the phone does not say that it has it.

**Decision.** The business table `smsf.message_type` (ADR-1112), screen **Network data, SMS message types**. The first type that fits, by its place, decides:

- **What fits:** direction, beginning of the other side's number, protocol identifier (TP-PID) and message class (TP-DCS).
- **Allowed or refused.** A phone gets RP-ERROR with the cause set; the network that sends to a phone gets 403. Before anything is charged.
- **Priority** for SMS to phones: `mt_sms.kept_for_urgent` places only for urgent ones, low ones get at most half of the places, and at one phone the most urgent goes first.
- **Limits:** SMS each second of a type, and each minute of one subscriber. What is too much is congestion (RP-cause 42, or 503).
- **Repeats** and times, for each type or for all (`mt_sms.repeats`, now 2 after 10 seconds each).

**Rejected alternatives.**

- *Priority in the paging of the phone.* The AMF gets no attribute for it from an SMSF that is used here; it can come later.
- *A queue for what is over the limit.* The SMS centre has one already and tries again.

**Limits.**

- Kinds are told apart by what is in the SMS header, never by its text, and no times of day yet.
- The limits count in each running SMSF for itself and start again after a restart.
- Until the table was read once, each SMS is taken as without types: an SMS that arrives is worth more than a barring.

**Verified.** 2027-01-02: the 8 tests `SmsFactsOf`, `SmsMessageTypes`, `SmsRepeats` and `SmsPriority`; the SMS suites `smsf_mo_iwmsc_integration_tests` and `smsc_e2e_integration_tests`.
