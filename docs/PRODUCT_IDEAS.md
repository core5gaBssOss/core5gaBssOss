# Product ideas

53 ideas for products that use what this core can do and a common price list cannot express, asked for by the user on 2026-12-30. **They are ideas: none is sold, and a product counts as supported only when it is in
[`readme/products.md`](readme/products.md) with its test cases.** It was not checked whether an operator somewhere sells something similar. Drones, vehicles, tags and partners are simulated in this project.

Eight rules in the charging system are enough for all of them, so most ideas are catalogue data once their rule is built. The column *To build* is an estimate:

- **rule** (15): what the CHF has to know arrives there already; only the rule is missing.
- **rule and signal** (35): the network function knows it, but does not tell the CHF yet.
- **needs a function** (3): the measurement behind it is an estimate or is missing.

What has to be clear before one is sold: consent of the person for everything about places and people, a price that is known before the use begins, and the model informs, the deterministic engine decides.

## You earn

Rule **Share**: a part of a price goes to somebody else.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 1 | **Ask-me money** | An app asks where you are or how you are connected; you allowed it, and part of its price goes to your balance | NEF, CAPIF consent | rule |
| 2 | **Shop next door** | A shop pays when your phone discovers it nearby, and you get data for it | 5G DDNMF | rule |
| 3 | **Landlord's share** | A building owner earns from every GB used over the owner's Wi-Fi or local UPF | TNGF, N3IWF, UPF | rule |
| 4 | **Lend your edge** | A company lets others use its edge server and earns at each discovery | EES | rule |
| 5 | **App royalty** | An app that brings traffic to the network earns a part of the price of that traffic | NEF traffic influence | rule and signal |
| 6 | **Crowd dividend** | A city buys how full a square is; all who agreed and were there share the price | NEF, NWDAF movement | rule and signal |
| 7 | **One-hour consent** | You sell the right to ask about you for one hour; it ends by itself | CAPIF consent, passes | rule and signal |

## The network keeps its promise or you do not pay

Rule **Promise**: a price is given back when a promise is broken.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 8 | **Quality or free** | Remote driving and gaming cost nothing for the minutes in which the network misses the promised quality | PCF, NEF, VAE server | rule and signal |
| 9 | **No-wait promise** | A phone that the network told to wait gets a credit for each minute | SMF congestion control, NWDAF | rule and signal |
| 10 | **Rain check** | A day pass gets longer by the minutes in which the cell was congested | NWDAF congestion, passes | rule and signal |
| 11 | **Forecast or free** | A company pays for a forecast only when it comes true | NWDAF accuracy check | rule and signal |
| 12 | **Message on time** | An SMS that arrives later than promised costs nothing | SMSC, SMSF | rule and signal |
| 13 | **Exact time or free** | A factory pays for network time only while it is within the promised accuracy | TSCTSF | needs a function |
| 14 | **Slice by the deadline** | A slice ordered for Monday 8:00 costs less with each hour it is late | slice management, TMF640 | rule and signal |
| 15 | **Slow is free** | When your speed falls to the last step, further data costs nothing | speed steps | rule and signal |

## You pay for the result, not for the attempt

Rule **Result**: money is held first and taken only when the result is there.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 16 | **Pay on arrival** | A drone delivery costs only when the drone reaches its destination | UAE flight path monitoring | rule and signal |
| 17 | **No flight, no fee** | If the authority or the drone system refuses the flight, all that was paid to prepare it comes back | UUAA, UAE server | rule and signal |
| 18 | **Found or free** | The search for a lost tool costs only when its tag answers | AIOTF | rule and signal |
| 19 | **Pick-up match** | The taxi fee is taken when the phones of driver and guest find each other | 5G DDNMF | rule |
| 20 | **Login that counts** | A partner pays for each customer who really signed in with the SIM, never for a failed try | AKMA, GBA | rule and signal |
| 21 | **Answered calls only** | A delivery firm pays for calls that lasted at least ten seconds | IMS, Diameter Ro | rule |
| 22 | **Seen, then paid** | A picture message costs the sender only when somebody opens it | MMSC | rule |
| 23 | **Stolen phone watch** | A small fee, only when the lost phone shows up again in the network | 5G-EIR, AMF events | rule and signal |
| 24 | **Proof of place** | A signed record that a truck was at a place at a time, paid for each proof | GMLC, LMF | rule and signal |

## A purse with a purpose

