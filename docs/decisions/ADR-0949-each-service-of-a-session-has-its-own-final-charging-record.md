## ADR-0949: Each service of a session has its own final charging record

**Date:** 2026-12-28. **Status:** Accepted. Found by the first phone of the v0.4.0 pilot, for v0.4.0. Changes ADR-0853.

**Context.** At the end of a session the CHF wrote one CDR (`Release`) with all octets and the whole amount. It had a rating group only when the
last request named exactly one (ADR-0853). A phone's IMS session has two, the default one for signalling and one for speech. Its final CDR
said "EUR 0.02, no rating group": the money was right, and the balance too, but neither the bill nor a check could say which service it was
for. Since ADR-0890 each rating group is settled at its own price and since ADR-0892 the table keeps one record for each. The final record had
not followed.

**Decision.**

1. The CHF writes one final CDR for each rating group that used or cost something, with its octets and its amount. All have the
   `invocationSequenceNumber` of the request, as the records of an Update do. Their sum is what the balance paid. The same on Nchf, Gy and Ro.
2. One record as before: when nothing was used, for an SMS, for a CAP call, and for a session that cannot be divided (granted by a CHF from before ADR-0890).
   The last kind has no rating group when there were several.
3. Whoever reads final CDRs adds them up for each session. Changed for that: the two queries that make the NWDAF's usage tables, the usage
   history in the MCP server, and the test scripts. The id of a bill's line has the rating group, so that two lines of one request differ.

**Not done (disclosed).**

- Records that were written before stay as they are.
- With unit pooling (ADR-0330) the octets are on the rating group that used them and the amount is on the one that paid.
- The CDR has no column for seconds, so a group that was used in seconds only has an amount and no usage.
- `chf_cdr_sequence_gap_total` counts sequence numbers. It does not notice when one of two final records is missing.

**Verified (2026-12-28).** `ReleaseCdrAmount.EachServiceOfASessionHasItsOwnLine` runs the real NRF and CHF with Doris: two services at two prices are two
final CDRs and two lines on the bill, each with its own amount. `RatingEvidence.EachUsedRatingGroupHasItsOwnFinalCdr` and
`RatingEvidence.ThePoolingGroupsFinalCdrHasTheMoney` cover the division, sessions that cannot be divided and pooling.
`NwdafUsagePipeline.ChargingRecordsBecomeAModelAndAModelAPolicy` also has a session with two final records; on the same records the old
queries counted 1.2 MB instead of 1.7 MB. The other CHF test programs pass; `ChfFailover.ACreateIsDoneOnceAndTheSessionGoesOnAtTheOther`
failed once in four runs on a busy machine because a reservation was undone and made again, with the right amount held. Not tested: Gy and Ro with
two rating groups through a real peer, and a real voice call; the pilot of the v0.4.0 run repeats the latter.

**Rejected alternatives.** Let the check of the run ignore records without a rating group: the bill has the same gap. Put the amount on the only
group that cost something and keep one record: wrong as soon as two do, and the octets would still be a sum. A list of groups in one record:
every reader would need to take it apart.
