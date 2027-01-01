## ADR-1002: A purse pays for a purpose and gives back the rest

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Some uses belong to a purpose and not to a company: a parcel that a warehouse, a drone and a truck move, a class trip, a building site. A shared balance with limits (ADR-0307, ADR-0987) lets several companies pay
from one place, but it had no end, and nobody got the rest back. A fault was found on the way: a customer who joined or left a shared balance during a session had the held money given back to the wrong balance, so it stayed held.

**Decision:** - **A purse** (`balance_mgmt.purse`) is a shared balance that is filled from its owner's balance. `POST /provisioning/v1/purse` opens it with its members, `until` when it ends, and optionally `payTo` and `confirmBy`. This is our own API, no TM
  Forum one. Departments and limits are those of ADR-0987.
- **Who is a member.** A SUPI, or the name under which a partner is charged. A purse comes before a company's balance.
- **The end.** From `until` or `POST .../close` on, the balance management holds no more money of it. When no session holds any, the provisioning gives the rest to the owner, at once or at its next check (`product_end_check_seconds`).
- **Two keys.** With `confirmBy`, the rest goes to `payTo` when all parties in it have confirmed (`POST .../confirm`), else to the owner.
- **Other ways.** Several `owners` pay in equal parts and get the rest back in equal parts. `restTo` gives the rest to the members or to a named balance. With `repaidBy` a member pays back what was used, as much as there is: a loan. Members
  come and go with `POST .../members`.
- **A session stays with the balance that holds its money.** The balance management finds it by the charging data reference. This repairs the fault for every shared balance.

**Update 2027-01-01 (v0.5.0).** Between the end of a purse and the next check of the provisioning the balance management still named the purse as the balance of its members, and then refused them although they had money of their own. Found by the load run on the test machine (15 of 200 plays of "Class trip purse"). An ended or closing purse is no longer named. A session that began on it stays there.

**Limits.** Whoever may call the provisioning may confirm for a party: the parties have no login of their own here. A session that runs when the purse ends gets no more units, and its next session is paid by the member. A purse holds money
only, in the currency of its owner. A purse cannot pay for another purse.

**Verified.** `Purse.*` on the real charging database, 12 tests: limits and rest, a session that still runs, an end by time, joining during a session, two keys, 38 uses while two callers close it, several owners, the rest to others, a loan, members who come and go, no money made by rounding, what cannot be opened. `CompanyLimits.*`, `BalanceLossless.*` and `BalanceManagementWorkerPool.*` pass as before.

**Rejected alternatives.** - **The members pay and are paid back later:** each of them would need money first.
- **To close at once and correct the sessions later:** a session that still runs could spend money that the owner has already used.
- **The CHF keeps the balance in the session:** one-time events and the outbox would each need it, and the balance management has the holds already.
