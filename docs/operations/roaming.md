# Roaming partners

What to set so that this network and another one can work together. So far this covers the NRFs (N27), the slice selection (N31), the UE policies (N24) and the slice limits (N97).

## The NRFs of both networks

Settings of the NRF, in `config/nrf.json` or on its operator screen ([ADR-0915](../decisions/ADR-0915-the-nrfs-of-two-networks-work-together-n27.md)):

| Setting | Value |
|---|---|
| `home_plmns` | The PLMNs of this network |
| `sepp_base_url` | The address of this network's SEPP, for example `https://sepp:7820` |
| `sepp_certificate_names` | A name in the certificate of this network's SEPP |
| `partner_networks` | One entry per partner: its `plmn`, and `nrf_api_root`, the name of its NRF such as `https://nrf.5gc.mnc071.mcc999.3gppnetwork.org:7777` |

Settings of the SEPP, in `config/sepp.json`:

1. Add the partner's SEPP under `peers` and its certificate authority under `trust_anchors`.
2. Under `local_nf_routes`, add the name of our NRF as the partner knows it, with its address in this network. Add each function that gets notifications from the partner in the same way.

The partner does the same with the values of this network.

Leave `sepp_base_url` empty only in a laboratory: without the SEPP, the NRF cannot tell where a request comes from.

## The slice of a home routed session

Settings of the NSSF, in `config/nssf.json` or on its operator screen ([ADR-0916](../decisions/ADR-0916-the-nssfs-of-two-networks-work-together-n31.md)). `home_plmns`, `sepp_base_url` and `sepp_certificate_names` are as for the NRF.

| Setting | Value |
|---|---|
| `partner_networks` | One entry per partner: its `plmn`, and `nssf_api_root`, the name of its NSSF |
| `inter_plmn_nrf_api_root` | The name of our NRF as partners know it. While it is empty, partners get no answer |
| `inter_plmn_fqdn` | The name of our NSSF as partners know it |

The NRF needs the same partner, because it gets the token there. In the SEPP, add the name of our NSSF under `local_nf_routes`.

## The policies of a visiting phone

A visiting phone gets its UE policies, for example for V2X, from its home network. Settings of the PCF, in `config/pcf.json` or on its operator screen ([ADR-0918](../decisions/ADR-0918-the-pcfs-of-two-networks-work-together-n24.md)). `home_plmns`, `sepp_base_url` and `sepp_certificate_names` are as for the NRF.

| Setting | Value |
|---|---|
| `partner_networks` | One entry per partner: its `plmn`, and `pcf_api_root`, the name and port of its PCF |
| `inter_plmn_fqdn` | The name of our PCF as partners know it. The partner's PCF sends its policies there, on the PCF's own port |

The NRF needs the same partner. In the SEPP, add the name and port of our PCF under `local_nf_routes`.

## Slices

See [Slice limits](slice-limits.md), section Roamers.
