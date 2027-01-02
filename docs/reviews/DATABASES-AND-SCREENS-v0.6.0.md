# Databases and screens of all network functions and business domains

Measured on branch v0.6.0 on 2 January 2027, from the console's schemas, the migrations, the code and the management model of 3GPP (TS 28.541, TS 28.538). `nfs/sealdd` is not finished and not counted.

## Result

- **All 78 programs have a settings screen**, with 1,905 settings and 4,908 single fields.
- **77 of 78 keep their settings in PostgreSQL**, in 1,352 tables of their own. The one left, `node-config`, holds the address of that database. Version 0.5.0, which TESTMASTER runs, has none of these tables.
- **The console did not say so.** The Databases page of the UDM said "no database". ADR-1110 corrects this.
- **22 functions keep what they know in memory only** and lose it at a restart.
- **The network code 999/70 is fixed in the program of the AMF** and as a default in the UDM. No screen can change it.
- **The AMF ignores the total speed of a subscriber** that the Provisioning screen offers.

## What is missing, the most important first

| # | Gap | Effect | Where |
|---|---|---|---|
| 1 | The AMF's own network code (MCC 999, MNC 70) is in the code, also in the serving network name of the authentication | The core cannot serve an operator's real network without a new build | `nfs/amf/src/ngap_task.hpp:44`, `ngap_task.cpp:208`, `nas_codec.cpp:122` |
| 2 | The UDM takes 99970 when a request names no network | The same | `nfs/udm/src/main.cpp:196` |
| 3 | The network code is set apart in 16 functions | One change is 16 changes, and they can differ | `home_plmns`, `plmn_id`, `mcc`/`mnc`, `serving_plmn_id` |
| 4 | The AMF never reads the total speed of a subscriber (`subscribedUeAmbr`). It tells the radio 1 Gbit/s down and 500 Mbit/s up for everyone | The total speed set in a network profile has no effect at the radio; the speed of each session is a different value | `nfs/amf/src/initial_context_setup.cpp:185`, `handover_messages.cpp:375` |
| 5 | 22 functions keep registrations, policies, bindings or subscriptions in memory only | After a restart these are gone until the phone or the other function sends them again | column "Its data" below |
| 6 | The HSS has its subscribers in its settings, not in a database | Good for a laboratory, not for many subscribers | `config/hss.json`, `subscribers` and `ims_subscriptions` |
| 7 | The AMF uses only the slices of a subscriber's access data. It does not use the service area restriction, the barred radio types or the barring of data | A limit in the UDR is not enforced by the AMF (the SMF does use the barring of data) | no such name in `nfs/amf/src` |
| 8 | When no policy gives a session speed, the SMF takes 1 Mbit/s; the PCF's own default is 1 Gbit/s. Both are in the code | Cannot be set on a screen | `nfs/smf/src/main.cpp:8802`, `nfs/pcf/src/main.cpp:237` |
| 9 | `self_base_url` is on the screens of BSF, EIR, GMLC, LMF, SCP and SMSF, and `oauth2_required` on the screen of the S-CSCF, but the programs never read them | Changing them does nothing | second check of all settings against the code |
| 10 | Waiting times and retries of a few functions are in the code | Cannot be set | AMF, NSACF, SMF, CHF, provisioning |
| 11 | No screen for balances, customers, roaming agreements and bills | They are reached over their interfaces only | planned for v0.7.0 (ADR-1070) |
| 12 | Attributes of the standard without a field of that name | See the last column below; these come with step O, the operations interface | TS 28.541 |
| 13 | Seven attributes that the standard gives to every function (label, priority, energy, trace and measurement groups, virtual machine, SBI name) have no field of that name | The SBI name is our `advertised_fqdn`; the others are missing | TS 28.541 |

## Business domains

| Domain | Settings on the screen | Business data on the screen |
|---|---|---|
| Product catalog | yes | yes: offers, prices, rules, with approval |
| Provisioning | yes: slices, data networks, speeds, SMS for each product | yes: orders, changes, company limits, purses, consent, what is left; new: the data of one subscriber (ADR-1110) |
| Balance management | yes | partly: limits and purses; **no screen for the balance and its history** |
| Subscriber management | yes | **none** for customers and parties |
| Roaming and interconnect | yes | **none** for agreements and TAP files |
| Charging function | yes | yes: charges explained, facts |
| Settings store | yes | history and return to an older value, for each function |

