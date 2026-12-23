## ADR-0876: Orders change a customer: product, suspend, resume, end

**Date:** 2026-12-24. **Status:** Accepted. Gap BSS-05 of ADR-0860. Amends ADR-0382, ADR-0576 and ADR-0850.

**Context.** The BSS could activate a customer and nothing more. A second activation of the same customer reported success
and left the product, the balance and the payment mode as they were. `odbPacketServices` was written for a suspended
service, but no NF looked at it. The CHF rated suspended customers like others. A new product counted for a session that was
already open only at its next price lookup.

**Decision.**

- `POST /provisioning/v1/customerChange`, our own API like `customerOrder` (ADR-0382): `modify`, `suspend`, `resume`,
  `terminate`, with a required `idempotencyKey`. 409 when the customer is not in a state for it.
- An order has two tasks, the charging database and then the UDR. The same order again does nothing twice and finishes what
  is not done. A failed order that a newer one has overtaken is cancelled. Orders of one customer run one after the other.
- `customerOrder` for a customer who exists is refused (409), and accepted for one who has left. They come back with the
  balance that was left, plus the new amount.
- A suspended customer has `odbPacketServices: ALL_PACKET_SERVICES` in `am-data` and `sm-data`, and no SMS subscription.
  For an ended one the UDR deletes the documents and the SIM keys: `DELETE /oam-provisioning/v1/subscribers/{ueId}`.
- The UDR tells its subscribers about a change by these orders (Nudr_DM), the UDM its own (Nudm_SDM, TS 29.503 5.2.2.5).
- The SMF reads `sm-data` at the UDM for each new session (N10, TS 23.502 4.3.2.2.1 step 4) and refuses with 5GSM cause #8
  (barred), #33 (no subscription) or #38 (no answer). It subscribes to changes for each session. After a change it ends the
  session (TS 23.502 4.3.4.2): #8, #36, or #39 when it may come back. So one session never has two prices.
- The CHF asks for the customer again when a session starts. A suspended or ended customer gets `END_USER_SERVICE_DENIED`
  and no units; 403 `END_USER_REQUEST_DENIED` for a single event such as an SMS; 4010 on Diameter; no grant on CAP. What
  was used before is charged.
- SMF settings `session_admission` (`subscription` or `all`) and `udm_base_url`, UDM setting `self_base_url`; also in the
  operator screens. The screen "Onboarding" has a form for the orders.

**Rejected alternatives.**

- Keep the session and change its price: the CHF settles a session as a share of what it reserved, so the two prices would
  be averaged.
- The CHF ends the session (Nchf notification): a barred phone could set up the next one.
- Orders over TMF622: its `ProductOrder` has no agreed place for the SIM keys, and `customerOrder` is our own API already.
- Undo the first task when the second fails: the customer would have the service again that the operator ended.

**Not done (disclosed).**

- The network does not deregister the phone (TS 23.502 4.2.2.3.3): this needs the N8 registration at the UDM. An ended
  customer's phone stays registered, without services, until its next registration, which fails.
- The remaining balance is not paid back, and there is no last bill at the end.
- The `ROAMER_*` values of `odbPacketServices` and `odbExemptedDnnData` are not looked at.
- A change of the product closes the data sessions for a moment.
- The UDM keeps the subscriptions in memory. After its restart, sessions hear of changes again when the SMF renews at half
  of the lifetime. New sessions are checked all the time.
- Notifications are for changes through these orders, not for writes over Nudr by other NFs.
- `sm-data` has only the first slice of a profile, so the SMF does not refuse a session because of its slice.
- The CHF looks at the status only when `customer_products` is on.
- The IMS and the voice services were not tried with a suspended customer.
- Each new session costs three requests to the UDM and one more to the subscriber management. What this does to the set-up time
  under load is not measured.

**Verified.** `tests/integration/test_customer_orders.cpp` (5: each order once, eight at the same time, the UDR away, an
overtaken order, the UDM's notifications) and `test_customer_products.cpp` (2 more). With the lock per customer, the bar in
`sm-data` or the new question of the CHF taken out, they fail. `scripts/test/lifecycle-in-containers.sh`: the real NFs, CHF and
BSS with a UERANSIM phone, 32 checks. After a change of product the phone was back within 1.2 s in each run; each session was
charged at its own price, and the balance was exact. One run lost 13 of 100 ping replies after `resume`, when the phone set up two
sessions at once: the AMF handles the messages of one gNB one after the other. That is older than this change and open.
