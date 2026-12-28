## ADR-0951: The UPF sends its reports to the address of the CP F-SEID

**Date:** 2026-12-28. **Status:** Accepted. Found by the set-up of the v0.4.0 pilot, for v0.4.0.

**Context.** The UPF sent Session Report Requests to the address that the SMF's Session Establishment Request came from. In the pilot Docker translated
that address, so no report arrived: the UPF stopped the traffic at the end of the first grant and gave up after 21 repetitions. TS 29.244 V19.6.0 4.3.2:
during the establishment the CP and the UP function "communicate to each other the IP Destination Address at which they expect to receive
subsequent Request messages related to that PFCP Session". That is the address in the F-SEID.

**Decision.**

1. Usage reports and downlink data reports go to the IPv4 address in the CP F-SEID.
2. The port is that of the request. Clause 4.2.2 has 8805 for every request; our SMF listens on `pfcp_bind_port` 8806, so that it can run beside
   a UPF on one machine, and says so nowhere else.
3. When the F-SEID has 0.0.0.0, or a loopback address in a request from another machine, the request's address is used as before. An SMF with
   `pfcp_advertised_ipv4` left on loopback already logs that as an error.
4. The CP function's association is still known by the address of its requests. When it starts anew, what waits for its sessions' report addresses is
   repeated or dropped.

**Not done (disclosed).** An SMF that is not ours and listens on 8805 only, but sends from another port, gets no reports. A session whose CP F-SEID has only an IPv6 address
gets no answer, and a changed CP F-SEID in a modification is not read, both as before.

**Verified (2026-12-28).** `UpfReportSender.ReportsGoToTheAddressOfTheCpFSeid` covers the choice of the address. Not run here with a translated
address and a real UPF; the pilot has the set-up for it.

**Rejected alternatives.** Port 8805 always: our own SMF would get nothing. Leave it and forbid address translation on N4: the clause is clear, and the
failure is silent until the first grant is used up.
