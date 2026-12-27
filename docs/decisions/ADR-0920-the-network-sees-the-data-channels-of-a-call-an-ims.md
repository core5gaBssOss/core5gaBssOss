## ADR-0920: The network sees the data channels of a call: an IMS application server, N71, N91 and N92

**Date:** 2026-12-26. **Status:** Accepted. Reference points N71, N91 and N92, step 8 of the N1 to N100 program. Builds on
[ADR-0835](ADR-0835-phone-to-phone-calls-through-the-p-cscf-and-s-cscf.md) (calls) and [ADR-0819](ADR-0819-the-hss-serves-the-cscfs-over-nhss-ims-registration-sip.md) (HSS).

**Context.** A call can carry data channels beside the voice, for example for a shared menu or a game (IMS data channel, R18 and R19). An
application function may want to know when one opens or closes. The NEF already offered `ImsEventExposure`, but only stored the request.

**The procedures.** TS 23.228 V19.8.0 AD.2.5.2, AD.3.1 and AD.3.2; TS 24.229 V19.7.0 5.4.1.7 (third-party registration) and 5.7;
TS 26.114 V19.3.0 6.2.10.1 (the channels in the SDP); TS 29.562 V19.6.0 5.2.2.2.3, 5.2.2.4.3 and 5.7; TS 29.175 V19.7.0 5.5; TS 29.522
V19.7.0 4.4.47. The APIs come from `TS29562_Nhss_imsUECM.yaml`, `TS29562_Nhss_imsEE.yaml`, `TS29175_Nimsas_ImsEE.yaml` and
`TS29522_ImsEventExposure.yaml`.

**Decision.**

- A new network function, `nfs/imsas`. It is a SIP proxy on ISC, stays in the path of a call and compares the data channels of each
  agreed session description. It reports `BDC_ESTABLISHMENT`, `BDC_RELEASE`, `ADC_ESTABLISHMENT` and `ADC_RELEASE`. A channel counts as
  open once the call is answered.
- The S-CSCF tells application servers who registers and who leaves, by the filter criteria of the profile. The IMS AS then registers for
  that user at the HSS (N71).
- For named users the NEF asks the HSS (N91). The HSS keeps the subscription and gives it to the IMS AS that serves the user, now or
  later. For any user the NEF asks every IMS AS that detects the event (N92), and also those that come later.
- The IMS AS notifies the NEF, and the NEF the application. A user that the HSS refuses is told to the application; when all are refused,
  its request is refused.
- The same notification address and correlation ID are one subscription at the IMS AS. The HSS can hand it over again without starting
  its count again, and learns from an expiry in the past that it has made its last report.
- The shipped filter criteria (set 2) send every registration, and the calls that start with a data channel, to the IMS AS. A server that
  fails does not end the call or the registration.

**Verified** on 2026-12-26. `PcscfCall.AnAfIsToldOfADataChannelInACall` with real NRF, HSS, P-CSCF, I-CSCF, S-CSCF, IMS AS and NEF: an
application subscribes for one user before that user registers, and for any user; two phones call each other with a data channel; it is
told of the opening and the closing, and no more after it deleted a subscription. Rules without processes: `ImsChannels.*`,
`ImsEvents.*`, `ImsCalls.*`, `HssImsEvents.*`, `AsRegistrations.*` and `NefImsEvents.*`.

**Not done (disclosed).**

- The IMS AS only watches. It starts and changes no data channel (`Nimsas_SessionEventControl`, `_MediaControl`,
  `_ImsSessionManagement`), and there is no media function. `ADC_IWK_ESTABLISHMENT` needs one and is refused.
- With the shipped filter criteria a data channel that is added later to a call without one is not seen. The operator can send all calls
  to the IMS AS by removing that condition.
- Calls and subscriptions are held in memory. A call whose BYE never comes stays until the restart. A session description in a multipart
  body is not read.
- The S-CSCF sends no service information and no registration token in the third-party REGISTER.
- The HSS sends no revocation notifications. The NEF knows one HSS, from its settings.
- `maxNumOfReports` counts at each IMS AS and for each user, not over all users of one request.
- Tested with test phones only. No commercial phone with data channels has been used.

**Rejected alternative.** To watch the calls in the S-CSCF: it has all session descriptions, but TS 23.228 puts the detection in the IMS
AS, and another vendor's IMS AS could not take its place.
