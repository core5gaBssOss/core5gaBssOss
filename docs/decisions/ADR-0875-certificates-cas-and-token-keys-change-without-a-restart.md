## ADR-0875: Certificates, CAs and token keys change without a restart

**Date:** 2026-12-24. **Status:** Accepted. Gap SEC-02 of ADR-0860. Amends ADR-0011 and ADR-0012.

**Context.** Every NF read its certificate, the CA and the key for access tokens once, at its start. A certificate that ran
out, or a stolen key, needed a restart of every NF. There was no revocation check. An open connection was never looked at
again, whatever happened to the CA. TS 33.310 5.2.10 and 5.2.11 ask for the connections of a removed or compromised peer to be
ended, and its certificate to be on a revocation list.

**Decision.** In `libs/sbi-core`, so for every SBI and TMF server and client.

- The files are looked at once a second, and used when they changed. A key that is not the certificate's, or a file that does
  not parse, is not used: the earlier set stays, with a warning in the log.
- A server uses the new files for new connections. On an open one it checks the peer again at the next request, against the
  new CA and revocation list. A peer that is not trusted any more loses the connection, and the request is not carried out.
  Any other peer gets its answer with a GOAWAY and connects again.
- A client closes its idle connections and opens new ones. It gives the certificates to curl from memory, so that curl does
  not read a certificate and a key that do not belong together.
- Setting `tls_crl_path`: a revocation list that servers and clients check their peers against. Not set: no check, as before.
  A list that is out of date refuses every peer (TS 33.310 5.2.2.2: a check that cannot be made is an error).
- `nrf-jwt/public.pem` can hold several keys, and a token of any of them is good. The NRF signs with the key that is in
  `private.pem` now.
- A 401 for a token that the NF has in a cache, also one that its code put on the request: a new token is fetched and the
  request sent once more. Not when the token is younger than 5 seconds. A relay does not do it for a token of somebody else.
- A warning in the log, once an hour, from 30 days before the NF's certificate ends.
- `scripts/rotate-lab-pki.sh` changes certificates, the CA and the token key in the right order, and revokes.

**Rejected alternatives.**

- A signal or an admin request to reload: needs a step at every NF, and Kubernetes updates the mounted files by itself.
- inotify: does not see a Secret that Kubernetes swaps by a link without extra care. A look each second costs four `stat`s.
- A `kid` in the token header: the YAML and TS 33.501 do not ask for it, and there are two keys at most.
- OCSP: needs a responder. TS 33.310 allows a list or OCSP.

**Not done (disclosed).**

- The lawful-interception links (`libs/li-core`), Diameter, Valkey, PostgreSQL, Kafka, Keycloak and the operator GUI's own
  listener read their files at the start.
- The SEPP's trust anchors for N32 are read at the start. Its own certificate is not.
- The CCF's own CA and credential keys (CAPIF) are read at the start.
- A peer whose certificate runs out during a connection is refused at its next connection, not on the open one.
- An idle connection of a removed peer stays open until its next request, which is refused.
- No automatic enrolment (ACME, TS 33.310 annex J).
- The CA cannot be changed by the script while a revocation list is in use.
- Not tried on Kubernetes.

**Verified.** `tests/integration/test_sbi_credentials.cpp` (7): 165,460 requests of 8 threads while the certificates of both
sides and the CA changed, none failed and none carried out twice; a removed CA on an open connection; revocation; both token
keys. `scripts/test/credentials-in-containers.sh`: eight real NFs and a UERANSIM phone; new certificates, token key and CA; 286
of 286 pings answered, 23 sessions set up meanwhile, no refusal between NFs; the peer of the old CA and the revoked one were
refused. Its first run found that the AMF kept a withdrawn token; that is why a refused token is now replaced.

