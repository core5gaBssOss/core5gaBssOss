## ADR-1102: The card of a company goes on the calls of its numbers

**Date:** 2027-01-02. **Status:** Accepted (point 4 of ADR-1024). New in the existing functions NEF and IMS AS, no new function.

**Context.** People do not answer calls from numbers they do not know. TS 23.228 V19.8.0 Annex AF lets a company give the network its card (rich call data: name, logo, job title), which then goes with each call of its numbers. The NEF had the API for it (`3gpp-ims-pp`), but only stored what it got, and nobody used it.

**Decision.**

- **From the company to the HSS.** The NEF (TS 29.522 V19.8.0 4.4.48) gives the card to an IMS AS over `Nimsas_ImsParameterProvision` (TS 29.175 V19.7.0 5.6). The IMS AS checks it and keeps it as repository data at the HSS (`Nhss_imsSDM`, TS 29.562), so each IMS AS has it. Each company sees and changes only what it gave itself, and only for its own `afId`.
- **On the call.** The IMS AS puts the card on each INVITE and MESSAGE that reaches it from its user (TS 24.229 V19.7.0 5.7.1.28.2): `Call-Info` with `purpose=jcard` (RFC 9796) and `rcd-np`. An address of a card goes on as it is; the card itself goes as a jCard (RFC 7095) in a `data` URI.
- **Nobody invents a card.** A card that a phone sends itself is removed, unless `caller_cards_from_phones` is on, for a company's own exchange that the operator trusts. A caller who hides the identity (`Privacy`) shows no card.
- **Only what a phone can check is accepted:** https addresses, no characters that could break the message, at most 4,096 characters.
- **A call never waits for it.** The card is read when the user registers and after `caller_card_refresh_seconds` (300). An IMS AS that was not the one to take a change shows it after that time, from the second call.
- **A rule at the S-CSCF** (shared filter set 3) sends outgoing calls without data channels to the IMS AS. It is a set of its own, so the operator gives it only to the users who have the product. The two users of the shipped HSS have it.

**Product.** "Company card on calls": 10 EUR for each card that a company sets or changes, rating group 33, cases 281 to 283. As with the other APIs of the NEF, charging is off as shipped (`exposure_charging`).

**Rejected alternative.** *Ask the HSS during each call.* It makes each call slower and ties it to the HSS.

**Limits.**

- Cards are not signed (RFC 9795), so another network has no proof of them. In this core no call goes to another network yet; the function that lets it must remove `rcd-np` (TS 24.229 7.2A.23).
- An address of a company's own card server (`rcdSrvAddr`) is refused: 3GPP leaves that interface open.
- Nobody checks that a company is who it says. The operator decides whom it lets use the API (`application_functions`).
- The HSS keeps its repository data in memory. After its restart the company has to give the card again.
- Wildcarded identities are not supported.
- While the IMS AS is down, an outgoing call of a user with filter set 3 may start up to 4 seconds later (`as_answer_timeout_ms`), and then goes on without the card.

**Verified.** `CompanyCard.*` with an HSS of the test. `PcscfCall.TheCalledPhoneSeesTheCardOfTheCompany` with the real NRF, NEF, IMS AS, HSS and call servers: the called phone, a scripted one, gets the card with the call, its change, and nothing after it is deleted. Not tested with a real phone.
