# Product ideas

53 products that use what this core can do and that a common price list cannot express, asked for by the user on 2026-12-30.

**What works:** the charging of each one. `scripts/test/ideas-in-containers.sh` plays every product on the real CHF, product catalogue, provisioning, balances and Doris, for a consumer and for an enterprise who pays half, and compares every
charge, share, purse and balance with amounts worked out by hand.

**What does not work yet:** for 24 of them everything the CHF has to know is in the charging request or in the catalogue. For 21 more a network function tells it (ADR-1004, ADR-1008, ADR-1009, ADR-1011 to ADR-1016); ten of these are tested from the network function to the CHF in one run, the other eleven at both ends. For the other 8
somebody still has to tell the CHF what happens. The last column names it. Today the test does that over the CHF's own interface (`PUT /chf-admin/v1/facts/{subject}/{fact}`, ADR-1003). Partners, drones, vehicles, tags and phones are simulated here. It was not checked whether an operator somewhere sells something similar.

A product about places or people needs the consent of the person, and its price has to be known before the use begins. The model informs, the deterministic engine decides.

## You earn

A part of a price goes to somebody else.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 1 | **Ask-me money** | An app asks where you are or how you are connected; you allowed it, and part of its price goes to your balance | NEF, CAPIF consent | `share`, `personSharePercent` | - |
| 2 | **Shop next door** | A shop pays when your phone discovers it nearby, and you get data for it | 5G DDNMF | `share`, `personSharePercent` | - |
| 3 | **Landlord's share** | A building owner earns from every GB used over the owner's Wi-Fi or local UPF | TNGF, N3IWF, UPF | `share`, `personSharePercent` | - |
| 4 | **Lend your edge** | A company lets others use its edge server and earns at each discovery | EES | `share`, `personSharePercent` | - |
| 5 | **App royalty** | An app that brings traffic to the network earns a part of the price of that traffic | NEF traffic influence | `share`, `personSharePercent` | - |
| 6 | **Crowd dividend** | A city buys how full a square is; all who agreed and were there share the price | NEF, NWDAF movement | purse, rest to the members | who was in the square |
| 7 | **One-hour consent** | You sell the right to ask about you for one hour; it ends by itself | CAPIF consent, passes | `personSharePercent`, a fact in `chargingScope` | - |

## The network keeps its promise or you do not pay

A price is given back when a promise is broken.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 8 | **Quality or free** | Remote driving and gaming cost nothing for the minutes in which the network misses the promised quality | PCF, NEF, VAE server | `chargedWhile`, `chargedIf` | - (VAE server) |
| 9 | **No-wait promise** | A phone that the network told to wait gets a credit for each minute | SMF congestion control, NWDAF | `chargedWhile`, `chargedIf` | - |
| 10 | **Rain check** | A day pass gets longer by the minutes in which the cell was congested | NWDAF congestion, passes | a fact with an end in `chargingScope` | the time to give back |
| 11 | **Forecast or free** | A company pays for a forecast only when it comes true | NWDAF accuracy check | `chargedWhile`, `chargedIf` | the forecast came true |
| 12 | **Message on time** | An SMS that arrives later than promised costs its receiver nothing | SMSC, SMSF | `chargedWhile`, `chargedIf` | - (SMSF) |
| 13 | **Exact time or free** | A factory pays for network time only while it is within the promised accuracy | TSCTSF | `chargedWhile`, `chargedIf` | - (TSCTSF) |
| 14 | **Slice by the deadline** | A slice ordered for Monday 8:00 costs less with each hour it is late | slice management, TMF640 | a fact in `chargingScope` | hours late |
| 15 | **Slow is free** | When your speed falls to the last step, further data costs nothing | speed steps | `chargedWhile`, `chargedIf` | - (CHF) |

## You pay for the result, not for the attempt

