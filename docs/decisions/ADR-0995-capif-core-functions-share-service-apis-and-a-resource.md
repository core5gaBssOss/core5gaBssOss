## ADR-0995: CAPIF core functions share service APIs, and a resource owner allows an API invoker

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Two operators, or two parts of one, each have a CCF and want applications of one to use APIs of the other
(CAPIF-6e and CAPIF-6, TS 23.222 8.25, TS 33.122 6.13). And some APIs are about a person, for example a location: that person is the
resource owner and has to agree (RNAA, TS 33.122 6.5.3).

**Decision:** **Interconnection.** `peers` in `config/capif.json` names the other CCFs with their address, certificate and
provider domain.

- A service API is shared only when its provider says so, and only with the domains it names (`shareableInfo`). It is
  published, updated and taken back at the peer. It is not passed back to a CCF it came from.
- An application asks its own CCF for a token of the peer's API. The request is passed on, and the peer issues the token, because its servers trust only it.
- A server asks its own CCF about an unknown application; that one asks the peer, and keeps only what it shares.
- A revocation goes both ways, and the application's own CCF tells it.

**Resource owner.** `resource_owner_functions` names the systems that may say what a person allows.

- A token for a person's resources says whose (`resOwnerId`). It is issued only for what the person allowed, by
  client credentials or by an authorization code, with PKCE when negotiated. A code is good once, for 60 s.
- When the person takes it back, every token issued for it ends: the server and the application are told which.
- 3GPP leaves CAPIF-8, the authorization endpoint and the login of the person open. `/capif-resource-owner/v1` is therefore
  this project's own: the operator's customer portal logs the person in and then calls it.

**Verified.** `CapifResourceOwner.*`: consent, a token for that person, levels, the withdrawal told to the server and the application, the
code flow with PKCE, a wrong verifier, a code used twice. `CapifInterconnection.*`: two real CCFs with databases of their own; an API is
shared and another is not, a token comes through the other CCF, a revocation reaches the application, and an API taken back is gone
there. `capif_access_tests` for what is shared with whom.

**Limits.** The server trusts the certificate authority of each peer as much as its own: a dishonest peer could make a
certificate with the identifier of another's application, so `peers` is for partners with a contract. Not built: publishing only categories, a consent over CAPIF-6, a chain of more than two CCFs (not tested), asking a peer for access policies, the
discovery filters of RNAA. There is no portal for the person, only the API for one. While the peer is away, no new token of it is issued; one that was issued holds until it ends. The form
of `resOwnerId` in a form body is not specified: the JSON text and a field `gpsi` are both taken. The code verifier is in TS 33.122 C.3.2 but not in the YAML of TS 29.222.

**Rejected alternatives.** *The own CCF signs tokens for the peer's servers:* each server would have to trust all partners, and
TS 33.122 6.13.3.3 has the peer issue them. *Letting an application say that a person agreed:* it is the one that profits.