## Every program

- **Settings**: settings / single fields on the screen.
- **Tables**: PostgreSQL tables of its settings.
- **Live**: settings that work at once; the others need a restart, which the console asks for.
- **Its data**: where it keeps what it knows while it runs.
- **Standard, no field of that name**: compared by name, so one of our settings may do the same under another name.

### Core network

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| AKMA Anchor Function (`aanf`) | 22 / 41 | 14 | 5 | Valkey | aanfInfo, commModelList, pLMNInfoList |
| Access and Mobility Management Function (`amf`) | 60 / 147 | 32 | 6 | Valkey | amfInfo, amfSetRef, cNSIIdList, commModelList, mappedCellIdInfoList, mdtUserConsentReqList, nTNPLMNRestrictionsList, satelliteBackhaulInfoList, satelliteCoverageInfoList, sliceExpiryInfo |
| Authentication Server Function (`ausf`) | 17 / 38 | 12 | 5 | Valkey | ausfInfo, commModelList, plmnInfoList |
| Binding Support Function (`bsf`) | 14 / 33 | 12 | 5 | **memory only** | bsfInfo, cNSIIdList, commModelList, pLMNInfoList |
| Cell Broadcast Centre Function (`cbcf`) | 21 / 40 | 13 | 5 | Valkey | - |
| Edge Application Server Discovery Function (`easdf`) | 24 / 43 | 15 | 5 | memory: calls or sessions in progress only | easdfInfo, isOnboardSatellite, onboardSatelliteId, plmnId, serverAddr |
| 5G-Equipment Identity Register (`eir`) | 15 / 36 | 16 | 6 | memory: calls or sessions in progress only | commModelList, plmnIdList, snssaiList |
| Bootstrapping Server Function (`gba-bsf`) | 24 / 47 | 15 | 3 | **memory only** | - |
| Gateway Mobile Location Centre (`gmlc`) | 14 / 33 | 12 | 5 | **memory only** | commModelList, gmlcInfo, pLMNInfoList |
| Example Network Function (`hello-nf`) | 1 / 1 | 1 | 0 | memory: calls or sessions in progress only | - |
| Location Management Function (`lmf`) | 14 / 33 | 12 | 5 | **memory only** | aIMLInferenceFunctionRef, commModelList, ephemerisInfos, lmfInfo, mLModelRefList, mappedCellIdInfoList, plmnIdList, trpInfoList |
| Multicast/Broadcast Service Function (`mbsf`) | 27 / 52 | 11 | 3 | Valkey | - |
| Multicast/Broadcast Session Management Function (`mbsmf`) | 38 / 79 | 17 | 15 | Valkey | commModelList, mbSmfInfo, plmnIdList |
| Multicast/Broadcast Service Transport Function (`mbstf`) | 31 / 48 | 11 | 5 | Valkey | - |
| MMTel Enabler Server (`mmtel`) | 25 / 63 | 17 | 4 | Valkey | - |
| Message Gateway (`msggw`) | 28 / 54 | 14 | 7 | Valkey | - |
| MSGin5G Server (`msgin5g`) | 32 / 67 | 18 | 6 | Valkey | - |
| Network Repository Function (`nrf`) | 16 / 19 | 4 | 2 | Valkey | aIoTNRFMapping, cNSIIdList, managedNFProfile, nFProfileList, nrfInfo, plmnInfoList |
| Network Slice Admission Control Function (`nsacf`) | 21 / 57 | 20 | 7 | **memory only** | nsacfInfo, nsacfInfoSnssai |
| Network Slice-specific and SNPN Authentication and Authorization Function (`nssaaf`) | 24 / 50 | 16 | 5 | **memory only** | cNSIIdList, commModelList, nssafInfo, pLMNInfoList |
| Network Slice Selection Function (`nssf`) | 25 / 75 | 28 | 8 | **memory only** | cNSIIdList, commModelList, pLMNInfoList |
| Policy Control Function (`pcf`) | 43 / 935 | 237 | 13 | **memory only** | PcfInfo, commModelList, configurable5QISetRef, dynamic5QISetRef, pLMNInfoList, predefinedPccRuleSetRefs, supportedBMOList |
| Service Communication Proxy (`scp`) | 13 / 21 | 8 | 2 | **memory only** | address, scpInfo, supportedFuncList |
| Security Edge Protection Proxy (`sepp`) | 25 / 49 | 22 | 4 | **memory only** | sEPPId, sEPPType, seppInfo |
| Session Management Function (`smf`) | 64 / 141 | 36 | 10 | Valkey | SmfInfo, cNSIIdList, commModelList, configurable5QISetRef, dnaiSatelliteMappingList, dynamic5QISetRef, nRTACList |
| Time Sensitive Communication and Time Synchronization Function (`tsctsf`) | 18 / 45 | 14 | 5 | **memory only** | commModelList, pLMNInfoList, tsctsfInfo |
| UE radio Capability Management Function (`ucmf`) | 24 / 43 | 13 | 5 | Valkey | - |
| Unified Data Management (`udm`) | 33 / 76 | 22 | 5 | **memory only** | commModelList, eCSAddrConfigInfo, pLMNInfoList, udmInfo |
| Unified Data Repository (`udr`) | 22 / 41 | 13 | 5 | own PostgreSQL | pLMNInfoList, udrInfo |
| Unstructured Data Storage Function (`udsf`) | 23 / 42 | 14 | 5 | Valkey | plmnInfoList, udsfInfo |
| User Plane Function (`upf`) | 27 / 68 | 17 | 3 | **memory only** | cNSIIdList, energySavingControl, energySavingState, isOnboardSatellite, nRTACList, onboardSatelliteId, supportedBMOList, uPFCapabilities, upfInfo |

