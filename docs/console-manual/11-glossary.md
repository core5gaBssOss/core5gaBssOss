# 11. Glossary

[Manual](README.md) · before: [Running the network](10-running-the-network.md)

Words on the screens, in plain language. Numbers in brackets are the documents of 3GPP, TM Forum or GSMA where they are defined.

## Network

| Word | What it is |
|---|---|
| **AMF** | Registers phones, and knows where they are (TS 23.501) |
| **AUSF, UDM, UDR** | Check the SIM, manage the customer data, store it |
| **BSF** | Finds the PCF that looks after a session |
| **CHF** | Charging: asks the catalog for the price, the balance for the money, and grants an amount (TS 32.290) |
| **Data network, DNN** | What a session connects to, such as `internet`, `ims` or the network of a company |
| **EASDF** | Finds a server near the phone |
| **MFAF** | Passes notifications on to those who asked for them |
| **N1 to N115** | Reference points: the numbered lines between two functions. All are on the screen **Reference points** |
| **NEF** | The door for applications of others |
| **NRF** | The list of all functions. Gives them access tokens |
| **NSACF** | Counts devices and sessions in a slice |
| **NSSF** | Chooses the slice |
| **NWDAF** | Analytics of the network |
| **PCF** | Policies: speed and quality |
| **PLMN** | The code of a network: country (MCC) and network (MNC), such as 999-70 |
| **SBI** | The interface between functions: HTTP/2 and JSON (TS 29.500) |
| **SEPP** | The door to the networks of partners |
| **Slice, S-NSSAI** | A network in the network, with a number (SST) and a mark (SD) |
| **SMF, UPF** | The SMF makes data sessions, the UPF carries the data |
| **SMSF, SMSC** | SMS in the 5G network, and the centre that stores and forwards them |
| **SUPI, SUCI** | The identity of a SIM (`imsi-...`), and the same in encrypted form for the radio |

## Charging and products

| Word | What it is |
|---|---|
| **Balance** | The money of a customer |
| **Charging record, CDR** | What was used, when and for how much. Kept in Doris |
| **Fact** | Something the network tells the CHF, such as "the drone has landed". A price can ask for it |
| **Grant** | The amount that a phone may use before it asks again. 512 MB at most as shipped |
| **Included** | An amount that is paid with the package |
| **Member** | Somebody who uses a package that another one pays |
| **Offering** | A product in the words of TM Forum (TMF620) |
| **Pass, package** | A product with a time, paid once |
| **Purse** | Money for a purpose, put aside from a balance |
| **Rating group, service** | The number that tells the CHF what is used: data, calls, SMS, drone requests and so on |
| **Speed step** | A lower speed after an amount of money in a month |
| **Term** | How long a pass or a package is good for |

## Operation

| Word | What it is |
|---|---|
| **Approval** | The yes of a second person |
| **Broker, topic, partition** | A server of the event bus, a named stream of messages, and a part of it that one reader takes |
| **Dead rows** | Old versions of rows that were changed or deleted, and not cleaned up yet |
| **Index** | The sorted list with which a database finds a row without reading all of them |
| **Instance** | One running copy of a function |
| **Lock** | A row or table that one transaction keeps for itself until it ends |
| **OpenBao** | The safe for passwords and keys |
| **Standby** | A server that copies another one and takes over when it fails |
| **Transaction** | Several changes of a database that happen all or not at all |
| **Vacuum** | The cleaning of dead rows |
| **Version of the settings** | Each approved change makes one. You can go back to any of them |
