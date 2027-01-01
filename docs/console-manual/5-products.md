# 5. Products and prices

[Manual](README.md) · before: [Set up a network](4-set-up-a-network.md) · next: [Customers and companies](6-customers.md)

**Before you sell:** each customer pays by their own products only when CHF, `customer_products` is switched on
([step 5 of the set-up](4-set-up-a-network.md#step-5-charging)). As shipped it is off.

![From the product to the charge](images/diagram-charge.jpg)

## The screens

| Screen | What it is for |
|---|---|
| **Products** | All products. **Show**, **Copy and change**, **Take out of sale**, **Sell again** |
| **Ready products** | 146 examples: 46 standard products, 45 innovative ones and 55 packages. Use one as it is or change it first |
| **New product** | The form |
| **Purses** | Money for a purpose: [chapter 6](6-customers.md#purses) |
| **What prices depend on** | Facts about customers and the network that a price can ask for, and how one charge came about |
| **TM Forum catalog** | The same products as other systems see them (TMF620) |

![Ready products](images/ready-products.jpg)

## The form

![New product](images/new-product.jpg)

| Field | Meaning |
|---|---|
| Name, description | What customers and the bill show |
| Segment | Consumer or enterprise. For information: a sale does not check it |
| Currency | Three letters, EUR if empty. Use the currency of your customers' balances: nothing checks it, and nothing converts. 1 USD would be taken as 1 EUR |
| Speed profile | The name of a profile in Provisioning, `network_profiles`: slice, data network, speed, speed steps |
| It is a pass or a package | Paid once, for so many minutes, hours, days or weeks |
| Price | A name for the bill, the services, and what an amount costs: 1 GB for 10, 60 MIN for 3, 1 UNIT (one message or request) for 0.05 |

**The first price that fits is used.** So the special price stands above the general one. **Up** and **Down** change the order.

### Rules of a price

Choose them under "Add a rule". A price without rules is always right for its services.

| Rule | What it does | Example |
|---|---|---|
| When | Only if this is true: a slice, a place, a time, a network, any parameter of the charging protocols | Only in slice 2, only abroad, only on Wi-Fi |
| Included | So much is in the product. Then it costs, or it stops | 30 GB, then 1 EUR for each GB |
| Charged while | Only the time in which a fact is true is paid | Only while the promised speed is there |
| Charged if | Paid only if a fact is true at the end | A delivery by drone that arrived |
| Refuse if | No service while a fact is true | Nothing while the customer's contract is blocked |
| Cheapest | With several products, this price only if it is the cheapest | Best price of the day |
| Free below seconds | A short use costs nothing | Calls under 5 seconds |
| Person share percent, share | A part of the price goes to somebody else | 20 % to the one whose place was asked for |
| Unit pooling | Calls or messages are taken from a data amount | One amount for everything |
| Units per grant, validity time, quota holding time, thresholds | How grants are made. Leave them empty unless you know why | |

Every field says below it what it does. **What will be proposed** shows the product in words: read it before you send.

## From the draft to the sale

1. **Propose product** with a reason.
2. The second person approves it under **Control > Approvals**.
3. The CHF reads the catalog every 30 seconds. After that the price is used. No restart.

**Customers keep the product they bought.** To change a price, **Copy and change**, propose the new one and take the old one out of sale. To move
customers, see [modify](6-customers.md#change-a-customer).

## Example 1: A day pass

Data for 24 hours, 3.00 once, however much is used.

1. **New product**, start from the ready one **Day pass, one price**.
2. Check the term: 1, day, 3. The price for the service Data is 0, because the pass has paid for it.
3. Reason "Day pass for summer", **Propose product**, and have it approved.
4. Sell it with [`buy`](6-customers.md#change-a-customer). The 24 hours begin with the purchase.

**Do not mix it up with "24-hour pass".** That one has no term. It is a price by time: 2.40 for a whole day, and 1.20 for 12 hours.

## Example 2: A package with included amounts

30 days for 20: 30 GB, 200 minutes, 100 SMS. Then data costs 1 for each GB, and calls stop.

1. **New product**, **Empty form**. Name "Month 30", currency EUR.
2. Tick **It is a pass or a package**: 30, day, 20.
3. First price: "data", service Data, 1 GB for 1. Rule **Included**: name `data`, 30 GB, then pay.
4. **Add a price**: "calls", services Calls (VoNR) and Calls (VoLTE), 100 MIN for 2. Included: name `calls`, 200 MIN, then stop.
5. **Add a price**: "SMS", service SMS, 100 UNIT for 4. Included: name `sms`, 100 UNIT, then pay.
6. Propose and have it approved.

Two prices with the **same name** under Included take from one amount.

## Example 3: Slower in steps

1. Look at the steps: CHF, `policy_counters` and PCF, `policy_counter_actions` ([step 4 of the set-up](4-set-up-a-network.md#step-4-speed-and-quality)).
   As shipped: after 10 spent in a month 100 Mbit/s, after 20 10 Mbit/s, after 30 1 Mbit/s.
2. **New product**, start from the ready one **Speed steps**. Its speed profile is `rfs-5g-data-speed-limit`, which has these steps.
3. Propose, have it approved, and sell it.

The steps count money, not gigabytes: with 10 for each GB, the first step comes after 1 GB. They are checked when a grant ends, so a customer can be
up to one grant late (512 MB as shipped).

## Example 4: A price for one slice

Data in the low-latency slice costs more.

1. Product with two prices for the service Data. The first: "low latency", 1 GB for 5. The second: "data", 1 GB for 1.
2. First price, rule **When**: choose the slice from the list of parameters, test "is", and the number of the slice.
3. The order matters: the price with the rule is first.

## What prices depend on

A fact is something that the network tells the CHF: where a customer is, whether a promised speed is there, whether a drone has landed. Enter a subject to see its
facts: a customer (`imsi-...`), a slice (`slice-1-000001`) or `network`. You can set a fact yourself, with a reason and an end, and **Forget** it. It is true at once.

**How a charge came about** explains one charge: product, price, rule, amount. It needs the reference of the charge, which is in the charging record. There is no
screen with a list of charging records yet.
