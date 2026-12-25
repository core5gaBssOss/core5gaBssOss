# Phones on Wi-Fi: N3IWF and TNGF

A phone without a 5G radio reaches the core through a gateway (TS 23.501 4.2.8.2). The project has both kinds
([ADR-0887](../decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md)):

| Program | For | How the phone gets in |
|---|---|---|
| `n3iwf` | Wi-Fi that the operator does not trust: home, hotel | over the internet, IPsec to the gateway (NWu) |
| `tngf` | the operator's own or a partner's Wi-Fi | the access point asks the gateway over RADIUS, then IPsec without encryption (NWt) |

```
phone ==IPsec== N3IWF or TNGF --N2 (NGAP)-- AMF
                      |
                      +---------N3 (GTP-U)-- UPF -- data network
```

## Start one

It needs Linux with IPsec (`esp4`, `xfrm_user`), `/dev/net/tun`, the capabilities `NET_ADMIN` and `NET_RAW`, and **a network
namespace of its own** (a container has one): at its start it removes all IPsec settings that it finds there. The Compose lab
starts both; there the IKE ports are not published on the host.

Settings that you have to look at (`config/n3iwf.json`, `config/tngf.json`, or the operator screens):

| Setting | Value |
|---|---|
| `amf_hosts`, `amf_port` | the AMF on N2; a second one is used when the first does not answer |
| `mcc`, `mnc`, `n3iwf_id` or `tngf_id`, `supported_areas` | as planned for this gateway; the AMF's `supported_slices` has to contain its slices |
| `ike_address`, `n3_address` | the gateway's address for phones and for the UPF; `auto` takes the one towards the AMF |
| `ike_identity` | the name in the gateway's certificate, which phones check; `auto` takes the address |
| `certificate_path`, `private_key_path` | N3IWF only |
| `access_points` | TNGF only: address of each access point and the file with its RADIUS secret. The access point uses WPA2-Enterprise with this RADIUS server, port `radius_port` |
| `inner_network`, `max_phones` | the addresses that phones get inside IPsec; they never leave the gateway. The first 32 are the gateway's |
| `ike_algorithms`, `esp_algorithms` | what is allowed, the preferred first: `aes128-gcm` `aes256-gcm` `aes128-cbc` `aes256-cbc` `null`; `sha256` `sha384` `sha1`; `ecp256` `ecp384` `x25519` `modp2048` |
| `narrow_traffic_selectors`, `gre_protocol_type` | `true` for phones that use the GRE and the policies of the Linux kernel, as free5GC's; both leave the letter of TS 24.502 |
| AMF: `nas_security.ciphering_priority` | add `NEA0` at the end when the phones offer nothing else on Wi-Fi, as free5GC's does. NAS is then encrypted by IPsec up to the gateway only, and N2 needs its own protection (TS 33.501 9.2) |

The AMF logs `N3IWF 0001: untrusted non-3GPP access` or `TNGF 00000001: trusted non-3GPP access` when it has accepted one, and
the metric `n3iwf_n2_ready` (`tngf_n2_ready`) is 1.

## When it does not work

| Log or metric of the gateway | Cause |
|---|---|
| `offers no algorithms that are allowed here` | the phone is older than the defaults: extend `ike_algorithms` |
| `it offers no ESP algorithms that are allowed` | the same for `esp_algorithms` |
| `has a wrong AUTH` | the phone and the core have different keys, or on the TNGF the phone's identity is not known any more |
| `radius_dropped` counts | an access point that is not in `access_points`, or another secret |
| Connected, but no traffic; `dropped_packets` counts | the phone uses a QoS flow that the session does not have |
| Connected, replies arrive at the phone and get lost there | try `gre_protocol_type` |

## Another vendor's gateway

Any N3IWF or TNGF with N2 and N3 of 3GPP can be used instead; free5GC's `n3iwf` v1.3.7 was tried
([ADR-0884](../decisions/ADR-0884-a-phone-registers-over-an-untrusted-network-through-another.md)).

## What to expect

| Event | What happens |
|---|---|
| The phone registers | SUCI or 5G-GUTI, 5G AKA, then IPsec, then the Registration Accept |
| A session | as on a gNB; the charging and the policy see RAT type `WLAN`, on trusted Wi-Fi `TRUSTED_N3GA` |
| The Wi-Fi is away for some seconds | nothing: the traffic goes on when it is back |
| The Wi-Fi is away longer than the gateway waits (`liveness_seconds`, then the repetitions) | the gateway asks for the release, the session stays without user plane, nobody pages the phone |
| The phone registers anew | its old connection and its old sessions are ended and charged, then it gets new ones |
| The phone changes between Wi-Fi and gNB | it registers anew and its sessions end; no session moves over |

## Limits

No rekeying, IPv4 only outside and inside of IPsec, no change of the phone's address, one access at a time. The whole list is in
[ADR-0887](../decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md).

## Test

```sh
scripts/test/build-n3iwf-peers.sh ~/n3iwf-peers     # free5GC's phone and N3IWF, needs Docker and the internet
scripts/test/n3iwf-in-containers.sh build ~/n3iwf-peers              # GATEWAY=free5gc for theirs

sudo modprobe mac80211_hwsim radios=0               # simulated Wi-Fi, once after each start of the machine
scripts/test/build-tngf-peers.sh ~/tngf-peers
scripts/test/tngf-in-containers.sh build ~/tngf-peers
```

They need the `gre` and `xfrm_interface` modules of the Linux kernel on the host, for the phone, and take about a minute each. The
phone for trusted Wi-Fi is built with two corrections, see [ADR-0887](../decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md).
