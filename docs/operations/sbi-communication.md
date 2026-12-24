# How the network functions talk to each other

ADR-0883. TS 23.501 Annex E has four models. This page says what a request looks like in each, and what to expect when
something is not there.

| Model | Who finds the target | Who the request goes to | How to set it here |
|---|---|---|---|
| A | nobody: its address is configured | the target | the peer's `*_base_url`; the default |
| B | the sender, at the NRF | the target | for example `smf_selection: "nrf"` of the AMF; the SMF does it for UPFs |
| C | the sender (as in A or B) | the SCP, which forwards it | `scp_base_url`: the SCP's address |
| D | the SCP, at the NRF, for the sender | the SCP, which forwards it | `scp_base_url`, and the peer's `*_base_url` is the SCP's address too |

`scp_base_url` is a setting of each core NF, on its page of the operator screens. Empty, the default: direct.

## What is in the messages

| | Direct (A, B) | C | D |
|---|---|---|---|
| Address | the target's | the SCP's | the SCP's |
| `3gpp-Sbi-Target-apiRoot` in the request | no | the target's apiRoot | no |
| `3gpp-Sbi-Discovery-*` | no | no | `target-nf-type`, `service-names`, `requester-nf-type` |
| `3gpp-Sbi-Access-Scope` | no | no | the scope of the service |
| Access token | the sender's | the sender's, forwarded unchanged | the sender's, for the NF type |
| At the target | | `Via: 2.0 SCP-<fqdn>`; the headers above are gone | the same |
| `Location` in the answer | as the target wrote it | absolute | absolute |
| `3gpp-Sbi-Target-apiRoot` in a 2xx answer | no | if there is no `Location` | the same |
| `3gpp-Sbi-Producer-Id` in a 2xx answer | no | no | the instance the SCP chose |

**Notifications** have `3gpp-Sbi-Callback` with a name after TS 29.500 Annex B. With `scp_base_url` they go through the
SCP to the host of the callback URI. They have no access token, direct or not (TS 33.501 13.4.1.0).

**Always direct:** requests to the NRF and its notifications, and what is no service of the 5G core: TM Forum APIs, the
application's side of the NEF, PFCP, NGAP, Diameter.

## When something is wrong

An error of the SCP has `Server: SCP-<fqdn>`. An error of the target that the SCP forwards has a `Via` header and is not
changed.

| Situation | Direct | Over the SCP |
|---|---|---|
| Target not reachable | the sender's request fails | 504 `TARGET_NF_NOT_REACHABLE` |
| The same, with discovery headers | – | the SCP takes another instance, if the first one cannot have got the request |
| Nobody has the service | the sender finds nobody | 400 `NF_DISCOVERY_FAILURE` |
| Only in another version | – | 400 `INVALID_API` |
| NRF not reachable, or it fails | the sender's discovery fails | 504 `NRF_NOT_REACHABLE`, 502 `NF_DISCOVERY_ERROR` |
| No valid token | 401 of the target | 401 of the target, forwarded |
| The request was at this SCP already | – | 400 `MSG_LOOP_DETECTED` |
| Too many requests at once (`relay_threads`) | – | 503 `NF_CONGESTION` with `Retry-After` |
| SCP not reachable | – | the sender's request fails; it does not go direct instead |

A request that the target may have received is never sent to a second one, except by a sender with `sbi_alternatives` and only
if the request may be repeated ([failover](failover.md)).

## An application moves its traffic

The NEF's `3gpp-traffic-influence` request, TS 23.502 4.3.6:

1. **For one address:** NEF → BSF (`pcfBindings`) → the PCF of that session (`app-sessions` with `afRoutReq`) → SMF.
2. **For a subscriber, a group or everybody:** NEF → UDR (`influenceData`) → every PCF with a subscription → SMF.
3. The PCF asks its `traffic_influence_policies`: which data network, which locations (DNAI), what QoS and charging. A
   location that is not allowed is refused with 403 (way 1) or not acted on (way 2).
4. The SMF adds a UPF at the location as uplink classifier, gives the base station the new uplink tunnel, and takes the
   UPF out again when the last such rule ends. An idle phone is not woken: its path changes when it comes back.

`scripts/test/influence-in-containers.sh` runs this with a simulated phone, also with `indirect=1`.

## Limits

- The SCP asks for no access tokens on behalf of others: that needs Client Credentials Assertions (TS 33.501 13.4.1.3.2),
  which the NRF does not take. A request without a token gets the target's 401.
- Delegated discovery finds an NF by the services it registers at the NRF. The BSF, UDR, PCF and SMF register all of
  theirs. The UDM, AUSF, AMF, CHF and some others register none yet; the SCP answers 400 `NF_DISCOVERY_FAILURE` for them.
- TLS checks the target's name or address. The lab's certificates carry service names, so between containers delegated
  discovery needs certificates with the addresses (as in ADR-0870).
- Notifications to default notification subscriptions (TS 29.500 6.10.3.3), several SCPs in a row, routing bindings and
  `3gpp-Sbi-Nrf-Uri` are not built. `Nscp_EventExposure` keeps subscriptions but sends no reports.
