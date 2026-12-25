# The v0.4.0 load run on TESTMASTER

100,000 customers, 30 million CDRs, consumer and enterprise, every service and bundle of the README (ADR-0744, ADR-0857).
The core is the v0.4.0 tag, unchanged. The tools here come from the branch that has this file.

## Customers

100,000 customers, IMSI 999700000000001 up, number 99970000000001 up. Which bundle a customer has depends on the position, so each
100 customers in a row have the whole mix; the 250 phones of UERANSIM are the first 250.

| Bundle | Customers | Of the 250 phones | Segment | README product |
|---|---|---|---|---|
| Data 10 GB | 20,000 | 60 | consumer, prepaid | Data bundle |
| Combo voice, SMS and data | 23,000 | 69 | consumer, prepaid | Voice + data bundle |
| SMS 1000 | 5,000 | 15 | consumer, prepaid | Service-unit bundle |
| 100 minutes | 10,000 | 22 | consumer, prepaid | Time-based bundle |
| Family, 4 share one balance | 12,000 (3,000 families) | 24 | consumer, prepaid | Shared / family bundle |
| Data with speed steps | 10,000 | 20 | consumer, prepaid | Tiered / fair-use throttling |
| Business Combo | 10,000 | 20 | enterprise, postpaid | Voice + data, postpaid |
| Business slice | 5,000 | 10 | enterprise, postpaid | Slice-scoped bundle |
| Business with roaming | 5,000 | 10 | enterprise, postpaid | Roaming bundle |

Prepaid: 80,000 customers with EUR 1,000,000 each, so no one runs out. Postpaid: 20,000.

## Traffic

| Service | How | What is real |
|---|---|---|
| Data (5G) | 250 UERANSIM phones, ping | radio side simulated; AMF, SMF, UPF, PCF, CHF real |
| Voice media over 5G | the phones' IMS session, simulated RTP | as above; no SIP |
| VoNR, VoLTE | `service-traffic-gen`, Diameter Ro | charging only |
| 3G, 2G calls | `service-traffic-gen`, CAP | charging only |
| SMS | `service-traffic-gen` as AMF and phones | SMSF, SMSC, UDM, UDR and CHF real; phones simulated |
| Roaming data | `roaming_sessions.py`, Nchf | charging only |

A call or SMS gives about 3.2 CDRs. At 30 a second that is about 97 CDRs a second, next to about 70 from the phones' data
in the v0.3.3 run: 30 million in about 50 hours. At 100 CDRs a second in all it is about 83 hours. The CPU of the machine
(8 cores, busy in the v0.3.3 run) is the likely limit; step 5 measures the rate it holds. In v0.4.0 the balance service
answers on several threads (ADR-0808), the CHF does not wait for Doris (ADR-0889) and loads records in bulk (ADR-0892), which
v0.3.3 did not. A request that reports two services gives two CDRs now, in v0.3.3 one of them was lost: compare the counts with
that in mind.

## Steps

Stop at a step that does not pass. Each `$RUN` is a new folder outside the repository.

1. **Before.** The previous run has ended, its evidence is saved, and its CDRs, balances and logs are deleted. Then:
   - The Compose lab and the run use the same ports, so stop the lab's containers and keep its volumes. If the lab is there to try the
     upgrade and rollback, do that first, and delete the previous run's data after it.
   - The lab's images do not contain the programs of the run: they are a second build.
   - Build the tag, with smsf, smsc and `service-traffic-gen`. Delete `vendor/UERANSIM` and run
     `simulators/ransim/fetch-and-build.sh` again: the phones of v0.4.0 need the newer simulator.
   - Settings: v0.4.0 has many new ones. Take this version's, with the machine's own changes carried over, into a new folder
     that is the machine's settings folder from then on. It names what a person has to look at:

     ```sh
     python3 scripts/lab/carry_settings.py --old v0.3.3 --machine <the machine's settings folder> --out <new folder>
     ```

   - The SMF and the NRF keep their state in Valkey now and need its passwords: `scripts/gen-lab-pki.sh smf nrf`, then restart Valkey.
   - Doris: apply `nfs/chf/schema.doris.sql` and `schema.features.doris.sql`, then `deploy/db/doris/migrate-cdr-key.sh` (it changes nothing in
     a new table). PostgreSQL: all files of `deploy/db`, as the lab's upgrade does.
   - Customers without a price or without balance get no data at all (ADR-0891). The bundles below give both to everyone.
   - PostgreSQL (charging): `max_connections=300`, `log_autovacuum_min_duration=10s`.
   - A PostgreSQL for the SMSC (`database_url` in `config/smsc.json`, port 5440), restarted automatically.
   - The machine's config folder also has `smsf.json` and `smsc.json`, with its ports. The start and watch scripts know
     smsf, smsc and the generator.
   - The phones' settings use IMSI 999700000000001 to 999700000000250, slice 1-000001. The check scripts of the last run filter
     on its IMSIs: change them too.
   - `iperf3` is installed (needs the administrator; done on 2026-12-24).
