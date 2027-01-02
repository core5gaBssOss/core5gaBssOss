## ADR-1083: Purses and the limits of a company belong to the balance management

**Date:** 2027-01-02. **Status:** Accepted (point 10 of the v0.6.0 scope, ADR-1024). Second step, after ADR-1082.

**Context.** `provisioning` opened and closed purses (ADR-1002) and wrote the limits of companies (ADR-0987) in tables of the balance management, which enforced them. Both touch balances only, so they can move as a whole. Activation and purchase write customers and balances in one transaction; they need repeatable steps and a way back, and follow.

**Decision.** `bss/balance-management` has both now (`SharedBalances`), under `/internal-balance/v1/companyLimit` and `/internal-balance/v1/purse`.

- Operators, the console and scripts keep their address: `provisioning` passes `/provisioning/v1/companyLimit` and `/provisioning/v1/purse` on as they are, and the answer back. Without an answer it says 503.
- The balance management ends purses whose time is over, every `purse_end_check_seconds` (5). Each of its instances may do it; a lock makes one of them do it.
- Purses have database connections of their own, so that they cannot take those of the charging.
- The login `provisioning` has no right on purses and on the members of a balance any more.

**Rejected.** That the console calls the balance management itself: a second address with its own rights, for nothing that an operator sees.

**Limits.** A purse whose answer was lost is refused as existing when it is opened again, as before; GET shows it. Any program with a certificate of the lab may call the internal paths, as it may call the balance API itself.

**Verified.** 2027-01-02: `CompanyLimits.*`, `Purse.*`, `CustomerOrders.*` and `ProductOfTheCatalogue.*`, 28 of 28 on PostgreSQL. `scripts/test/ideas-in-containers.sh` on the real programs, with purses and limits set through `provisioning`: 53 products, 170 customers, 164 charges, 0 wrong, and the balance management ended purses by itself. `check_rights.py` finds no missing right. Not tried: `provisioning` while the balance management is silent.