### Exposure and verticals

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Application Data Analytics Enablement Server (`adaes`) | 28 / 69 | 20 | 5 | Valkey | no class found |
| AIoT Data Management (`adm`) | 16 / 35 | 12 | 5 | memory: calls or sessions in progress only | admInfo, plmnId |
| Ambient IoT Function (`aiotf`) | 27 / 58 | 17 | 5 | Valkey | aIOTgNBInfo |
| AKMA Application Function (`akma-af`) | 21 / 38 | 11 | 3 | **memory only** | - |
| Common API Framework (`capif`) | 29 / 37 | 9 | 2 | Valkey | - |
| 5G Direct Discovery Name Management Function (`ddnmf`) | 29 / 49 | 11 | 7 | Valkey | commModelList |
| Edge Configuration Server (`ecs`) | 29 / 85 | 26 | 5 | Valkey | eCSAddress, eESFuncitonRef, edgeDataNetworkRef, providerIdentifier, sharedECSInfo, softwareImageInfo |
| Edge Enabler Server (`ees`) | 34 / 94 | 27 | 8 | Valkey | eASFunctionRef, eESAddress, eESIdentifier, eESServingLocation, registrationInfo, serviceContinuitySupport, softwareImageInfo |
| Network Exposure Function (`nef`) | 52 / 126 | 39 | 5 | Valkey | AIoTNEFMapping, capabilityList, isCAPIFSup, nefInfo, snssaiList |
| Service Enabler Architecture Layer Server (`seal`) | 36 / 101 | 29 | 5 | Valkey | no class found |
| UAS Application Enabler server (`uae`) | 30 / 109 | 31 | 3 | Valkey | - |
| V2X Application Enabler server (`vae`) | 34 / 110 | 35 | 3 | Valkey | - |

### Analytics and data

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Analytics Data Repository Function (`adrf`) | 24 / 53 | 14 | 5 | own PostgreSQL + Valkey | - |
| Data Collection Coordination Function (`dccf`) | 20 / 39 | 12 | 5 | Valkey | commModelList, dccfInfo, pLMNInfoList |
| Messaging Framework Adaptor Function (`mfaf`) | 22 / 41 | 12 | 5 | Valkey | commModelList, mfafInfo, pLMNInfoList |
| Network Data Analytics Function (`nwdaf`) | 56 / 180 | 41 | 5 | Valkey | administrativeState, commModelList, networkSliceInfoList, nwdafInfo, nwdafLogicalFuncSupported, plmnIdList, roamingAnalytics, roamingData, snssaiList |

