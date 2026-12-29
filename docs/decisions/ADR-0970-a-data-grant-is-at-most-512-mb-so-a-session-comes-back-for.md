## ADR-0970: a data grant is at most 512 MB, so a session comes back for the next part

**Date:** 2026-12-29. **Status:** Accepted (user-directed).

**Context.** The CHF granted what a price is for in one piece: 10 GB for the 10 GB bundle. The SMF then has nothing to report until most of it is used, so nothing learns of the usage in between. In the v0.4.0 test a session with 100 MB grants was slowed by the analytics within the session, and one with the 10 GB bundle was not. The whole price was also held on the balance until the session ended.

**Decision:** The CHF grants at most `max_volume_grant_megabytes` (512, that is 512,000,000 octets) at once, on N40 and on Gy. The session comes back for the next part, and its speed can be changed from then on.

- The money held is the same share of the price, so the price per octet stays the catalogue's. A part costs a whole number of micro-units of money (ADR-0445), so that many parts add up to the price exactly. A part that is worth less than one micro-unit keeps the price per octet instead.
- The limit holds before the predictive quota sizing (ADR-0074) and after it: the model cannot exceed it.
- A price for less than the limit is granted as before. 0 means no limit, which is the behaviour until now. A configuration without the setting has 512.
- It is on the CHF's operator screen, and listed under N40 in `docs/REFERENCE_POINTS.md`.
- It holds for every data price, not only for those with speed steps: the analytics can slow any session.
- `product_round.py` reports at each grant, as the SMF does. Before, its 10 GB case used all in one report.

**Rejected alternatives.**

- *Prices for 512 MB in the catalogue in place of 10 GB.* It works without new code, but the product is then no longer what was sold, and each offering has to be changed.
- *Validity-Time only.* The session comes back after a time, not after an amount: at 200 Mbit/s 10 GB are used in under 7 minutes.

**Limits.**

- Prices with `unitPooling` (data, minutes and SMS as one) are not limited: a call paid from the data allowance reports seconds, and its client does not come back at a number of octets. A session of such a bundle is slowed only when it reports for another reason.
- A client that uses more than it was granted is charged for what was granted, as before. `tools/cdr-traffic-gen` does not follow its grants.
- A long session writes one more CDR row for each part.
- The burst is seen after up to one part, plus the refresh of the analytics and its notification interval.

**Verified.** On the build machine, 2026-12-29:

- `LimitedGrant` tests: parts, whole micro-units, no limit, free bundles, prices below one micro-unit.
- `products-in-containers.sh` with the shipped 512 MB: 107 cases, 642 customers, 0 wrong charges, 107 bills, 0 wrong. Using all of the 10 GB bundle costs EUR 10.00 and 5.00.
- `analytics-in-containers.sh`, one price for 10 GB, granted 2 MB at a time to keep the test short: a session in use was held to 3.8 Mbit/s by a limit of 4 Mbit/s, and got its speed back. With `MAX_GRANT_MB=0` (no limit) the same test fails: nothing is reported during the session.

With parts of 2 MB that phone reached 22 Mbit/s in place of 60, because it waits for each new grant; that is why the limit is not small.

On the test machine, 2026-12-29, with 512 MB:

- The 107 cases for 21,400 customers, and a trial with 214: 0 wrong; 201 shared bills and 100 enterprise bills, 0 wrong.
- Speed of a session of 3.2 GB on the 10 GB bundle: 186.8 Mbit/s, and 186.8 without the limit. One run each; the simulated radio gives about 200, so higher speeds are not shown. The SMF reported every 409.6 MB (80 % of a part).
- The PCF's 5 Mbps rule slowed a running session of the 10 GB bundle from 194.2 to 4.7 Mbit/s, 62.6 seconds and 1.53 GB after the burst began, judged by the average of the day and not by a trained model.
- The octets of the UPF, the CHF and the CDRs are equal; no CDR is missing or stored twice.