2. **Bundles and settings.** With the NRF, UDR, UDM and the BSS services up:

   ```sh
   ARGS="--first-imsi 999700000000001 --count 100000"
   python3 scripts/e2e-voice/seed_bundles.py catalog --out $RUN/ids.json
   python3 scripts/e2e-voice/seed_bundles.py settings --ids $RUN/ids.json --config-dir $RUN/config \
       --base-dir <the machine's config folder> $ARGS --first-msisdn 99970000000001 --per-second 10
   ```

   Start provisioning, chf and smsf with `PROVISIONING_CONFIG_FILE`, `CHF_CONFIG_FILE` and `SMSF_CONFIG_FILE` set to the
   files in `$RUN/config`. The CHF keeps its records on disk until Doris has them, in `$RUN/cdr-journal`. The ports in them, and those of the traffic, are the ones of `--base-dir`. If the start script sets
   `CHF_CDR_BATCH_SIZE`, that value counts and not the file's. Where the ports are not the shipped ones, set `CATALOG_BASE`,
   `PROVISIONING_BASE`, `NRF_BASE` and `CHF_BASE` for the scripts.
3. **Customers.** `SIM_K` and `SIM_OPC` are the lab test keys of the phones' settings file.

   ```sh
   python3 scripts/e2e-voice/seed_bundles.py customers --ids $RUN/ids.json $ARGS --first-msisdn 99970000000001
   python3 scripts/e2e-voice/seed_bundles.py shared-balances $ARGS | psql <charging database> -q -v ON_ERROR_STOP=1
   ```

   Pass: 100,000 onboarded, 0 failed. To resume, add `--start` with the number already done.
4. **Pilot, one hour.** 20 phones with data and media (`pilot.sh`), 10 calls and SMS a second, then roaming sessions:

   ```sh
   service-traffic-gen $RUN/config/service-traffic.json
   python3 scripts/e2e-voice/roaming_sessions.py $ARGS
   ```

   **Speed steps:** before other traffic, on one phone with that bundle (IMSI 999700000000071 is the first). Measure its
   speed before any limit; if that is below 100 Mbps, the 100 Mbps step proves nothing and is reported so. Then
   use 1 GB (100 Mbps from there), 2 GB (10 Mbps, about 14 minutes) and 3 GB (1 Mbps, a short sample), both directions.
   The UPF limits both directions of these phones in user space (ADR-0846). Then stop all traffic and check the charges (below).
5. **Rate.** 250 phones, then 10, 20, 30 and 60 calls and SMS a second for 20 minutes each. Take the highest rate without
   failed calls, new CHF timeouts or a growing delay.
6. **Main run** to 30,000,000 CDRs. Every hour: CDRs, rate, failed and refused calls, SMS delivered, timeouts, restarts,
   memory of each NF, disk.
7. **After.** Stop the traffic, wait until no session is open, check the charges, make the bills of 100 enterprise customers
   and compare each with its CDRs. Keep the evidence.

**Check the charges** (steps 4 and 7): `check_charges.py --help` has the two queries.

```sh
python3 scripts/e2e-voice/check_charges.py $ARGS --cdrs $RUN/cdrs.tsv --balances $RUN/balances.tsv
```

## Pass

| Check | Limit |
|---|---|
| CDRs in Doris | 30,000,000 or more |
| Customers onboarded | 100,000 |
| Missing CDRs (`chf_cdr_sequence_gap_total`) and lost rows | 0 |
| Charges and balances that differ from the customer's bundle | 0 |
| Seconds and SMS charged against the generator's report | equal |
| SMS sent and not delivered | 0 |
| Failed or refused calls | 0, or each one explained |
| Bills that differ from the CDRs | 0 of 100 |
| NF restarts | 0 |
| Data beyond the granted amount (UPF usage above the grants of a session) | 0 octets |
| Speed at each step | not above 100, 10 and 1 Mbps |

## Not in this run

- 4G, 3G and 2G radio, real phones and SIP calls under load. At most 250 phones are attached at once.
- Settlement with roaming partners and delivery of bills: not built.
- Prices by UPF or DNN, day passes, and one allowance shared by data and minutes: tested in CI, not here.
- It says nothing about production capacity.
