# The load run of a release

What each release must test, and how many customers and CDRs each case has: [`RELEASE_TEST_PLAN.md`](../../docs/RELEASE_TEST_PLAN.md), which grows with every release.

100,000 customers, 2 million CDRs, consumer and enterprise, every product of the README (ADR-0744, ADR-0857, ADR-0967).
The run was planned for 30 million; the user set 2 million on 2026-12-29, while it ran.
The core is the commit of main that becomes v0.4.0: the run comes first, the tag after it. A fix made after the run is named in the
release notes, with what was tested again. The tools here come from the branch that has this file.

## Customers

100,000 customers, 50,000 consumer and 50,000 enterprise, IMSI 999700000000001 up, number 99970000000001 up. Which bundle a customer has depends on the position, so each
100 customers in a row have the whole mix; the 250 phones of UERANSIM are the first 250.

| Bundle | Customers | Of the 250 phones | Segment | README product |
|---|---|---|---|---|
| Data 10 GB | 10,000 | 30 | consumer, prepaid | Data bundle |
| Combo voice, SMS and data | 12,000 | 36 | consumer, prepaid | Voice + data bundle |
| SMS 1000 | 4,000 | 12 | consumer, prepaid | Service-unit bundle |
| 100 minutes | 6,000 | 18 | consumer, prepaid | Time-based bundle |
| Family, one balance for four | 8,000 | 24 | consumer, prepaid | Shared / family bundle |
| Data with speed steps | 10,000 | 30 | consumer, prepaid | Tiered / fair-use throttling |
| Business Combo | 16,000 | 32 | enterprise, postpaid | Voice + data, postpaid |
| Business shared, one balance for ten | 20,000 | 40 | enterprise, prepaid | Enterprise shared bundle |
| Business slice 1-000001 | 7,000 | 14 | enterprise, postpaid | Slice prices (S-NSSAI) |
| Business with roaming | 7,000 | 14 | enterprise, postpaid | Roaming bundle |

Prepaid: 70,000 customers with EUR 1,000,000 each, so no one runs out. Postpaid: 30,000. Four people of a family and ten employees of a department share a balance.

**The run of v0.4.0** began with the mix before this one: 80,000 consumer and 20,000 enterprise customers, without the shared business bundle. Its checks need its own
`bundles.json`, of commit `dea7918f`: give it with `--bundles`.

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

The NSACF admits 100 phones and 200 sessions at once to slice 1-000001 (`config/nsacf.json`, `max_ues` and `max_pdus`);
the next phone is refused with cause 69. For more phones raise both, run `make lab-config` and restart the NSACF.

## Steps

Stop at a step that does not pass. Each `$RUN` is a new folder outside the repository.

1. **Before.** The previous run has ended, its evidence is saved, and its CDRs, balances and logs are deleted. Then:
   - The Compose lab and the run use the same ports, so stop the lab's containers and keep its volumes. If the lab is there to try the
     upgrade and rollback, do that first, and delete the previous run's data after it.
   - The lab's images do not contain the programs of the run: they are a second build.
   - Build that commit, with smsf, smsc, nwdaf, adrf and `service-traffic-gen`. Delete `vendor/UERANSIM` and run
     `simulators/ransim/fetch-and-build.sh` again: the phones of v0.4.0 need the newer simulator.
   - Settings: v0.4.0 has many new ones. Take this version's, with the machine's own changes carried over, into a new folder
     that is the machine's settings folder from then on. It names what a person has to look at:

     ```sh
     python3 scripts/lab/carry_settings.py --old v0.3.3 --machine <the machine's settings folder> --out <new folder>
     ```

   - `udr.json`: set `test_data` to `false` before the customers are loaded. With `true`, as shipped for the lab, each start of the UDR
     gives customers 1 and 2 the keys and data of the test subscribers (ADR-0952).
   - The SMF and the NRF keep their state in Valkey now and need its passwords: `scripts/gen-lab-pki.sh smf nrf`, then restart Valkey.
   - Doris: apply `nfs/chf/schema.doris.sql` and `schema.features.doris.sql`, then `deploy/db/doris/migrate-cdr-key.sh` (it changes nothing in
     a new table). PostgreSQL: all files of `deploy/db`, as the lab's upgrade does.
   - Customers without a price or without balance get no data at all (ADR-0891). The bundles below give both to everyone.
   - PostgreSQL (charging): `max_connections=300`, `log_autovacuum_min_duration=10s`, `max_wal_size=4GB`, `log_checkpoints=on` (ADR-0991: a checkpoint forced by
     the default of 1 GB came together with 53 late calls on 2026-12-30).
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

   Without `--limit`, `roaming_sessions.py` stops after 500 sessions; give the number of roaming customers for all of them.

   **Speed steps:** before other traffic, on one phone with that bundle (IMSI 999700000000071 is the first). Measure its
   speed before any limit; if that is below 100 Mbps, the 100 Mbps step proves nothing and is reported so. Then
   use 1 GB (100 Mbps from there), 2 GB (10 Mbps, about 14 minutes) and 3 GB (1 Mbps, a short sample), both directions.
   The UPF limits both directions of these phones in user space (ADR-0846).

   **Faults:** the two that the v0.3.3 run had. Both under data traffic, with the times noted:

   - Stop Doris for 5 minutes. In that time kill the CHF (`SIGKILL`), start Doris, then the CHF: it does not start without Doris.
   - Stop balance-management for 15 seconds with `SIGSTOP`, then `SIGCONT`, five times, a minute apart: the SMF repeats its requests.

   Then stop all traffic, wait until no session is open, check the charges and the octets (below). The main run starts only if both are right.
