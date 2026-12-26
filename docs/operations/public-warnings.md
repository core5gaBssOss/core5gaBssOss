# Public warnings

The CBCF (`nfs/cbcf`, ADR-0910) brings a warning of an authority to all phones in an area, through the AMFs (N50) and the gNBs (TS 23.041
clause 9A). A phone does not have to be registered and nobody pays for it.

3GPP leaves the interface for the authorities open (TS 23.041 clause 3.4: "The CBE and the interface between CBE and CBC are out of scope of
3GPP specifications"). The one below is therefore our own.

## Who may warn

A system of an authority connects with a certificate of the operator's CA. Its common name, or one of its DNS names, has to be in
`cbe_names` of the CBCF (operator screens, network function CBCF). Everyone else gets 403. An empty list means nobody.

## Send a warning

```sh
curl --http2 --cacert certs/ca/ca.crt --cert certs/cbe/cert.pem --key certs/cbe/key.pem \
  -H 'content-type: application/json' https://127.0.0.1:7836/cbcf/v1/warnings -d '{
    "messageIdentifier": 4380,
    "text": "Flood warning. Leave the coast now.",
    "language": "en",
    "area": {"trackingAreas": [{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": "000001"}]},
    "repetitionSeconds": 60,
    "endsAt": "2026-12-26T18:00:00Z"
  }'
```

| Attribute | Meaning |
|---|---|
| `messageIdentifier` | Kind of warning, 4352 to 6399. The numbers are in TS 23.041 clause 9.4.1.2.2; phones decide by them how to show it |
| `text`, `language` | Up to 15 pages: 93 characters each in the GSM alphabet, 41 in any other (40 with a language). Two letters of ISO 639 |
| `etws` | For earthquakes and tsunamis: `{"type": "EARTHQUAKE", "emergencyUserAlert": true, "popup": true}`; the type can also be `TSUNAMI`, `EARTHQUAKE_AND_TSUNAMI`, `TEST` or `OTHER`. With or in place of `text` |
| `area` | One of `trackingAreas`, `cells` (`plmnId`, `nrCellId`) and `emergencyAreas` (6 hexadecimal digits). Without it: the whole network |
| `scope` | `PLMN` (as when absent), `TRACKING_AREA`, `CELL` or `CELL_IMMEDIATE`: where a phone takes the same message for one it has had |
| `repetitionSeconds` | Time between two broadcasts |
| `broadcasts` | How many; 0, as when absent, is until the end or the cancel |
| `endsAt` | The CBCF then cancels it by itself, also when it was restarted in between |

An attribute that is not in this table is refused, so that a misspelled `area` does not warn a whole country.

## Follow, change and cancel

- `GET /cbcf/v1/warnings` and `GET /cbcf/v1/warnings/{id}`: also the `state`, the AMFs that have it (`amfs`), the cells that broadcast it
  (`broadcastingCells`) and the gNBs that have no cell for it (`nodesWithoutCells`).
- `PUT /cbcf/v1/warnings/{id}`: new content. The gNBs get the new text first, then the end of the old one.
- `DELETE /cbcf/v1/warnings/{id}`: the end.
- `GET /cbcf/v1/amfs`: which AMFs the CBCF reaches. Look here before an emergency, not in one.

A warning stays in the list for 24 hours after its end, because phones ignore a message whose number they have had in that time.

## When something fails

- An AMF that does not answer is tried again every `amf_retry_seconds`; the others do not wait for it.
- A gNB that has restarted says so and gets all current warnings again.
- After a restart of the CBCF every AMF gets the current warnings once more. Phones do not show them twice.
- Without Valkey the CBCF does not start, since it could not end what it began.
