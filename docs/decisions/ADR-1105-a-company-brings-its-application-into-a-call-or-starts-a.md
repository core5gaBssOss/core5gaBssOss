## ADR-1105: A company brings its application into a call or starts a call with it

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step F, approved by the user; it uses the media function of ADR-1104).

**Context.** A shop wants to show its waiting time on the phone of a customer who is calling. TS 23.228 AG.2 lets a company add data channels to a call, take them away, and start a call that has nothing else. The NEF had the API (`3gpp-ims-sm`), but only stored what it got, and showed each company the sessions of all others. The IMS AS could not change a call, and no function could hold the other end of a channel.

**Decision.** The whole chain, with the procedures of TS 23.228 V19.8.0 AG.2.1.1 to AG.2.1.4, AG.2.2.1, AG.2.2.2 and AG.2.3:

1. **NEF** (TS 29.522 4.4.46, `nfs/nef/src/ims_sessions.cpp`): asks the HSS which IMS AS serves the user, gives the request to that one, and the news back to the company. Each company sees only its own sessions. The number of a session is the one that the company gets with IMS events (ADR-0920).
2. **IMS AS** (TS 29.175 5.4, `nfs/imsas/src/sessions.cpp`): answers at once, asks the DCSF, gets the media from the MF, and offers it to one phone after the other. When one of two phones says no, the other one loses the channel again, and the call goes on. A phone that is just changing its call itself is asked again each second, up to 20 times.
3. **The IMS AS makes offers of its own** (`own_media.cpp`, `calls.cpp`): the other phone does not notice, its offers and answers are changed on the way, and the numbers of the requests (`CSeq`) are kept right on both sides.
4. **DCSF** (`external.cpp`): the rights of the user decide, as for an application that a phone starts (ADR-0925). Each phone that gets a channel needs them.
5. **MDC1** (`applications.cpp`): a phone with a bootstrap channel gets the list of the applications that its user may have, over HTTP through the MF, and loads them from the operator's repository. The address is made for one session and has 122 random bits.

**Product.** "Live app inside a call": 0.50 EUR for each application that came into a call, rating group 35, cases 287 to 289. Off as shipped (`exposure_charging`). With `3gpp-ims-sm` in `only_results`, a company pays only when the phone took the application, and not for taking it away.

**Choices where the standard is open.**

- `mediaId` is null for new media (TS 29.175 table 6.2.6.2.3-1), so the answer could not say which one is meant. The key of `mediaInstructionSet` is the `mediaCorrectionId` of the request.
- MDC1 and the interface to the repository (DC4) are not specified. The list is an HTML page with one link for each application; the repository is read with GET.
- `ImsSessionInfo` has at least one media, so the last one is taken away with PATCH.

**Rejected alternatives.**

- *Let the NEF keep numbers of its own for the sessions.* Then a company could not use the number from an IMS event, and AG.2.1.1 starts with it.
- *Wait with the answer until the phone has answered.* A person may need longer than an HTTP request lives; the procedure has a notification for it.

**Limits.**

- Whether a user has data channels is known to the DCSF only. So a user without them is told with `MEDIA_CHANGE_FAILURE`, not in the first answer (AG.2.1.1 step 4 has it there).
- One `dcMediaPara` for each media. A media is not changed, only taken away and added; not both in one request. Voice and video of the phones are not shown.
- The phones are not told that an application asked for the channel (a "may" in AG.2.1.0), and there is no ICE (ADR-1104).
- A call in which both users have this IMS AS has two sessions; a company uses the one of the user whom it means.
- After a restart of the IMS AS its calls are gone, as before, and a company can start a call to a user only after the next registration of that user.
- `/ims-sessions/event-subscriptions` of the YAML is not there: TS 29.175 has no text for it.
- Each request of a company is trusted to name a session that it may touch; the number is a random UUID, and the rights of the user still decide.

**Verified.** 2027-01-02, against the real programs: `PcscfCall.ACompanyBringsItsApplicationIntoACall` (P-CSCF, S-CSCF, IMS AS, DCSF, NEF, and phones of the test), `NefImsSessions.*` (3), `imsas_tests` (51), `scscf_integration_tests` (11). The call test found an error: an application server could not resolve the name by which the S-CSCF registered itself there, so a call that the network starts got 503. The third-party REGISTER now carries the S-CSCF's address (`ScscfAsRegistrations.*`).