5. **Rate.** 250 phones, then 10, 20, 30 and 60 calls and SMS a second for 20 minutes each. Take the highest rate without
   failed calls, new CHF timeouts or a growing delay.
6. **Main run** to 2,000,000 CDRs, about 8.5 hours at 65 a second. After the release, if there is time before the next one, 8,000,000 more. Every hour: CDRs, rate, failed and refused calls, SMS delivered, timeouts, restarts,
   memory of each NF, disk.
7. **After.** Stop the traffic, wait until no session is open, check the charges, make the bills of 100 enterprise customers
   and compare each with its CDRs. Keep the evidence.
8. **Product round**, in every run, also at a stop in between, with the traffic stopped and the same programs. All roaming customers
   (`roaming_sessions.py --limit 5000`), the three speed steps on a customer who has used nothing yet, and all product cases, each for 100 consumers and 100 enterprise customers
   (IMSIs 999700900000001 to 999700900050000 with 250 cases, about 4 minutes, measured on another machine):

   ```sh
   python3 scripts/e2e-voice/product_round.py shared-balances --first-imsi 999700900000001 | psql <charging database> -q -v ON_ERROR_STOP=1
   python3 scripts/e2e-voice/product_round.py run --first-imsi 999700900000001 --first-msisdn 99971000000001 --out $RUN/expected.json
   python3 scripts/e2e-voice/product_round.py check --expected $RUN/expected.json --cdrs $RUN/round-cdrs.tsv --balances $RUN/balances.tsv
   python3 scripts/e2e-voice/product_round.py bills $ARGS --cdrs $RUN/bills.tsv --period-start "2026-12-29 03:18:54" --period-end "2026-12-30 00:00:00"
   python3 scripts/e2e-voice/product_round.py shared-bills --expected $RUN/expected.json --period-start "2026-12-29 03:18:54" --period-end "2026-12-30 00:00:00"
   ```

   Then the patterns of use, on other customers (ADR-1000). Between `run` and `resume` kill the CHF (`SIGKILL`) and start it again:

   ```sh
   python3 scripts/e2e-voice/usage_patterns.py shared-balances --first-imsi 999700960000001 | psql <charging database> -q -v ON_ERROR_STOP=1
   python3 scripts/e2e-voice/usage_patterns.py run --first-imsi 999700960000001 --first-msisdn 99971600000001 --state $RUN/patterns.json
   python3 scripts/e2e-voice/usage_patterns.py resume --state $RUN/patterns.json
   python3 scripts/e2e-voice/usage_patterns.py check --state $RUN/patterns.json --cdrs $RUN/pattern-cdrs.tsv --balances $RUN/balances.tsv
   ```

   Then the 53 products of `docs/PRODUCT_IDEAS.md`, 100 times for each segment. They need 17,000 free IMSIs and MSISDNs:

   ```sh
   python3 scripts/e2e-voice/idea_products.py run --first-imsi 999703000000001 --first-msisdn 99973000000001 --times 100 --threads 48 --state $RUN/ideas.json
   python3 scripts/e2e-voice/idea_products.py check --state $RUN/ideas.json --cdrs $RUN/idea-cdrs.tsv --balances $RUN/balances.tsv
   ```

   Its CDRs are those of `operation IN ('Release', 'Event')`, as in `scripts/test/ideas-in-containers.sh`.

   Then the 55 packages of `docs/PRODUCT_PACKAGES.md`, each bought 100 times. They need 16,800 free IMSIs and MSISDNs. After the first
   month the script writes `month-over` and waits: end the 30 days with the SQL of `scripts/test/packages-in-containers.sh` for these IMSIs,
   then remove the file. The CDRs are asked for in the same way as those of the products above.

   ```sh
   python3 scripts/e2e-voice/packages.py run --first-imsi 999703000100001 --first-msisdn 99973000100001 --times 100 --threads 48 --month-over $RUN/month-over --state $RUN/packages.json
   python3 scripts/e2e-voice/packages.py check --state $RUN/packages.json --cdrs $RUN/package-cdrs.tsv --balances $RUN/balances.tsv
   ```

   `product_round.py --help` has the queries. The period is the one of the run, in UTC. Nothing needs new settings or a restart.

