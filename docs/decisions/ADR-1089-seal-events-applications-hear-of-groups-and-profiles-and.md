## ADR-1089: SEAL events: applications hear of groups and profiles, and nothing is lost while either side is away

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step B of SEAL).

**Context.** A dispatch application must not ask every second whether a group has changed. TS 29.549 V19.9.0 7.5.1 (`SS_Events`) lets it subscribe.

**Decision.** `nfs/seal` serves `SS_Events` with four events: a new group (`GM_GROUP_CREATE`), a changed group (`GM_GROUP_INFO_CHANGE`), an ended group (`GM_GROUP_DELETION`) and a changed profile (`CM_USER_PROFILE_CHANGE`).

- **Who hears.** A subscriber hears of groups and profiles of the services that it acts for, by the settings at the moment of the event. An unknown group or user is answered with 404. With the feature `PartialFailureSupport` the rest is taken, and the answer names the unknown ones.
- **Nothing is lost by a pause.** An event is stored with the subscription in Valkey, and goes away when the subscriber took it. It is sent again every 5 seconds, also after a restart. At most 100 wait for each subscription; then the oldest goes, with a warning in the log.
- **When it ends.** After `maxReportNbr` notifications, at `monDur`, or after `subscription_max_lifetime_seconds`. The answer tells the time in `monDur`.
- A subscription can be changed with PUT and PATCH. What already waits is still sent.
- Requests and notifications can be charged to the application, each API at a price of its own. Without credit a notification waits.

The reading of `ReportingInformation` moved from the ADAES to `libs/ue-tracking` for both.

**Rejected alternatives.**

- *Comparing groups every few seconds, as the ADAES does with its figures.* Two changes between two looks would be one, and a group that lived shortly would never be heard of.

**Limits.**

- Of the other events, those about places come with step C. Those about satellites, core events (`NRM_*`) and temporary groups are refused with 400.
- No test notification and no websocket (features 1 and 2); no periodic reports, because these events happen and are no measured value.
- A profile changed while the server is down is not told, and neither is a profile that was taken away.
- One thread sends: a subscriber that does not answer delays the others by up to 5 seconds in each round.

**Verified.** 2027-01-02: `seal_tests`, 16 of 16. With a subscriber that is away and a server that restarts, the events come once each and in order. With the real program, a group is made, the application hears of it, and a scripted CHF gets a charge for the request and one for the notification. `adaes_tests`, 14 of 14.
