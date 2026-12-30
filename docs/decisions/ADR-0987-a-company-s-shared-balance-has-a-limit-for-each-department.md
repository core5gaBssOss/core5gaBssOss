## ADR-0987: A company's shared balance has a limit for each department and employee

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Several people can pay from one shared balance (ADR-0307), a family or a company. Until now one of them could spend all of it. The user asked for a hierarchy in a company that shares voice, SMS, data and
every other service, and ADR-0968 planned it for v0.5.0: a reservation that holds at each level, employee, department and company, or is refused as a whole.

**Decision:** the company's shared balance stays the only money; a department and an employee get a limit on it, and one database transaction checks and counts all levels.

- **Where it is.** `balance_mgmt.spending_limit` (`deploy/db/charging/72-company-limits.sql`, also a migration): the shared balance, the party (a SUPI or the name of a department), its department, the amount, the period and what is used. The company's own limit is its balance.
- **Reserving.** The CHF names the subscriber in TMF654's `relatedParty` of each request. The balance management takes the money and then counts it for the employee and for the department. When one of them would pass its limit, all of it is
  undone in the same transaction, the answer is `failed` with the name of the level in `reason`, and the CHF answers QUOTA_LIMIT_REACHED (TS 32.291) as for an empty balance. All requests for one balance queue on its row, so two of them cannot pass a limit together.
- **Settling.** What was held is counted back and what was used is counted. This is never refused: the grant was within the limits.
- **Periods.** `month`, `day` (both in UTC) or `none`. The first request of a new period starts at zero; nothing has to run at midnight. A session over midnight: what it held is given back in the new period, never below zero.
- **Every service.** Data, calls, SMS, MMS, Wi-Fi, edge, discovery and API calls are charged in money from this balance, so one limit holds for all of them together.
- **Setting a limit.** `POST /provisioning/v1/companyLimit` and `GET /provisioning/v1/companyLimit/{company}`, an API of this project, not of TM Forum or 3GPP. An unknown member is refused, because a misspelt `amount` would lift a limit. An employee also becomes a member of the balance. The operator
  screen "Company limits" uses it; the permission `company_limit:manage` belongs to the back office, because a company is not the customer of one shop. Every call is in the audit trail.
- **Product tests.** Cases 126 to 131 of the product round (they come with its own change): one below and one above the limit of each level, for families and companies.

**Rejected alternatives.**

- *A balance for each department.* Money would have to be moved between balances, and a reservation at three levels could leave money held at one of them.
- *Limits checked in the CHF.* Two instances of it could pass a limit together, and the 4G, IMS and 2G paths would each need the check.
- *TS 32.291 spending limits (Nchf_SpendingLimitControl).* They tell the PCF about a counter of one subscriber and stop no charge.

**Not done.**

- Limits in GB, minutes or messages: the balance and its limits are money.
- A grant is refused as a whole. An employee whose rest is smaller than the price of one grant (512 MB of data at most, ADR-0970) gets nothing more, although some is left. The same holds for an empty balance.
- Three levels only: company, department, employee. A department in a department is refused.
- An employee is not told that a limit is near.
- A database made before this version needs the permission of `deploy/db/operator_iam/10-roles.sql` added by hand; that database has no migrations.

**Verified.** On the real charging database: `CompanyLimits.EachLevelIsKeptAndARefusalHoldsNothing`, `ManyAtOnceNeverPassALimit` (60 requests at once for a limit of 30: 30 are held), `ANewPeriodStartsAtZero` and `WhatIsNotALimitIsRejected`.
`BffSecurity.OnlyTheBackOfficeSetsTheLimitsOfACompany` for the screen's API. The screen itself was not opened in a browser.