**Check the charges** (steps 4 and 7): `check_charges.py --help` has the two queries.

```sh
python3 scripts/e2e-voice/check_charges.py $ARGS --cdrs $RUN/cdrs.tsv --balances $RUN/balances.tsv
```

**Check the octets and the reservations** (steps 4 and 7). `chf_cdr_sequence_gap_total` finds a number missing between two CDRs of a
session, not a missing last one: in the v0.3.3 run 193 sessions lacked it and the counter said 0. So, for every session:

- the octets of the UPF's last report, those the CHF logged, and those of the final CDRs in Doris (`Release`, one for each service, added up)
  are the same;
- there is one reservation for each CDR with a cost. In the v0.3.3 run 5,225 were made twice, by repeated requests.

## Analytics pipeline

The charging records of the run go through the whole pipeline of ADR-0885 ([how it works](../../docs/operations/usage-analytics.md)):
CHF, Doris, usage per window, a trained model, the NWDAF's judgement, the PCF. It has run with one phone and with 3 million records
([script](../test/analytics-in-containers.sh)), never with 30 million or for days.

**Set up in step 1.** Two NWDAFs, `role` anlf and `role` mtlf, on ports of their own (7797 is the NSACF's, metrics 9486 the NSSF's), the ADRF
with its PostgreSQL (port 5438) and its Doris schema, and the trainer's Python packages (`nfs/nwdaf/training/requirements.txt`, set in `training.python`).
That file names no versions: keep the output of `pip freeze` with the evidence.
In both NWDAF files:

- `usage_model.usage_reporting_mode` is that of the SMF and the UPF, `cumulative` as shipped. If they differ, every amount is wrong.
- `data_collection.via_dccf` is false: this part needs no DCCF.
- `history_days` covers the whole run.

| When | What |
|---|---|
| Pilot (step 4) | The NWDAFs run. One record's usage is followed by hand from the CHF to `chf_features.subscriber_usage` |
| Rate (step 5) | Each rate with the NWDAFs running. If the highest one fails, repeat it without them: the difference is their cost |
| Main run (step 6) | The PCF only logs reports (its default, no `maxSessionAmbr`), so no customer is slowed and the charges stay comparable. Every hour: time of a refresh, model number and accuracy, reports |
| After the charges are checked (step 7) | One phone, `maxSessionAmbr` 5 Mbps: more than 1 GB within 5 minutes, then the NWDAFs are stopped. Its speed is measured before, during and after |

If the NWDAFs disturb charging in the main run, stop them, note the time and go on: charging comes first. The pipeline then has not passed
the main run. It is tried again on the stored records after it, and reported as that.

**What it does not show.** Usage comes from 250 phones with steady traffic: calls and SMS have no octets. The accuracy of the model says
nothing about real customers. Only UNEXPECTED_LARGE_RATE_FLOW uses the model.

## Pass

| Check | Limit |
|---|---|
| CDRs in Doris | 2,000,000 or more |
| Customers onboarded | 100,000 |
| Missing CDRs (`chf_cdr_sequence_gap_total`) and lost rows | 0 |
| Sessions whose octets differ between UPF, CHF and the last CDR in Doris | 0 |
| Reservations without a CDR of their own | 0 |
| Charges and balances that differ from the customer's bundle | 0 |
| Seconds and SMS charged against the generator's report | equal |
| SMS sent and not delivered | 0 |
| Failed or refused calls | 0, or each one explained |
| Bills that differ from the CDRs | 0 of 100 |
| Cases of the product round that are charged wrongly | 0 of 107, customers 0 of 21,400 |
| Bills of 100 families, 100 departments and their company that differ | 0 of 201 |
| Roaming sessions that fail or are charged wrongly | 0 of 5,000 |
| NF restarts | 0 |
| Data beyond the granted amount (UPF usage above the grants of a session) | 0 octets |
| Speed at each step | not above 100, 10 and 1 Mbps |
| Analytics: usage of the 250 phones in `subscriber_usage` against the CDRs, sessions ended and `lookback_seconds` over | equal to the octet |
| Analytics: a refresh | shorter than `refresh_seconds`, up to the last record |
| Analytics: a model | trained from the run's records, stored in the ADRF, used by the NWDAF; its accuracy is reported |
| Analytics: reports in the main run | each one explained from the CDRs |
| Analytics: the burst | reported; the phone is held to 5 Mbps; it gets its speed back though the NWDAFs are stopped |

