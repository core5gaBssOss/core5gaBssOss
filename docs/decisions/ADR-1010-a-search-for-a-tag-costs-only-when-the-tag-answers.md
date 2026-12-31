## ADR-1010: A search for a tag costs only when the tag answers

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** "Found or free" (18 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) got "the tag answered" only from the test. The NEF charges a request when it is
made (ADR-0897), before any tag has answered, so a fact of ADR-1004 would come too late.

**Decision:** A new list `only_results` in the NEF's `exposure_charging`: for these APIs the request is free, and only a notification with a result is charged.
For `3gpp-aiot` a result is a device in `devicesRepData` without `failCause`. The setting goes before `charge` for these APIs. It is empty as shipped, so
nothing changes without it. All other APIs are charged as before.

The product then needs no fact: it is a price for the rating group of the API.

**Limits.**

- Each notification with a result costs one unit, however many devices it names. A repeated inventory, or one with many devices, sends several.
- With `mode` IEC an application without credit can still start a search; only the notification with the result is withheld.
- An invocation that is free by this setting is not reported to the CHF, so it has no CDR.
- Only the notifications of Ambient IoT know whether they have a result; those of other APIs count as one. The UAE and VAE servers charge no
  notifications, so an API of theirs in this list would be free. Their shipped files do not have the setting.
- It was not checked against TS 32.254 whether it names such a charge; it is a choice of the operator which events count.

**Rejected alternative.** The AIOTF tells a fact and the price has `chargedIf`: an event is priced when it is charged, so the price would depend on which of
two messages comes first.

**Verified.** `NefCharging.ASearchCostsOnlyWhenTheTagAnswers`: real NRF, NEF and CHF; the AIOTF, the application, the catalogue and the balance are played by
the test. `ExposureCharging.AWrongSettingIsRefused`. "Found or free" in `idea_products.py`: the charge at the CHF, without the NEF.