Money is held first and taken only when the result is there.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 16 | **Pay on arrival** | A drone delivery costs only when the drone reaches its destination | UAE flight path monitoring | `chargedIf` | - |
| 17 | **No flight, no fee** | If the authority or the drone system refuses the flight, all that was paid to prepare it comes back | UUAA, UAE server | `chargedIf` | - (the refusal of the operator's route planning) |
| 18 | **Found or free** | The search for a lost tool costs only when its tag answers | AIOTF, NEF | a price for the result, the NEF setting `only_results` (ADR-1010) | - |
| 19 | **Pick-up match** | The taxi fee is taken when the phones of driver and guest find each other | 5G DDNMF | a price for each match | - |
| 20 | **Login that counts** | A partner pays for each customer who really signed in with the SIM, never for a failed try | AKMA, GBA | a price for each login | - (NEF: the partner asks for the key of a login with AKMA; each request that succeeds costs, also a second one for the same login) |
| 21 | **Answered calls only** | A delivery firm pays for calls that lasted at least ten seconds | IMS, Diameter Ro | `freeBelowSeconds` | - |
| 22 | **Seen, then paid** | A picture message costs the sender only when somebody opens it | MMSC | a price for the message type | - |
| 23 | **Stolen phone watch** | A small fee, only when the lost phone shows up again in the network | 5G-EIR, AMF events | `chargedIf` | the phone was seen |
| 24 | **Proof of place** | A signed record that a truck was at a place at a time, paid for each proof | GMLC, LMF | a price for each proof, signed (ADR-1005) | - |

## A purse with a purpose

One balance for people of several companies, with limits, which closes by itself and gives the rest back.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 25 | **Shipment purse** | The purse travels with the parcel: warehouse, drone and truck pay from it, the rest goes back to the sender | company limits, AIOTF, UAE, VAE | purse | - |
| 26 | **Building site purse** | All firms on a site pay from one purse, each up to its contract; it closes with the project | company limits, slices | purse | - |
| 27 | **Class trip purse** | Pupils can call, chat and find each other until the bus is back; what is left goes to the parents | limits, passes, DDNMF | purse | - |
| 28 | **Two-key purse** | Buyer and seller both confirm the delivery; only then the money moves | balances, tags | purse with `confirmBy` | - |
| 29 | **Disaster purse** | An insurer or a city pays the data of everybody in the affected area while the warning lasts | CBCF, AMF area events | purse, members added and removed | who is in the area |
| 30 | **Care purse** | A family pays for the tag, the calls and the emergency visits of a grandparent, each with its own limit | limits, AIOTF, GMLC | purse | - |
| 31 | **Festival stall purse** | Each stall has a limit for payments, cameras and staff; the organiser gets the rest back | limits, slices | purse | - |

## The price follows the network

The price depends on how busy or how green the network is, and is fixed when you start.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 32 | **Quiet network price** | Data is cheaper where and when the network is empty | NWDAF slice load, data network performance | a fact in `chargingScope` | - (NWDAF) |
| 33 | **It can wait** | You ask for a big download, the network does it in a quiet hour and tells you the price before | background data policy (PCF, NWDAF) | a fact in `chargingScope` | - (NEF, PCF) |
| 34 | **Move over and earn** | In a crowded place you get a credit for going to Wi-Fi | NWDAF congestion, TNGF | `personSharePercent`, paid by the operator | the phone went to Wi-Fi |
| 35 | **Last-minute slice** | An empty slice is sold by the hour, cheaper the emptier it is | NSI load, slice prices | a fact in `chargingScope` | - (NWDAF) |
| 36 | **Green data** | The price falls when the slice needs little energy for each GB | NWDAF energy estimate | a fact in `chargingScope` | - (the energy is an estimate) |
| 37 | **Energy budget** | A company's limit is in kWh in place of EUR | NWDAF energy estimate, company limits | `refuseIf` | the energy used, an estimate; prices are in EUR, not kWh |
| 38 | **Patient machines** | Meters and sensors that let the network choose the time pay almost nothing | RedCap, background data policy | a fact in `chargingScope` | - (PCF, for a slice) |

## Together it is cheaper

The price depends on how many take part.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 39 | **Convoy price** | The more vehicles drive together, the cheaper each message | VAE groups | a fact in `chargingScope` | - (VAE server) |
| 40 | **Full stadium price** | Each fan who joins the premium slice makes it cheaper for all | NSACF, slices | a fact in `chargingScope` | - (NWDAF) |
| 41 | **Side by side** | Two friends have cheaper data while they are near each other | 5G DDNMF | a fact in `chargingScope` | - (VAE server) |
| 42 | **Swarm price** | Ten drones in one corridor pay less for each control link | UAE server, slices | a fact in `chargingScope` | - (UAE server) |
| 43 | **Shared ride** | Everybody in the car pays an equal part of its data | shared balance, V2X slice | purse of several owners | - |

## It costs only while it matters

An event in the network starts and stops the charge.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 44 | **Pay while it moves** | A rental car costs nothing on the days it stands still | AMF location events, NWDAF movement | `chargedWhile` | - |
| 45 | **Silent guard** | A tracker is free inside its area and costs only after it leaves | AMF area of interest, GMLC | `chargedWhile` | - |
| 46 | **Hands on the wheel** | Remote help is paid only for the minutes in which a person steers | UAE control modes, VAE sessions | `chargedWhile` | - (VAE server) |
| 47 | **Second pilot** | A standby drone system costs little, and its full price only when it takes over | UAE change of drone system | `chargedWhile` | - (UAE server) |
| 48 | **Cheapest door** | At a border or a doorway the session takes the cheapest of your balances, abroad, at home or on Wi-Fi | RAT type, roaming scope | `cheapest` | - |

## Giving and protecting

Money or data goes to others, or stays with you.

| # | Product | Idea | Uses | Rule | Told by the test, not yet by the network |
|---|---|---|---|---|---|
| 49 | **Give a kilometre** | You send connected driving minutes to a phone number | passes, balances | purse with `confirmBy` | - |
| 50 | **Leftovers that help** | What you did not use this month goes to an ambulance or a school that you chose | balances, slices | purse with `restTo` | - |
| 51 | **Neighbour's loan** | You lend data to a neighbour, and it comes back next month by itself | balances, passes | purse with `repaidBy` | - |
| 52 | **Strange use stops** | When the use of a phone suddenly looks wrong, spending stops and you get an SMS; without an answer it goes on after an hour | NWDAF abnormal behaviour, SMSC | `refuseIf` with a `message` (ADR-1011) | - |
| 53 | **Bill you can check** | Each amount on the bill can be calculated again by you, with the price and the use of that moment | CHF rating evidence | rating evidence (ADR-0867) | - |
