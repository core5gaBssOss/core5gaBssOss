## ADR-0835: Phone-to-phone calls through the P-CSCF and S-CSCF

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** Phones can register with the IMS (ADR-0824, ADR-0825, ADR-0831, ADR-0832), but every
other request was refused, so there was no call. The I-CSCF already routes incoming calls. The user
approved the calls as step 1 of the voice work on 2026-12-20.

**Decision:**

1. `libs/ims-sip` gets the two parts both servers need: `Relay`, the transaction part of a proxy (RFC
   3261 16.6 to 16.10), and `Dialog`, what a server keeps of a call to check later requests and to end
   the call itself.
2. The P-CSCF (`call_proxy.cpp`) follows TS 24.229 5.2.6, 5.2.8 and 5.2.9. It replaces the route and
   the identity a phone gives with those of its registration, refuses requests for somebody else's
   call, hides the caller's identity if the caller asks for it, and removes network headers.
3. Requests to a phone leave the protected client port, and the answers arrive at the protected server
   port (TS 33.203 7.1). The same holds for the CANCEL and ACK that reSIProcate makes itself.
4. The S-CSCF (`calls.cpp`) follows 5.4.3 and 5.4.5. It sends calls of its users to the I-CSCF, and
   incoming calls along the Path of the registration.
5. When a registration ends, the S-CSCF ends the calls it carries: BYE to both sides, or CANCEL while
   it still rings. This comes before the notification, so that the P-CSCF can still reach the phone.
6. The P-CSCF subscribes to the registration state (5.2.3) and drops the registration and its IPsec
   when the network ends it (5.2.5.2).
7. Each server puts a random token into its Record-Route entry. It names the call in later requests,
   also when one server carries both sides of the same call.
8. New settings: `max_dialogs` (both), `icscfs` and `sip_max_transactions` (S-CSCF).

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `tests/integration/test_pcscf_calls.cpp` (10 tests) and `tests/integration/test_scscf_calls.cpp`
  (9 tests), with scripted neighbours and a clock.
- `PcscfCall.TwoPhonesCallEachOther` with real nrf, hss, icscf, scscf and pcscf processes: two phones
  behind one P-CSCF ring, answer and hang up, the caller cancels, and the network ends a registration
  during a call.
- `tests/integration/run_pcscf_ipsec.sh`: the same test with the kernel's IPsec between two containers,
  without the end by the network, which needs the HSS.

The phones are test programs. No UERANSIM or real phone has made a call, and no speech was sent.

**Disclosed.**

- No voice QoS (N5 to the PCF) and no charging of calls yet. They are the next two steps.
- Emergency calls are not supported; the S-CSCF refuses them.
- The P-CSCF does not end a call itself when the radio connection is lost; that needs N5.
- No application servers, so no call forwarding, barring, announcements or voicemail. A call to a user
  who is not registered gets 480.
- Calls stay inside the home network: no other networks, telephone network, number translation (ENUM)
  or roaming.
- If a user has several phones, only one rings.
- Requests go to the phone over UDP only.
- The SDP is not read: no media gateway, address translation or early media policy.
- Calls are in memory. After an S-CSCF restart, running calls can still be ended by the phones, but not
  by the network. After a P-CSCF restart the phones must register again.
- Capacity and call set-up time were not measured.

**Rejected alternatives.**

- *One proxy class for all three servers.* The I-CSCF tries several S-CSCFs for one request and asks
  the HSS in between; the other two never do.
- *The proxy library of reSIProcate (repro).* It is a program with its own database and routing, not a
  library with the rules of TS 24.229.
- *Finding a call by Call-ID and tags.* One S-CSCF often carries both sides of a call, with the same
  Call-ID and tags.

**Update 2026-12-25 (ADR-0890).** Requests go to a phone over its own TCP connection when it registered over TCP. Still
open: a request larger than 1300 bytes to a phone that registered over UDP goes over UDP.
