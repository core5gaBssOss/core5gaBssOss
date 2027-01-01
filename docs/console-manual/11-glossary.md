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

## All functions in full

The same names and specifications are on the page of each function. Source: `gui/schema-gen/function-names.txt`.

| Short | Full name | Specified in |
|---|---|---|
| AANF | AKMA Anchor Function | TS 33.535, TS 29.535 |
| ADM | AIoT Data Management | TS 23.369, TS 29.369 |
| ADRF | Analytics Data Repository Function | TS 23.288, TS 29.575 |
| AIOTF | Ambient IoT Function | TS 23.369, TS 29.569 |
| AKMA-AF | AKMA Application Function | TS 33.535, TS 29.535 |
| AMF | Access and Mobility Management Function | TS 23.501, TS 29.518 |
| AUSF | Authentication Server Function | TS 33.501, TS 29.509 |
| The balances of every product are kept here. | Prepay Balance Management | TMF654 |
| BSF | Binding Support Function | TS 23.501, TS 29.521 |
| CAPIF | Common API Framework | TS 23.222, TS 29.222 |
| CBCF | Cell Broadcast Centre Function | TS 23.041, TS 29.518 |
| The CHF works out the price of every product. | Charging Function | TS 32.290, TS 32.291 |
| DCCF | Data Collection Coordination Function | TS 23.288, TS 29.574 |
| DCSF | Data Channel Signalling Function | TS 23.228, TS 29.175 |
| 5G DDNMF | 5G Direct Discovery Name Management Function | TS 23.304, TS 24.554 |
| EASDF | Edge Application Server Discovery Function | TS 23.548, TS 29.556 |
| EES | Edge Enabler Server | TS 23.558, TS 29.558 |
| 5G-EIR | 5G-Equipment Identity Register | TS 23.501, TS 29.511 |
| BSF (GBA) | Bootstrapping Server Function | TS 33.220, TS 29.309 |
| GMLC | Gateway Mobile Location Centre | TS 23.273, TS 29.515 |
| Example NF | Example Network Function | TS 29.510 |
| HSS | Home Subscriber Server | TS 23.632, TS 29.562 |
| I-CSCF | Interrogating Call Session Control Function | TS 23.228, TS 24.229 |
| IMS AS | IMS Application Server | TS 23.228, TS 24.229 |
| IMS-GWF | IMS Gateway Function | TS 32.260, TS 32.299 |
| LI-ADMF | LI Administration Function | TS 33.127, TS 33.128 |
| LI-MDF | Mediation and Delivery Function 2 | TS 33.127, TS 33.128 |
| LI-MDF3 | Mediation and Delivery Function 3 | TS 33.127, TS 33.128 |
| LMF | Location Management Function | TS 38.305, TS 29.572 |
| MCP server | Model Context Protocol server | MCP |
| MFAF | Messaging Framework Adaptor Function | TS 23.288, TS 29.576 |
| MMSC | Multimedia Messaging Service Centre | TS 32.270 |
| N3IWF | Non-3GPP InterWorking Function | TS 23.501, TS 24.502 |
| NEF | Network Exposure Function | TS 23.501, TS 29.522 |
| Node configuration | Node configuration service | our own, no standard |
| NRF | Network Repository Function | TS 23.501, TS 29.510 |
| NSACF | Network Slice Admission Control Function | TS 23.501, TS 29.536 |
| NSMS | Network slice management | TS 28.531, TS 28.541 |
| NSSAAF | Network Slice-specific and SNPN Authentication and Authorization Function | TS 23.501, TS 29.526 |
| NSSF | Network Slice Selection Function | TS 23.501, TS 29.531 |
| NSSMS | Network slice subnet management | TS 28.531, TS 28.541 |
| NSWOF | Non-Seamless WLAN Offload Function | TS 33.501, TS 29.509 |
| NWDAF | Network Data Analytics Function | TS 23.288, TS 29.520 |
| Operator console | Operator console | our own, no standard |
| Performance | Performance measurements | TS 28.532, TS 28.550 |
| PCF | Policy Control Function | TS 23.503, TS 29.512 |
| P-CSCF | Proxy Call Session Control Function | TS 23.228, TS 24.229 |
| The catalog keeps every product and its prices. | Product Catalog Management | TMF620 |
| Every sale of a product goes through here. | Product ordering and activation | TMF622 |
| Roaming agreements | Roaming and interconnect agreements | TMF651 |
| SCP | Service Communication Proxy | TS 23.501, TS 29.500 |
| S-CSCF | Serving Call Session Control Function | TS 23.228, TS 24.229 |
| SEPP | Security Edge Protection Proxy | TS 33.501, TS 29.573 |
| SMF | Session Management Function | TS 23.501, TS 29.502 |
| SMSC | Short Message Service Centre | TS 23.040, TS 23.540 |
| SMSF | Short Message Service Function | TS 23.540, TS 29.540 |
| Subscriber management | Party and customer management | TMF632 |
| TNGF | Trusted Non-3GPP Gateway Function | TS 23.501, TS 24.502 |
| TSCTSF | Time Sensitive Communication and Time Synchronization Function | TS 23.501, TS 29.565 |
| UAE | UAS Application Enabler server | TS 23.255, TS 29.257 |
| UCMF | UE radio Capability Management Function | TS 23.501, TS 29.673 |
| UDM | Unified Data Management | TS 23.501, TS 29.503 |
| UDR | Unified Data Repository | TS 23.501, TS 29.504 |
| UDSF | Unstructured Data Storage Function | TS 23.501, TS 29.598 |
| UPF | User Plane Function | TS 23.501, TS 29.244 |
| VAE | V2X Application Enabler server | TS 23.286, TS 29.486 |