## Not in this run

- 4G, 3G and 2G radio, real phones and SIP calls under load. At most 250 phones are attached at once.
- Settlement with roaming partners and delivery of bills: not built.
- The products of the product round under load, and MMS, edge services, nearby discovery, API calls and 4G data through their own network
  functions: the round sends the CHF what those send. Their own tests are in CI.
- Faults that need days to show, such as memory that grows slowly.
- It says nothing about production capacity.

## Equal traffic, from v0.5.0 (ADR-0969)

All product cases with the same number of customers and CDRs. The tools run where the CHF, the catalogue and the provisioning answer; `CERT_DIR` is the folder with the certificates.
Try it small first: `scripts/test/equal-traffic-in-containers.sh`.

```sh
cd scripts/e2e-voice
size="--total 2110000 --customers 100000 --first-imsi 999700800000001"
python3 equal_plan.py --total 2110000                              # says whether every case fits
python3 equal_traffic.py shared-balances $size > shared.sql        # then into the charging database with psql
python3 equal_traffic.py run $size --first-msisdn 99970800000001 --state state.json --rate 100
```

A stopped run goes on with the same `run` command, but the round that was cut is sent and charged again in full. Its customers then have more CDRs than planned. For a release start again with an empty installation.

A customer whose request fails is set aside (`failed` in the state file): no answer or a 5xx over HTTP, no units over Diameter or CAP. The run ends when more than 20 requests and more than 0.1 % of them failed, at a wrong answer, and when a Diameter or CAP connection breaks.

In the complete Compose installation (v0.5.0):

- The tool runs in a container on the network of the lab, with the certificates of the volume `certs_data` and the names of the services: `make lab-up` publishes the ports on 127.0.0.1 only (ADR-1040).
- Do not give `--wait`: the default is the time that the CHF needs to read the new offerings.
- A setting that the run needs is changed on the operator console or with the API of the settings store before the traffic, not in a file.
- Run `make lab-phone` first. It must end with PASS: charging, the certificates between the functions, and a public warning.

At its end, write `cdrs.tsv` and `balances.tsv` with the two queries of `scripts/test/equal-traffic-in-containers.sh`, for the IMSIs of the run, and compare:

```sh
python3 equal_traffic.py check --state state.json --cdrs cdrs.tsv --balances balances.tsv
```

It names every case with a missing CDR or a wrong charge, and ends with an error if there is one.

Half of the customers of each case are prepaid and half are postpaid, consumers and enterprises alike; in the shared cases and those with a limit all pay from a balance. `check` ends with a line for each of the four
kinds, and a postpaid customer's balance must be untouched. Then the bills of postpaid customers, 5 of each case and segment, for the time of the run in UTC:

```sh
python3 equal_traffic.py bills --state state.json --period-start "2027-01-02 03:00:00" --period-end "2027-01-02 15:00:00" --bills 5
```

## Runs one after the other, without a person (ADR-1020)

`run_queue.py` does the steps of this page for each run in a list: traffic, checks, evidence, cleaning, next run. It needs no approval in between.
Each step is a command of the machine's own scripts, and a check is a step that ends with an error when something is wrong.

- It deletes the data of a run only after all its checks passed and its evidence is copied. If not, it stops and deletes nothing.
- A check that counts faults has `"at_most": 0`. No answer, an error text or a higher number stops the queue.
- Each run has its own compose project and its own named volumes. A clean step removes those by name. No `prune`, no "unused", no `DELETE` in a shared table.
- No `du` and no `docker system df` while the traffic runs: on 2026-12-30 twelve calls failed in the minute of such a scan.
- `python3 scripts/e2e-voice/run_queue.py check queue.json` shows each command and runs nothing. Read it once, then start the queue.

To go on after a logout or a reboot, as `~/.config/systemd/user/run-queue.service`:

```ini
[Unit]
Description=Load runs, one after the other
[Service]
ExecStart=/usr/bin/python3 <repository>/scripts/e2e-voice/run_queue.py start <folder>/queue.json
[Install]
WantedBy=default.target
```

```sh
loginctl enable-linger
systemctl --user enable --now run-queue
python3 scripts/e2e-voice/run_queue.py status <folder>/queue.json
```

A step that ran when the machine went down stops the queue, because its traffic could be sent twice. Give a step `"repeat": true` only when it can be started again.
