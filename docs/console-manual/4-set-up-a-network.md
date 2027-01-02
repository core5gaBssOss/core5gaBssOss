# 4. Set up a network

[Manual](README.md) · before: [Network functions](3-network-functions.md) · next: [Products and prices](5-products.md)

The lab starts with settings that work together: network 999-70, one slice, internet and voice. To make it yours, go through these steps in this
order. Send all changes, have them approved, then restart the functions in the order of the table at the end.

## Step 1: Network code

The code of the network (999-70, a code for tests) is in several functions. In this release **the AMF has it fixed in its program**. You
can see it in the settings of the others (`home_plmns`, `serving_plmn_id`, `plmn_id`), but leave it: a code of your own needs a new build first.

## Step 2: Slices

A slice is a number (SST: 1 broadband, 2 low latency, 3 many devices) and often a mark (SD). A new slice must be known to each of these:

| Function | Setting | What to enter |
|---|---|---|
| NSSF | `network_slices` | The slice |
| AMF | `supported_slices` | The slice |
| SMF | `served_slices` | Leave it empty to serve all. Otherwise the slice and its data networks |
| UPF | `served_slices` | The same |
| NSACF | `slices` | The most phones and the most sessions. **As shipped 100 phones and 200 sessions**, enough for a test |
| Provisioning | `network_profiles` | A profile whose customers get the slice |

The base stations must offer it too. That is set there, not here. More: [slice limits](../operations/slice-limits.md).

## Step 3: Data networks and addresses

| Function | Setting | What to enter |
|---|---|---|
| SMF | `ue_ipv4_pools` | A range of addresses for each data network, such as `internet` and `ims` |
| UPF | `n6`, UE pools | **The same ranges**, otherwise the answers do not find their way back |
| SMF | `dns` | The name servers that phones get |
| SMF | `pcscf` | For calls: the addresses of the call server |

The range must be large enough for all phones at one time: a /16 has about 65,000 addresses.

## Step 4: Speed and quality

- **Profiles:** Provisioning, `network_profiles`. A profile is what a customer gets in the network: slices, data network, top speed up and down, SMS.
  A product names a profile as its **speed profile**. Copy the profile `default` and change the speed.
- **Steps:** a customer gets slower after an amount of money in a month. Two settings belong together, and the names of the steps must be the same:

| Function | Setting | As shipped |
|---|---|---|
| CHF | `policy_counters` | From 10 spent: `100-mbps`. From 20: `10-mbps`. From 30: `1-mbps` |
| PCF | `policy_counter_actions` | What each name means: 100, 10 and 1 Mbit/s |
| CHF | `max_volume_grant_megabytes` | 512. The limit is checked when a grant ends, so a smaller grant gets closer to it and makes more requests |

- **Calls:** PCF, `media_component_policies`. **Quality on demand for applications:** PCF, `qos_reference_policies`.

## Step 5: Charging

| Function | Setting | What to choose |
|---|---|---|
| CHF | `customer_products`, enabled | **Switch it on before you sell.** On: each customer pays by the products that they have. Off, as shipped: everybody pays by whatever product in the catalog fits |
| CHF | `customer_products`, default offerings | The tariff for those without a fitting product. Empty: they get no service |
| SMF | `charging_enabled` | On. Off means that nobody pays and nothing is limited |
| SMF | `quota_threshold_percent` | When a phone asks for more, before its grant has run out |
| SMSF | `sms_charging` | SMS: charged or not, before or after delivery |
| CHF and SMSC | `strange_use`, `operator_messages` | Optional: stop a use that looks strange and ask the customer by SMS. Both have to be on |

## Step 6: Security

Look at these before anybody but you can reach the network:

| Function | Setting | Should be |
|---|---|---|
| All | `oauth2_required` | On |
| UDR | `test_data` | Off. Otherwise test customers with known keys exist |
| AMF | `nas_security` | The strong algorithms first |
| SMF | `up_security` | Encryption of user data as you need it |
| UDM | acceptance of unprotected identities | Off when all your SIMs hide their identity |
| AMF | `equipment_check` | On if stolen devices should be refused |

## Step 7: Restart and check

Approve everything, then restart in this order and wait until each is green:

1. UDR, UDM, AUSF, NSSF, NSACF
2. CHF, provisioning
3. PCF
4. UPF, then SMF
5. AMF. Phones register again

Then check: the overview has nothing under "Needs a person", a test phone connects (`make lab-phone` in the lab), and its charge can be seen under
**What prices depend on > How a charge came about**.

## More functions

| You want | Guide |
|---|---|
| Wi-Fi and other access | [Non-3GPP access](../operations/non-3gpp-access.md), [Wi-Fi with the SIM](../operations/wifi-with-the-sim.md) |
| Partner networks | [Roaming](../operations/roaming.md) |
| Servers at the edge | [Edge servers](../operations/edge-servers.md) |
| Public warnings | [Public warnings](../operations/public-warnings.md) |
| Messages between applications and devices | [Messages for machines](../operations/messages-for-machines.md) |
| Functions that take over from each other | [Failover](../operations/failover.md) |
| Backup and new versions | [Migrations and backup](../operations/schema-migrations-and-backup.md) |