### Charging and business

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Prepay Balance Management (`balance-management`) | 9 / 9 | 1 | 2 | own PostgreSQL | - |
| Charging Function (`chf`) | 61 / 106 | 22 | 6 | own PostgreSQL + Valkey | chfInfo, commModelList, pLMNInfoList |
| Product Catalog Management (`product-catalog`) | 8 / 8 | 1 | 2 | own PostgreSQL | - |
| Product ordering and activation (`provisioning`) | 18 / 32 | 3 | 2 | own PostgreSQL | - |
| Roaming and interconnect agreements (`roaming-interconnect`) | 7 / 7 | 1 | 2 | own PostgreSQL | - |
| Party and customer management (`subscriber-management`) | 8 / 8 | 1 | 2 | own PostgreSQL | - |

### Voice and messages

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Data Channel Signalling Function (`dcsf`) | 20 / 37 | 11 | 3 | **memory only** | - |
| Home Subscriber Server (`hss`) | 21 / 133 | 54 | 3 | **memory only** | - |
| Interrogating Call Session Control Function (`icscf`) | 15 / 25 | 12 | 2 | memory: calls or sessions in progress only | - |
| IMS Application Server (`imsas`) | 32 / 49 | 11 | 3 | **memory only** | - |
| IMS Gateway Function (`imsgwf`) | 29 / 37 | 9 | 7 | memory: calls or sessions in progress only | - |
| IP Short Message Gateway (`ipsmgw`) | 26 / 43 | 11 | 3 | **memory only** | - |
| Media Function (`mf`) | 20 / 37 | 10 | 3 | memory: calls or sessions in progress only | - |
| Multimedia Messaging Service Centre (`mmsc`) | 22 / 34 | 9 | 6 | own PostgreSQL | - |
| Proxy Call Session Control Function (`pcscf`) | 33 / 51 | 14 | 3 | **memory only** | - |
| Serving Call Session Control Function (`scscf`) | 30 / 61 | 18 | 3 | **memory only** | - |
| Short Message Service Centre (`smsc`) | 20 / 46 | 12 | 3 | own PostgreSQL | - |
| Short Message Service Function (`smsf`) | 24 / 82 | 17 | 5 | **memory only** | commModelList, smsfInfo |
| SMS Router (`smsrouter`) | 16 / 36 | 10 | 3 | memory: calls or sessions in progress only | - |

### Lawful interception

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| LI Administration Function (`li-admf`) | 22 / 32 | 6 | 2 | own PostgreSQL | - |
| Mediation and Delivery Function 2 (`li-mdf`) | 13 / 22 | 2 | 0 | Valkey | - |
| Mediation and Delivery Function 3 (`li-mdf3`) | 14 / 23 | 2 | 0 | Valkey | - |

### Management

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Model Context Protocol server (`mcp-server`) | 13 / 19 | 8 | 0 | memory: calls or sessions in progress only | - |
| Node configuration service (`node-config`) | 8 / 8 | none: holds the address of that database | 2 | own PostgreSQL | - |
| Network slice management (`nsms`) | 16 / 19 | 2 | 2 | Valkey | - |
| Network slice subnet management (`nssms`) | 17 / 29 | 5 | 2 | Valkey | - |
| Operator console (`oam-gui-bff`) | 19 / 33 | 6 | 0 | own PostgreSQL | - |
| Performance measurements (`oam-pm`) | 17 / 46 | 7 | 0 | memory: calls or sessions in progress only | - |

### Wi-Fi and fixed access

| Function | Settings | Tables | Live | Its data | Standard, no field of that name |
|---|---|---|---|---|---|
| Non-3GPP InterWorking Function (`n3iwf`) | 28 / 33 | 12 | 0 | memory: calls or sessions in progress only | commModelList |
| Non-Seamless WLAN Offload Function (`nswof`) | 18 / 27 | 10 | 5 | **memory only** | - |
| Trusted Non-3GPP Gateway Function (`tngf`) | 29 / 35 | 13 | 0 | memory: calls or sessions in progress only | - |

## How far this check goes

- It reads code and files; no function was restarted for it. "Memory only" means: no client of Valkey, PostgreSQL or the UDSF in its code for its own data.
- The comparison with 3GPP is by name. It does not show that a setting works, only that there is a field.
- The live settings test starts 15 or more real functions and changes settings as the console does; it does not cover all 78.
