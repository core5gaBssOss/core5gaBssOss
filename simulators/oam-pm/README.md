# oam-pm: SIMULATED OAM performance-data source (ADR-0740)

**Every value this produces is generated from `config/oam-pm.json`, not measured on a RAN or UPF.**

It plays the OAM (MnS producer) side of TS 23.288 6.2.3.2 "Procedure for data collection from OAM"
so the NWDAF group C analytics have OAM input in the lab.

| Operation | Source |
|---|---|
| `POST/GET {MnSRoot}/PerfMeasJobCtrlMnS/{MnSVersion}/measJobs`, `GET/DELETE .../measJobs/{jobId}` | `specs/5G_APIs-REL-19/TS28550_PerfMeasJobCtrlMnS.yaml` |
| `POST .../fileDataReportingMnS/{MnSVersion}/subscriptions`, `DELETE .../subscriptions/{subscriptionId}`, `GET .../files` | `TS28532_FileDataReportingMnS.yaml` |
| `notifyFileReady`, `notifyFilePreparationError` to the subscriber's `consumerReference` | same YAML (callbacks), TS 28.532 11.6.1.1 |
| `GET /oam-pm/files/{fileName}` (the file transfer, HTTPS) | TS 28.532 11.6.2; path chosen by this project |

Measurements (TS 28.552 V19.8.0): `DRB.AirIfDelayDl/Ul`, `DRB.UEThpDl/Ul` on `NRCellDU`;
`GTP.DelayUl/DlPsaUpfNgranMean` and `GTP.DelayDl/UlPsaUpfUeMean` on `EP_N3`/`EP_N9`. See
`src/catalogue.cpp` for clause, unit and subcounters of each.

**Not standard:** the PM file is project-defined JSON (`fileFormat`
`x-5gc-r19-simulated-pm-json/1`), because TS 28.550 is not in `specs/`. Streaming, `schedule` and
subscription `filter` are refused. The full list of simplifications is in ADR-0740.

## Run it

```bash
cmake --build build --target oam-pm
./scripts/gen-lab-pki.sh oam-pm      # once: its lab certificate
build/simulators/oam-pm/oam-pm       # reads config/oam-pm.json (OAM-PM_CONFIG_FILE overrides)
```

In the compose lab it is the `oam-pm` service on port 7840 (metrics on 9540).

## Configure it

`config/oam-pm.json`: measured objects (DN, object class, scale, 5QIs and S-NSSAIs with factors),
a baseline and noise fraction per measurement, a 24-hour profile, and timed scenarios that
multiply named measurements on objects whose DN contains a string, or make that period's file fail.
`min_granularity_seconds` bounds the jobs it accepts; `random_seed` makes runs reproducible.