Rule **Purse**: one balance for people of several companies, with limits, which closes by itself and gives the rest back.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 25 | **Shipment purse** | The purse travels with the parcel: warehouse, drone and truck pay from it, the rest goes back to the sender | company limits, AIOTF, UAE, VAE | rule |
| 26 | **Building site purse** | All firms on a site pay from one purse, each up to its contract; it closes with the project | company limits, slices | rule |
| 27 | **Class trip purse** | Pupils can call, chat and find each other until the bus is back; what is left goes to the parents | limits, passes, DDNMF | rule |
| 28 | **Two-key purse** | Buyer and seller both confirm the delivery; only then the money moves | balances, tags | rule and signal |
| 29 | **Disaster purse** | An insurer or a city pays the data of everybody in the affected area while the warning lasts | CBCF, AMF area events | rule and signal |
| 30 | **Care purse** | A family pays for the tag, the calls and the emergency visits of a grandparent, each with its own limit | limits, AIOTF, GMLC | rule |
| 31 | **Festival stall purse** | Each stall has a limit for payments, cameras and staff; the organiser gets the rest back | limits, slices | rule |

## The price follows the network

Rule **Network price**: the price depends on how busy or how green the network is, and is fixed when you start.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 32 | **Quiet network price** | Data is cheaper where and when the network is empty | NWDAF slice load, data network performance | rule and signal |
| 33 | **It can wait** | You ask for a big download, the network does it in a quiet hour and tells you the price before | background data policy (PCF, NWDAF) | rule and signal |
| 34 | **Move over and earn** | In a crowded place you get a credit for going to Wi-Fi | NWDAF congestion, TNGF | rule and signal |
| 35 | **Last-minute slice** | An empty slice is sold by the hour, cheaper the emptier it is | NSI load, slice prices | rule and signal |
| 36 | **Green data** | The price falls when the slice needs little energy for each GB | NWDAF energy estimate | needs a function |
| 37 | **Energy budget** | A company's limit is in kWh in place of EUR | NWDAF energy estimate, company limits | needs a function |
| 38 | **Patient machines** | Meters and sensors that let the network choose the time pay almost nothing | RedCap, background data policy | rule and signal |

## Together it is cheaper

Rule **Group price**: the price depends on how many take part.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 39 | **Convoy price** | The more vehicles drive together, the cheaper each message | VAE groups | rule and signal |
| 40 | **Full stadium price** | Each fan who joins the premium slice makes it cheaper for all | NSACF, slices | rule and signal |
| 41 | **Side by side** | Two friends have cheaper data while they are near each other | 5G DDNMF | rule and signal |
| 42 | **Swarm price** | Ten drones in one corridor pay less for each control link | UAE server, slices | rule and signal |
| 43 | **Shared ride** | Everybody in the car pays an equal part of its data | shared balance, V2X slice | rule and signal |

## It costs only while it matters

Rule **Switch**: an event in the network starts and stops the charge.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 44 | **Pay while it moves** | A rental car costs nothing on the days it stands still | AMF location events, NWDAF movement | rule and signal |
| 45 | **Silent guard** | A tracker is free inside its area and costs only after it leaves | AMF area of interest, GMLC | rule and signal |
| 46 | **Hands on the wheel** | Remote help is paid only for the minutes in which a person steers | UAE control modes, VAE sessions | rule and signal |
| 47 | **Second pilot** | A standby drone system costs little, and its full price only when it takes over | UAE change of drone system | rule and signal |
| 48 | **Cheapest door** | At a border or a doorway the session takes the cheapest of your balances, abroad, at home or on Wi-Fi | RAT type, roaming scope | rule and signal |

## Giving and protecting

Rule **Gift and guard**: money or data goes to others, or stays with you.

| # | Product | Idea | Uses | To build |
|---|---|---|---|---|
| 49 | **Give a kilometre** | You send connected driving minutes to a phone number | passes, balances | rule |
| 50 | **Leftovers that help** | What you did not use this month goes to an ambulance or a school that you chose | balances, slices | rule |
| 51 | **Neighbour's loan** | You lend data to a neighbour, and it comes back next month by itself | balances, passes | rule and signal |
| 52 | **Strange use stops** | When the use of a phone suddenly looks wrong, spending stops and you decide first | NWDAF abnormal behaviour | rule and signal |
| 53 | **Bill you can check** | Each amount on the bill can be calculated again by you, with the price and the use of that moment | CHF rating evidence | rule |
