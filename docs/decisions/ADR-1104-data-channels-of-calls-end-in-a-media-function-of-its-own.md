## ADR-1104: Data channels of calls end in a media function of its own

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024, step F of four that the user approved; the IMS AS and the NEF follow, and no call uses the MF before that).

**Context.** A call can have data channels (ADR-0920, ADR-0925), but only from phone to phone. An application of a company cannot take part, and a phone cannot load one from the network, because no function of the network can end a data channel. TS 23.228 annex AC has the media function (MF) for that.

**Decision.** A new function, `nfs/mf`, with `Nmf_MRM` (TS 29.176 V19.7.0, all three operations), and a library, `libs/data-channel`, for SCTP over DTLS over UDP as in TS 26.114 6.2.10. The three ways of TS 23.228 AC.6:

- **Data channel proxy:** the MF ends the connection of each phone and of each application (MDC2), and passes messages on, stream by stream. An end without an application talks to the other ends of its context that have the same stream; so two phones, or more, can share an application.
- **HTTP proxy:** the requests of a phone go to the DCSF (MDC1, TLS) or to an application server (MDC2, TCP or TLS), and the answers come back. With `replaceHttpUrl`, "/" of the phone is a directory of the server, and the phone cannot leave it: paths with "..", also encoded, get 400.
- **UDP proxy:** packets go through as they are. The MF cannot read them.

Each end is known by the certificate that the session description names (RFC 8122); an end without a fingerprint is refused. What is connected cannot be changed (`MEDIA_CONNECTION_CHANGED`). A context that nobody uses for `unused_context_seconds` goes, so that a lost DELETE keeps no ports.

**SCTP is usrsctp** (BSD-3-Clause), DTLS is OpenSSL, which is there already.

**Choices where the standard is open.** TS 29.176 does not say in words how the terminations of a context are joined; the MF does it as above. The port of a TCP client is told as 9, as RFC 4145 4.1 does.

**Rejected alternatives.**

- *SCTP of the Linux kernel.* It does not run over DTLS.
- *libdatachannel.* It brings a second media stack and its own signalling model; the MF needs the association only.
- *Keep contexts in Valkey.* The keys of a DTLS connection are in the process. After a restart there is nothing that could go on.

**Limits.**

- Data channels only: no sound, no pictures, no AR and no avatars. Such a request gets 400 with the reason.
- No ICE: `Nmf_MRM` has no field for it. A phone behind a NAT that only speaks ICE cannot connect. IPv4 addresses only, no names.
- One thread does all connections of one MF. How many it can carry has not been measured.
- HTTP requests with "chunked" bodies and upgrades (WebSocket) are refused.
- Redirection (307, 308) is not used.

**Verified.** `DataChannel.*` (also with AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer, without a finding), `MfHttp.*` and `Mf.*`; `Mf.AnswersOverHttpAsItsApiSays` with the real MF and NRF. The phones of these tests are ends of the same library. Not tested with a real phone or another implementation.
