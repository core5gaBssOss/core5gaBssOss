## ADR-1098: The MBSTF takes the files and streams of a provider in and sends them to all phones of a broadcast

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, step E of five that the user approved; the MBSF follows).

**Context.** An application had to make the IP packets of a broadcast itself and send them into the tunnel of the UPF (ADR-1097). Providers have files and streams, not such packets. TS 23.247 has the MBSTF for them.

**Decision.** A new function, `nfs/mbstf`, with `Nmbstf_MBSDistributionSession` (TS 29.581 V19, all nine operations). It sends to the MB-UPF as TS 26.517 V19 6 and 7 say.

- **Files** go out as FLUTE version 1 (RFC 3926) without error correction (Compact No-Code FEC), with a file table of TS 26.346 L.6. They are sent once (SINGLE), as a list of files (COLLECTION), or again and again (CAROUSEL), where a new version of a file replaces the old one.
- **A provider gives files** in two ways. The MBSTF gets them from its server (PULL), or the provider sends them with PUT (PUSH) to an address that the MBSTF makes for its session. That address has a random part that nobody can guess, because a provider has no token of the NRF.
- **Streams** come in as UDP packets and go out to the group address (PACKET_PROXY), or whole IP packets go through unchanged (PACKET_FORWARD_ONLY). When the session names the sender, other senders are dropped and counted.
- **The speed** is the `mbr` of the session.
- **Only servers that the operator named** (`content_hosts`, empty as shipped) are asked for files. An application names the address, so without this rule it could make the MBSTF ask servers inside the network. HTTPS only, no redirects, at most `max_object_mbytes`.
- **A restart** keeps the sessions, their subscriptions, their ports and the addresses for PUT. Files that were pushed are kept in memory only, so the provider has to push them again.

The MBSTF charges nothing itself: the MB-SMF charges what the UPF sent (ADR-1097), and that includes the headers and the repetitions of a carousel.

**Rejected alternatives.**

- *FLUTE version 2* (RFC 6726). TS 26.346 and TS 26.517 name RFC 3926, and version 2 cannot be read by a version 1 receiver.
- *A list of all private addresses as forbidden*, instead of a list of allowed servers. Addresses in the core of an operator are not only private ones.
- *Keep pushed files in Valkey.* One session can have gigabytes.

**Limits.**

- No STREAMING mode (DASH and HLS), no forward error correction, no object repair, no MBMS gateway (4G), IPv4 only. Such sessions are refused with a reason.
- Without error correction and repair, a phone that misses a packet of a SINGLE file does not get the file. A carousel gives it again.
- No phone receives this yet: a receiver of the test reads the packets. UERANSIM has no broadcast.
- `SERVICE_MANAGEMENT_FAILURE` is told only when a session cannot go on after a restart.

**Verified.** `MbstfFlute.*`, `MbstfDistribution.*`, `MbstfContent.*`, `Mbstf.*` (test_mbstf_distribution.cpp, test_mbstf.cpp), and `Broadcast.AFileGoesToEachStation`: a file that is pushed to the MBSTF comes out of the tunnels of two base stations. Settings from the console: `scripts/test/node-config-cluster.py`.
