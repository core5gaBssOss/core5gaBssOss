# 9. Complete examples

[Manual](README.md) · before: [Databases and event bus](8-databases-and-event-bus.md) · next: [Running the network](10-running-the-network.md)

Each example goes from an empty start to the check at the end, and uses only what this release has. Names and numbers in `code` are to be copied as they are, the
others are examples. "Send and approve" means: give a reason, send it, and the second person approves it under **Control > Approvals**.

| Example | For |
|---|---|
| [A. A company with departments](#a-a-company-with-departments) | Shared money with a limit for each department and person |
| [B. A low-latency slice with its own price](#b-a-low-latency-slice-with-its-own-price) | A slice, from the network to the bill |
| [C. Calls and SMS](#c-calls-and-sms) | A tariff with minutes and messages |
| [D. A roaming partner](#d-a-roaming-partner) | Customers abroad, and what they pay |
| [E. A company that flies drones](#e-a-company-that-flies-drones) | A package of several services, shared by a team |
| [F. Change a price without a surprise](#f-change-a-price-without-a-surprise) | A new price, and the way back |

**Before all of them:** CHF, **Settings > Charging**, `customer_products` is on, and the CHF was restarted
([step 5 of the set-up](4-set-up-a-network.md#step-5-charging)).

## A. A company with departments

The company `acme` pays 2,000 a month for its people. Sales may use 500 of it, and one person in Sales 50.

1. **Product:** **Ready products**, "company limits", **Use**. It has a price for data, SMS and seven other services. Change what you need, send and approve.
2. **The money:** **Products and prices > Purses**. Name `acme`, who pays it, 2,000, and the SUPIs of the people as members. **Open purse**. The amount leaves the payer's
   balance at once, so that balance must have it.
3. **The department first:** **Customers > Company limits**. Company `acme`, party `sales`, amount 500, period month.
4. **Then each person:** company `acme`, party `imsi-999700000000010`, department `sales`, amount 50, period month.
5. **Check:** **Show a company**, `acme`. Both limits are there, with 0 spent. Let the person use some data, and look again: the same amount is counted at the person and at Sales.

What happens at a limit: the service stops for that person, or for the whole department. The others go on. A new month starts at 0.

A purse is at its end when its money is used up. Open the next one before that, under a new name.

## B. A low-latency slice with its own price

Slice type 2, for machines. 200 devices at most. 1 GB costs 5, and in the normal slice 1.

**1. The network.** Change these settings, one function after the other, then send and approve all of them:

| Function | Setting | Value |
|---|---|---|
| NSSF | `network_slices` | Type 2 is there as shipped. Otherwise add it |
| AMF | `supported_slices` | Add SST 2. As shipped only slice 1-000001 is there |
| SMF, UPF | `served_slices` | Empty as shipped, which means all. Leave it |
| NSACF | `slices` | SST 2: `max_ues` 200, `max_pdus` 400. **As shipped only 10 devices and 20 sessions are allowed** |
| Provisioning | `network_profiles` | Copy `default`, name it `machines`, and set its slice to SST 2 |

Restart NSSF, NSACF, provisioning, AMF. The base station must offer the slice too.

**2. The product.** **New product**, **Empty form**:

| | First price | Second price |
|---|---|---|
| Name | low latency | data |
| Service | Data | Data |
| Costs | 1 GB for 5 | 1 GB for 1 |
| Rule | **When**: the slice, "is", SST 2 | none |

Speed profile: `machines`. The price with the rule stands first. Send and approve.

**3. A customer.** **Onboarding** with this product. Its SIM gets the slice from the profile.

**4. Check.** The device connects, and its session is in slice 2. Look at the charge under **What prices depend on > How a charge came about**: the price "low latency" was
used. If it says "data", the session was in the other slice: look at the base station and at the profile.

## C. Calls and SMS

30 days for 15: 300 minutes, 200 SMS and 5 GB.

1. **New product**, **Empty form**, name "Talk 30". **It is a pass or a package**: 30, day, 15.
2. Price "calls": Calls (VoNR) **and** Calls (VoLTE), 100 MIN for 2. **Included**: `calls`, 300 MIN, then pay.
3. Price "sms": SMS, 100 UNIT for 4. **Included**: `sms`, 200 UNIT, then pay.
4. Price "data": Data, 1 GB for 1. **Included**: `data`, 5 GB, then stop.
5. Send and approve. Sell it with `buy`.
6. SMSF, `sms_charging`: it is on as shipped. Switched off, SMS are free.
7. **Check:** one call of two minutes and one SMS. **What is left of the included amounts** says 298 minutes and 199 SMS.

Calls need the data network `ims`. It is in the settings of the SMF as shipped (`ue_ipv4_pools`, `pcscf`).

If you take both kinds of calls in one price, a customer does not notice whether the phone uses 5G or 4G. With two prices of different names under **Included**, there are two amounts.

## D. A roaming partner

The partner has the network code 001-01. Your customers pay 5 for 1 GB there, 20 elsewhere abroad and 1 at home.

**1. Agree with the partner** on: network codes, names and addresses of the SEPP, the certificate authority of each side. Exchange the certificates on a
safe way, never by e-mail alone.

**2. Both networks at once.** All settings are in [Roaming partners](../operations/roaming.md). In short, in your network:

| Function | What |
|---|---|
| SEPP | The partner's SEPP and its certificate authority, and the names of your functions that the partner calls |
| NRF, NSSF, PCF | The partner under `partner_networks` |
| SMF | The partner's CHF, for its customers in your network |
| CHF | The partner under `visited_networks`, for your customers over there |
| NSACF | What the partner may admit in each slice |

**3. The price.** **Ready products**, "roaming", **Copy and change**: partner network 5, abroad 20, home 1. The code 001-01 is in its rules. Change it to your partner's. The order is
important: the partner first, then abroad, then home. Send and approve.

**4. Or a pass:** "travel pass, one price" is 7 days abroad for 15, and "Globetrotter" has 10 GB abroad and 1 GB by satellite in 30 days for 30.

**5. Check** with one SIM at the partner: it connects, 100 MB cost 0.50 (1 GB is 1,000 MB here), and the partner's record has the same amount of data.

Two SEPPs of two real operators were not tried in this release. Plan a day of tests with the partner.

## E. A company that flies drones

1. **Ready products > Packages**, "Sky Delivery": 30 days for 180, with 40 hours of a low-latency link, 2,000 requests to the traffic management, 1,000 tag requests and 1,000 location
   requests. **Use** it, or change the amounts first. Send and approve.
2. Set up slice 2 as in [example B](#b-a-low-latency-slice-with-its-own-price), with the data network `control`: the link has its price only in this slice **and** this data network.
   SMF, `ue_ipv4_pools`: add `control` with a range of addresses. Add the same range at the UPF.
3. Onboard the company's first SIM, then `buy` the package for it. **Members**: the SIMs of the drones. All use the same amounts.
4. **Member limits**: for example `urllc-hours` 10 HOUR, so that one drone cannot use all the flying time.
5. **Check:** **What is left of the included amounts** for the first SIM, before and after a flight.

The same way works for the other packages for cars, ports, hospitals and sensors. Each names its slices and data networks in its prices: open **Show** and set up what it names
before you sell it.

## F. Change a price without a surprise

"Month 30" is to cost 22 and not 20, from the first of the month.

1. **Products**, "Month 30", **Copy and change**. New name "Month 30 (2027)", price of the term 22. Send.
2. The second person reads **What will be proposed**, and approves it on the day.
3. Wait 30 seconds, then sell the new one to one test customer and look at the balance: 22 less.
4. **Take out of sale** the old one. Those who have it keep it until its end.
5. **Customers with renew:** a product out of sale is not bought again. Their package ends with its time, without a message. Before that, tell them and `buy` the new one for them,
   or leave the old one on sale until the last of them has moved.

**The way back:** **Sell again** at the old one, and take the new one out of sale. Nobody who bought in between loses anything.
