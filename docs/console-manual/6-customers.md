# 6. Customers and companies

[Manual](README.md) · before: [Products and prices](5-products.md) · next: [When something does not work](7-troubleshooting.md)

Orders take effect at once. They need no second person.

## Onboard a customer

![Customer onboarding](images/onboarding.jpg)

Menu **Customers > Onboarding**.

| Field | What to enter |
|---|---|
| Idempotency key | A key of your choice, such as the number of the contract. If an order stops half-way, send it again with the **same** key |
| Segment | CONSUMER or ENTERPRISE |
| Charging mode | PREPAID from a balance, POSTPAID with a bill |
| Product offering | The customer's own product |
| SUPI * | `imsi-` and the number of the SIM |
| MSISDN | The phone number with country code, without + |
| Initial balance | The amount and the currency. **Empty means USD:** enter the currency of your products. It is not converted |
| SIM: K and OPc * | The keys from the SIM vendor. They are sent once, and never shown or stored by the console |

**Submit order** creates the customer, the balance and the SIM in the network. The answer has the number of the order. Look it up later under **Look up an order**.
The phone can connect as soon as the order is completed.

## Change a customer

Same screen, **Change, suspend, resume or end a service, or add a product for a time**.

| Action | What happens |
|---|---|
| `buy` | A pass or a package next to the customer's own product. Paid at once from the balance |
| `modify` | Another product. Open sessions end at the old price and come back at the new one |
| `suspend` | No service. Product and balance stay |
| `resume` | Service again |
| `terminate` | The end. The SIM keys are deleted, so it cannot be taken back |

`buy` works only with a product that has a term. With **renew** it is bought again when it ends, as long as the balance covers it.

### Share a package

With `buy`, enter the other customers under **members**: they use the same amounts, and the buyer pays. **Member limits** set how much each may use: name of the amount
(such as `data`), a number and a unit.

Example "Family Circle": 60 GB for the family, each child at most 5 GB. Action `buy`, the package, two members, member limit `data` 5 GB.

**What is left of the included amounts** shows it for each SUPI.

## Company limits

A company has one balance for all. **Customers > Company limits** sets who may spend how much of it. The balance must exist already, for example as a
[purse](#purses).

| Field | Meaning |
|---|---|
| Company | The name of the shared balance |
| Party | An employee (`imsi-...`) or the name of a department |
| Department | Only for an employee: the department whose limit also counts. Set the department first |
| Amount | How much in the period. Empty: no limit of its own |
| Period | Each month, each day (UTC), or never again |

Example: the company `acme` gives Sales 500 a month, and each person 50.

1. Company `acme`, party `sales`, amount 500, period month. **Set limit**.
2. Company `acme`, party `imsi-999700000000010`, department `sales`, amount 50, period month. **Set limit**. The same for each person.
3. **Show a company** lists the limits and what is spent.

All levels count: the person's 50, the 500 of Sales, and the balance of the company. Whichever is reached first stops the use.

## Purses

![Purses](images/purses.jpg)

Money for a purpose: a school trip, a project, pocket money. **Products and prices > Purses**.

1. A new name, who pays it (**owner**, or several **owners** in equal parts), the amount, and who may spend it (**members**).
2. Optional: **until** when, and who gets what is left (**rest to**).
3. **Open purse**. The amount leaves the owner's balance at once.

Under **A purse** enter its name to see it, change the members or close it. There is no list of all purses: keep the names.
