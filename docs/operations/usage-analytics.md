# From charging records to a policy: usage analytics

The NWDAF learns from the charging records what each subscriber normally uses. When one uses many times that, it tells the PCF,
and the PCF can lower the speed of that subscriber's sessions for a while
([ADR-0885](../decisions/ADR-0885-charging-records-become-usage-features-a-model-and-a-policy.md)).

```
CHF --charging records--> Doris --usage per window--> NWDAF (MTLF) trains --model--> ADRF
                                          |                                           |
                                          +------------> NWDAF (AnLF) judges <--------+
                                                              |  N23: ABNORMAL_BEHAVIOUR
                                                              v
                                                             PCF --N7: session AMBR--> SMF --N4--> UPF
```

## Settings

All of them are in the operator screens too (NWDAF and PCF).

| Where | Setting | Meaning |
|---|---|---|
| NWDAF | `usage_model.enabled` | off: only the statistics of the day |
| NWDAF | `usage_model.usage_reporting_mode` | **the same as `usage_reporting_mode` of the SMF.** If they differ, every amount is wrong |
| NWDAF | `window_seconds`, `refresh_seconds`, `lookback_seconds` | length of a window (300), how often it is computed (60), how late a record may come (900) |
| NWDAF | `abnormal_ratio`, `floor_octets` | reported from this many times the expected usage (5); less than the floor (200 MB per window) counts as the floor, so nothing below 1 GB in 5 minutes is reported by default |
| NWDAF | `accuracy_threshold` | below this accuracy (70 %) the model is not used |
| NWDAF | `min_samples`, `retrain_seconds`, `history_days` | when the first training starts, how often it is repeated, how much history it sees |
| PCF | `nwdaf_base_url` | the NWDAF to ask; empty: none |
| PCF | `analytics_actions` | what to do, see below |

```json
"analytics_actions": [
  { "excepId": "UNEXPECTED_LARGE_RATE_FLOW", "minLevel": 5, "minConfidence": 70,
    "dnns": ["internet"], "holdSeconds": 600,
    "maxSessionAmbr": { "uplink": "5 Mbps", "downlink": "5 Mbps" } }
]
```

Without `maxSessionAmbr` the PCF only logs the report. That is the default. Try the thresholds that way first.

## What to expect

| Event | What happens |
|---|---|
| A new installation | no model until there are `min_samples` windows of usage; the statistics of the day apply |
| A report | the PCF logs `the NWDAF reports ...`; with a limit, the running sessions get it, and new ones have it from the start |
| A spending limit (N28) holds too | the lower of the two |
| No report any more | `holdSeconds` after the last one the session has its own rules again |
| The NWDAF or Doris is away | the same; nobody keeps a limit because of it |
| A large quota | the CHF grants at most 512 MB at once (`max_volume_grant_megabytes`, ADR-0970), so the SMF reports at least that often. With a higher limit, or with a price that pools data, minutes and SMS (it is not limited), the SMF reports usage late, so the burst is seen late. The time from burst to limit is that delay, plus one refresh, plus `notification_interval_seconds` |
| A new model is worse than the one in use | the old one stays; the MTLF logs both accuracies |

## Look at it

```sql
SELECT * FROM chf_features.subscriber_usage WHERE subscriber_identifier = 'imsi-...' ORDER BY window_start DESC LIMIT 20;
```

The NWDAF logs `usage features computed ...` as a warning when a refresh takes longer than its interval: raise
`refresh_seconds`, or give Doris more memory. Days before an upgrade can be computed again with
`python3 tools/chf-features/extract_features.py --date 2026-12-24 | mysql -h127.0.0.1 -P9030 -uroot`.

## Test

```sh
scripts/test/analytics-in-containers.sh build ~/UERANSIM/build
```

A simulated phone, the real NFs, a trained model, a limit and its end: about two minutes, and some more the first time for the
trainer's Python packages.
