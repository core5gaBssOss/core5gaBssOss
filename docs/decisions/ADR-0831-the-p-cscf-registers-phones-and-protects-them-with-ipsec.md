## ADR-0831: The P-CSCF registers phones and protects them with IPsec

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** The P-CSCF is where a phone enters the IMS. It passes registrations on to the I-CSCF
(ADR-0825) and agrees with the phone on IPsec, keyed by IMS AKA, for everything that follows. The
user approved its procedures on 2026-12-20: IMS AKA registration, the registration-state
subscription, deregistration, calls from and to the phone, release, and voice QoS over N5.

**Decision:** a new NF, `nfs/pcscf`. This first part is registration, re-registration and
deregistration by the phone (TS 24.229 5.2.2.1, 5.2.2.2, 5.2.5.1) with the security associations of
TS 33.203 clause 7.

- `register_proxy.cpp` holds the rules, without sockets, threads or a clock of its own. It adds
  Path, P-Visited-Network-ID and P-Charging-Vector, marks whether a REGISTER came protected, keeps
  CK and IK from the phone, and tries another I-CSCF on silence, 3xx or 480.
- `sec_agree.cpp` is the negotiation of RFC 3329 and TS 33.203 annex H. `ipsec_algorithms` is the
  P-CSCF's list in order of priority. A phone that returns a changed list gets 494.
- `associations.cpp` is the table of security associations with the lifetimes of TS 24.229 table
  5.2.2-1: a set is temporary, new, in use or old. `esp_keys.cpp` is annex I.
- `kernel_ipsec.cpp` gives them to the Linux kernel (XFRM over netlink, no further library). The
  protected ports are closed to unprotected traffic from the start. SAs an earlier process left on
  these ports are removed, and no others. The container needs `CAP_NET_ADMIN`.
- `libs/ims-sip`'s endpoint can have protected ports. Over UDP a request arrives at the server port
  and its answer leaves from a client port (TS 33.203 7.1), which reSIProcate does not do by itself.
- The client port changes with each authentication, taken from `gm_protected_client_ports`; a UE
  finds no free one when three or four sets exist. That also keeps the six SAs per direction of 7.1.
- The flow token in Path is a keyed hash of the registration: the same from its first REGISTER to
  its last, and not to be guessed.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `tests/integration/test_pcscf_register.cpp`, 15 tests with a scripted I-CSCF, clock and kernel.
  The annex I keys are compared with a separate HMAC-SHA-256 calculation.
- `tests/integration/test_pcscf.cpp`, 5 tests with real nrf, hss, scscf, icscf and pcscf processes
  and `ipsec` "off": a phone registers, registers again and leaves, over UDP and TCP. They fail if
  the answers leave from the server port.
- `tests/integration/run_pcscf_ipsec.sh` runs the same 5 tests with the kernel's IPsec between two
  containers: AES-GCM over UDP and TCP, HMAC-SHA-256, AES-GMAC, and HMAC-SHA-1 with AES-CBC over UDP.
  All pass, and the kernel blocks the one unprotected request each sends to the protected port. It
  needs Docker, so it is not part of ctest or CI.
- The compose configuration is valid. No image was built and the Helm chart was not rendered.

**Disclosed.**

- Any request but REGISTER is refused with 501. The registration-state subscription needs the
  S-CSCF's event package first, so a deregistration by the network does not reach the P-CSCF; a
  registration then ends with its expiry.
- The IPsec was tested against this project's own phone simulator, which uses the same key
  derivation code; no real phone or other IMS client was used.
- Not built: NAT between phone and P-CSCF, TLS, SIP digest, GIBA, roaming (IBCF, ATCF), multiple
  registration flows, priority and emergency registrations.
- Both the phone and the P-CSCF must see each other's real addresses: no address translation and no
  Kubernetes Service in between.
- `ipsec` "off" protects nothing. It exists for tests without `CAP_NET_ADMIN`.
- Registrations and associations are in memory: one replica, and after a restart phones register
  again. A phone with several contacts for one private identity at one address keeps the newest.
- TS 24.229 leaves several refusals open ("a suitable 4xx"). Chosen here: 421 without sec-agree, 400
  for a missing or unusable parameter, 488 without a common algorithm, 494 for a changed list.
- The reg-await-auth timer has no P-CSCF value in table 7.8.1; the S-CSCF's 4 minutes are used.

**Rejected alternatives.**

- *IPsec in user space.* The protection would end inside this process, and TCP would need a second
  stack. The kernel does both.
- *strongSwan or the `ip` command.* A daemon or a program start for each registration, for four
  netlink messages.
- *One SIP stack per protected port.* An answer belongs to the stack that has the transaction, so it
  could not leave from another port.
- *Publishing the Gm ports from Docker.* The translated addresses would not match the associations.
