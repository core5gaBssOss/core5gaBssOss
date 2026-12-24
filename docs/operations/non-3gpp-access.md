# Phones on Wi-Fi: connecting an N3IWF

A phone on a network that the operator does not trust (a home or hotel Wi-Fi) reaches the core through an **N3IWF**
(TS 23.501 4.2.8.2). This project does not contain one. Any N3IWF with N2 and N3 of 3GPP can be connected; free5GC's `n3iwf`
v1.3.7 was tried ([ADR-0884](../decisions/ADR-0884-a-phone-registers-over-an-untrusted-network-through-another.md)).

```
phone ==IPsec (NWu)== N3IWF --N2 (NGAP)-- AMF
                        |
                        +----N3 (GTP-U)-- UPF -- data network
```

## Settings

| Where | Setting | Value |
|---|---|---|
| N3IWF | AMF address | `ngap_bind_address` and `ngap_bind_port` of the AMF (`config/amf.json`) |
| N3IWF | PLMN, TAC, slices | those of the core: the lab has 999/70, 000001, SST 1 SD 000001 |
| N3IWF | address on N3 | one that the UPF reaches; the SMF learns it with each session |
| AMF | `supported_slices` | contains the slices of the N3IWF |
| AMF | `nas_security.ciphering_priority` | add `NEA0` at the end when the phones offer nothing else on Wi-Fi, as free5GC's does. NAS is then encrypted by IPsec up to the N3IWF only, and N2 needs its own protection (TS 33.501 9.2) |

There is no switch for the access itself: the AMF knows an N3IWF by its NG Setup and logs
`N3IWF 0087: untrusted non-3GPP access`.

## What to expect

| Event | What happens |
|---|---|
| The phone registers | SUCI or 5G-GUTI, 5G AKA, then IPsec, then the Registration Accept |
| A session | as on a gNB; the charging and the policy see RAT type `WLAN` |
| The Wi-Fi is away for some seconds | nothing: the traffic goes on when it is back |
| The Wi-Fi is away longer than the N3IWF waits | the N3IWF asks for the release, the session stays without user plane, nobody pages the phone |
| The phone registers anew | its old connection and its old sessions are ended and charged, then it gets new ones |
| The phone changes between Wi-Fi and gNB | it registers anew and its sessions end; no session moves over |

## Test

```sh
scripts/test/build-n3iwf-peers.sh ~/n3iwf-peers     # free5GC's N3IWF and phone, needs Docker and the internet
scripts/test/n3iwf-in-containers.sh build ~/n3iwf-peers
```

The test needs the `gre` and `xfrm_interface` modules of the Linux kernel on the host. It takes about a minute.
