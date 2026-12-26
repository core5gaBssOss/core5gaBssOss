# Slice limits: one or several NSACFs, and roamers

The NSACF limits how many phones and data sessions a slice has. All settings are in `config/nsacf.json`, and on the operator screen of the NSACF.
Decision and limits: [ADR-0914](../decisions/ADR-0914-one-slice-limit-for-several-nsacfs-and-for-roamers-n99-and.md).

## One NSACF

Set the numbers under `slices`. Leave the other settings as they are.

## Several NSACFs, one per service area (N99)

1. Choose one NSACF as the primary. Under `slices`, give it the numbers for the whole network.
2. On the primary, list the areas of the other NSACFs in `primary.service_areas`. Leave its `primary_nsacf_base_url` empty.
3. On each other NSACF, set `nsac_service_area` to its area and `primary_nsacf_base_url` to the address of the primary. Its own numbers under `slices` are not used.
4. Point the AMF and SMF of each area to the NSACF of that area (`nsacf_base_url`).

| Setting of `primary` | What it does |
|---|---|
| `ues_per_request`, `pdus_per_request` | How much one answer adds to a share. A small number spreads a slice better, a large one means fewer questions. |
| `reserved_percent` | The part of the UEs that is kept for phones that move between areas |
| `rebalance_seconds` | How often the primary looks for unused shares |

## Roamers (N97)

Both networks set `home_plmns` and an entry for the other network in `roaming_partners`.

- The visited network sets `nsacf_base_url` to the partner's NSACF. That NSACF says how many of its customers are admitted here.
- The home network sets, per slice, what the partner may admit: `first_ues` and `first_pdus` at once, `max_ues` and `max_pdus` as the most with assistance.

A network without an entry gets nothing. Our AMF and SMF do not send the details of a roamer yet, so in our own network N97 has no effect yet.
