# A second instance

ADR-0888. When an instance of a network function dies, the others go on at a second one. This page says how to set that
up, with the CHF as the example, because that is where money is at stake.

## What the instances share

Both must have the same state. For two CHFs that is

- the same Valkey (`redis_url`): the sessions, what is granted, and the answers already given;
- the same balance system, product catalogue and Doris;
- the same `settlement_*` settings and PostgreSQL.

Each has its own `port`, `metrics_bind_address`, `diameter_port`, `cap_port` and `cdr_journal_dir`. **Never give two CHFs one
journal directory.**

## What the others need

In each NF that calls the CHF (SMF, PCF, AMF, SMSF), on its page of the operator screens or in its file:

```json
"sbi_alternatives": [
  {"api_root": "https://chf-1:7784", "alternatives": ["https://chf-2:7784"], "answer_timeout_ms": 3000}
]
```

`api_root` is the address that the NF uses today, such as its `chf_base_url`. The certificate of the second instance must
have the name or address in `alternatives`. The setting is read at start.

## What happens

| The first instance | The caller |
|---|---|
| is gone, its host answers | goes to the second at once |
| hangs, or its host is gone | goes to the second after `answer_timeout_ms`, if the request may be repeated |
| died while it worked on a request | sends it to the second, which finishes it: up to 10 s (`idempotency_claim_seconds`) |
| comes back | stays with the second until that one fails |

The log of the caller says it once: `sbi: https://chf-1:7784 does not answer, requests go to https://chf-2:7784`.

The setting works for each NF, not just the CHF. It is only right for instances that share their state. Tried with a crash: the
CHF.

## Not covered

One Valkey and one PostgreSQL stay a single point of failure in the lab. Diameter and CAP peers have to connect to the
second CHF themselves. More limits are in ADR-0888.

## Try it

`scripts/test/failover-in-containers.sh` has 31 simulated phones with traffic and kills the first CHF; with `FAULT=hang` it
stops it and lets it go on 12 s later. At the end it compares the UPF's octets, the charging records and the balances.
