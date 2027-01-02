# Manual of the operator console

How to run the network, its products and its customers from the screens, from the first start on. It describes v0.5.0.
The pictures are from the preview with sample data.

![Network overview](images/overview.jpg)

| Chapter | What you can do after it |
|---|---|
| [1. First start](1-first-start.md) | Install the lab, open the console, sign in, know the roles and the two-person rule |
| [2. Monitoring](2-monitoring.md) | Read the overview, find what is wrong |
| [3. Network functions](3-network-functions.md) | Change a setting, go back to an older version, restart, see databases and reference points |
| [4. Set up a network](4-set-up-a-network.md) | Go through the settings of a new network in the right order: slices, addresses, limits, speeds, charging |
| [5. Products and prices](5-products.md) | Build a product, from a simple price to a shared package with speed steps |
| [6. Customers and companies](6-customers.md) | Onboard a customer, sell, suspend, end, set company limits, purses |
| [7. When something does not work](7-troubleshooting.md) | Messages, causes, what to do |
| [8. Databases and event bus](8-databases-and-event-bus.md) | See how hard PostgreSQL, Doris and Kafka work, find slow statements, and improve them |
| [9. Complete examples](9-complete-examples.md) | A company, a slice, calls, a roaming partner and drones, from nothing to the check at the end |
| [10. Running the network](10-running-the-network.md) | What to do each day, week and month, a planned change, and what to do when something breaks |
| [11. Glossary](11-glossary.md) | All short names and words on the screens |
| [12. Network data](12-network-data.md) | Block a stolen phone, say how each kind of SMS is treated, bring many rows from a file |
| [Settings of every function](settings/README.md) | What each setting does, its kind and the value it is shipped with |

**In a hurry?** [First start](1-first-start.md), then [your first product](5-products.md#example-1-a-day-pass), then
[your first customer](6-customers.md#onboard-a-customer).

## Start with what you do

| You are | Read |
|---|---|
| New here | [1](1-first-start.md), [2](2-monitoring.md), then example [C](9-complete-examples.md#c-calls-and-sms) |
| Network engineer | [3](3-network-functions.md), [4](4-set-up-a-network.md), examples [B](9-complete-examples.md#b-a-low-latency-slice-with-its-own-price) and [D](9-complete-examples.md#d-a-roaming-partner) |
| Product manager | [5](5-products.md), examples [C](9-complete-examples.md#c-calls-and-sms), [E](9-complete-examples.md#e-a-company-that-flies-drones) and [F](9-complete-examples.md#f-change-a-price-without-a-surprise) |
| Shop and customer care | [6](6-customers.md), [7](7-troubleshooting.md#customers) |
| Database administrator | [8](8-databases-and-event-bus.md), [backup](../operations/schema-migrations-and-backup.md) |
| In charge of operation | [2](2-monitoring.md), [7](7-troubleshooting.md), [10](10-running-the-network.md) |
| The second person | [Approvals](1-first-start.md#every-change-needs-a-second-person), [a planned change](10-running-the-network.md#a-planned-change) |

## What the console cannot do yet

- **People and roles:** there is no screen to create an operator, grant a role or read the audit trail. See [chapter 1](1-first-start.md#operators-and-roles).
- **The country and network code of the AMF** (999-70) is fixed in its program. A network with another code needs a new build.
- **A setting takes effect with a restart** of its function. A product or price does not need one.
- **Databases** are shown and not changed: load, statements, tables, sessions and server settings, but never a row of data. The console proposes improvements and does not carry them out.
- The charts start when the page is opened. Longer history is in Prometheus.
- The console is in English only.
