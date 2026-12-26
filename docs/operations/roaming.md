# Roaming partners

What to set so that this network and another one can work together. So far this covers the NRFs (N27) and the slice limits (N97).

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

## Slices

See [Slice limits](slice-limits.md), section Roamers.
