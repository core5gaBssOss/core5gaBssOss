# Changelog

Notable changes to this project. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html): while the version
is 0.x, a minor release may break configuration or APIs. How releases are cut:
[`docs/RELEASING.md`](docs/RELEASING.md). Each architectural change has an ADR in
[`docs/DECISIONS.md`](docs/DECISIONS.md); entries here link the ADR rather than repeat it.

## [Unreleased]

### Added

- **New function MB-SMF, for broadcast and multicast services.** Its first part gives applications the identities of their groups (TMGI)
  for a time, through the NEF ([ADR-1094](docs/decisions/ADR-1094-mb-smf-group-identities-for-broadcast-and-multicast-services.md)).
  Its second part makes sessions with an area, a time and a quality that the PCF allows
  ([ADR-1095](docs/decisions/ADR-1095-mb-smf-broadcast-and-multicast-sessions-with-a-quality.md)).
  Its third part starts, changes and ends broadcasts at the base stations through the AMF, and tells the application when
  its programme is on the air
  ([ADR-1096](docs/decisions/ADR-1096-broadcasts-start-change-and-end-at-the-base-stations.md)).
  Its fourth part brings the stream through the UPF to each base station, and the company that sends it pays for the data
  ([ADR-1097](docs/decisions/ADR-1097-the-data-of-broadcasts-goes-to-the-base-stations-and-its.md)).
- **Packages that end together are renewed faster:** the database finds them, and what they include, with indexes
  ([ADR-1100](docs/decisions/ADR-1100-packages-that-end-together-are-renewed-without-reading.md)).
- **New functions MBSF and MBSTF: a company plans its broadcasts once.** It names the times, the area and the quality, and gives
  its files or its stream. The network starts and ends each broadcast by itself, and the company pays for each one
  ([ADR-1098](docs/decisions/ADR-1098-the-mbstf-takes-the-files-and-streams-of-a-provider-in-and.md), [ADR-1099](docs/decisions/ADR-1099-the-mbsf-plans-the-broadcasts-of-content-providers-and.md)).
  Companies outside the network do this through the NEF ([ADR-1101](docs/decisions/ADR-1101-companies-outside-plan-their-broadcasts-through-the-nef.md)).
- **A live app inside a call:** a company puts its application into a running call, for one phone or for both, takes it away again, or
  starts a call with it; a new function, the MF, carries the data ([ADR-1104](docs/decisions/ADR-1104-data-channels-of-calls-end-in-a-media-function-of-its-own.md), [ADR-1105](docs/decisions/ADR-1105-a-company-brings-its-application-into-a-call-or-starts-a.md)).
- **Private SMS routing:** whoever asks the network where a private customer is learns only the address of the SMS router; and a phone that
  is in the IMS, as with calls over Wi-Fi, gets SMS there ([ADR-1106](docs/decisions/ADR-1106-nobody-who-sends-an-sms-learns-where-a-private-customer-is.md)).
- **Messages for machines:** an application sends in one way to phones, other devices, groups, topics and areas, gets their answers, and
  learns what has arrived ([ADR-1107](docs/decisions/ADR-1107-applications-and-machines-send-each-other-messages-by-sms.md)).
- **Business screens for the network's own data:** under **Network data** an operator keeps stolen and tracked devices, and says how each
  kind of SMS is treated: allowed or not, how urgent, how many, how often repeated. With search, files and a history of who changed
  what. Each later function gets its screens in the same way ([ADR-1112](docs/decisions/ADR-1112-each-function-has-business-tables-with-a-screen-of-their-own.md),
  [ADR-1113](docs/decisions/ADR-1113-the-operator-decides-how-each-kind-of-sms-is-treated.md)).
- **The network says where a phone is,** from its cell: for emergency services and for companies, when the operator and the subscriber
  allow it. Five screens: positions of the cells, who may locate phones, who may locate a subscriber, names of phones in applications,
  and each request with its result ([ADR-1114](docs/decisions/ADR-1114-the-network-says-where-a-phone-is-from-its-cell-to-those.md)).
- **Nothing is forgotten after a crash:** registrations, policies, session bindings, slice counts and SMS contexts are still there when
  UDM, PCF, BSF, NSACF, SMSF, NSSF, SCP, GMLC, LMF or UPF (its event subscriptions) start again ([ADR-1111](docs/decisions/ADR-1111-what-a-function-learns-while-it-runs-is-still-there-after-a.md)).
- **The console shows what a subscriber has in the network,** and the settings tables of each function
  ([ADR-1110](docs/decisions/ADR-1110-the-console-shows-the-settings-tables-of-each-function-and.md)).
- **Calls from your app:** a company gives its application to the network, calls a phone with one request, and the phone opens the
  application in the call ([ADR-1108](docs/decisions/ADR-1108-an-application-calls-a-phone-and-brings-itself-into-the.md)).
- **One message to all devices of a town:** a company gives a text, an area and a time to the NEF, and the network broadcasts it and
  tells whether it went out ([ADR-1103](docs/decisions/ADR-1103-a-message-of-a-company-goes-to-a-group-of-devices-by.md)).
- **A company shows its name and logo when it calls:** it gives its card once, through the NEF, and the called phone gets it with
  each call ([ADR-1102](docs/decisions/ADR-1102-the-card-of-a-company-goes-on-the-calls-of-its-numbers.md)).
- **Speed steps come when they should:** a session that uses nothing, such as an idle voice session, no longer slows a customer
  down early. Limits on money count as before ([ADR-1067](docs/decisions/ADR-1067-a-session-that-uses-nothing-does-not-bring-a-speed-limit.md)).
- **A customer agrees to be located, or not:** the operator records it on the new screen "Customer consent"; with
  `location_consent` switched on, no application learns the place of a customer who has not agreed, and a consent that
  is taken back stops the next report ([ADR-1065](docs/decisions/ADR-1065-a-customer-agrees-to-be-located-or-is-not.md)).
- Operator console with the product's logo, colour themes and detailed menus. Every network function has its own page: status,
  settings by topic, products and prices, interfaces, databases, history and restart
  ([ADR-1066](docs/decisions/ADR-1066-the-operator-console-is-a-product-brand-themes-detailed.md)).
- **Every application knows a phone by its own name:** the core tells an allowed application who the phone at an
  address is, with a name that no other application can match
  ([ADR-1063](docs/decisions/ADR-1063-every-application-knows-a-phone-by-its-own-name.md)).
- **Every screen of the console shows the installed version**; it is kept in the database
  ([ADR-1075](docs/decisions/ADR-1075-the-installed-version-is-in-the-database-and-on-every-screen.md)).
- **An order survives a silent product catalogue:** the order programme asks the catalogue for prices instead of reading its
  tables. Without an answer nothing is sold, and no customer loses a renewal
  ([ADR-1082](docs/decisions/ADR-1082-provisioning-asks-the-product-catalogue-what-a-product-is.md)).
- **Money and product go together, whatever breaks off:** an order asks the customer and the balance management, and a price
  that was taken for a product that did not arrive goes back by itself
  ([ADR-1084](docs/decisions/ADR-1084-an-order-reaches-customers-and-balances-through-their-owners.md)).
- **An application server has phones led to it** at its edge site, if the operator allows its provider
  ([ADR-1073](docs/decisions/ADR-1073-an-application-server-has-phones-led-to-it-at-its-edge-site.md)).
- **A group uses the same server although its phones are at two edge sites**, also without a configuration server
  ([ADR-1076](docs/decisions/ADR-1076-edge-sites-tell-each-other-the-common-server-of-a-group.md)).
- **A full edge site sheds load:** a new function, the analytics server `nfs/adaes`, tells how loaded edge sites and their
  applications are. The operator sets a limit, and above it some applications move to the next site
  ([ADR-1078](docs/decisions/ADR-1078-edge-sites-tell-their-load-and-applications-leave-a-site.md)).
- **Charging records are on three servers:** if one breaks, nothing is lost and charging goes on. Each server needs the disk space
  of today's one and about 3 GB of memory
  ([ADR-1085](docs/decisions/ADR-1085-the-records-database-runs-on-three-servers-and-survives-one.md)).
- **Groups for applications:** a new function, `nfs/seal`, keeps groups and profiles for applications such as dispatch or
  transport, and makes a 5G LAN of a group. The NEF now makes 5G LAN groups in the subscriber data; it only stored them before
  ([ADR-1088](docs/decisions/ADR-1088-groups-and-profiles-of-vertical-applications-the-seal-server.md)).
- **Applications hear of their groups:** they are told of new, changed and ended groups and of changed profiles, also after a pause
  ([ADR-1089](docs/decisions/ADR-1089-seal-events-applications-hear-of-groups-and-profiles-and.md)).
- **Applications know where their users are:** reports of places, areas with names, who is near, and where a user was, only with
  the customer's consent ([ADR-1090](docs/decisions/ADR-1090-seal-places-applications-hear-where-their-users-are-who-is.md)).
- **Quality and night data for a whole group:** an application orders both once, and who joins or leaves the group is followed
  ([ADR-1091](docs/decisions/ADR-1091-seal-network-resources-quality-and-night-data-for-a-whole.md)).
- **No restart for a new Wi-Fi partner or access point, S-CSCF, ProSe application, rule for IMS calls or message limit** ([ADR-1093](docs/decisions/ADR-1093-partners-and-limits-of-four-functions-at-the-edge-follow.md)).
- Fixed: a notification of the NWDAF (`Nnwdaf_EventsSubscription`) is now the array that TS 29.520 has. The NEF, the MFAF and the ADRF
  take both forms, so update them before the NWDAF.
- **An application watches the data rates and volumes of its users** and hears when one goes over or under a limit (ADR-1091).
- **Applications bring their own users and keys:** the keys are stored encrypted, and only servers of the same service get them
  ([ADR-1092](docs/decisions/ADR-1092-seal-identities-and-keys-applications-bring-their-users-and.md)).
- **A permission that is taken away ends at once:** the limits of slices and the lists of which providers may do what are taken
  by the running functions ([ADR-1087](docs/decisions/ADR-1087-limits-of-slices-and-lists-of-who-may-do-what-follow-the.md)).
- **How long will this file take?** The analytics function tells how long a given volume takes to or from which phones
  ([ADR-1086](docs/decisions/ADR-1086-nwdaf-e2e-data-vol-trans-time-how-long-a-volume-takes-to-or.md)).
- An application server can subscribe to the data rates of its phones, the load of its slice over the
  day, and the calls and failures of a service API
  ([ADR-1079](docs/decisions/ADR-1079-application-servers-hear-of-their-data-rates-their-slice.md)).
- A server that the operator has named can hear which phones travel together, without their places
  ([ADR-1080](docs/decisions/ADR-1080-an-allowed-server-hears-which-phones-travel-together.md)).
- Every architecture picture shows its version in the centre of the bottom, and is drawn anew for v0.6.0
  ([ADR-1081](docs/decisions/ADR-1081-every-picture-shows-its-version-in-the-centre-of-the-bottom.md)).
- **The next server of an application hears until when the phone is expected, and a server in the cloud which edge server it had**
  ([ADR-1077](docs/decisions/ADR-1077-the-next-server-of-an-application-hears-the-details-of-its.md)).
- **An application server hears which phones have an application for it**, if the operator allows its provider; each
  message can have a price ([ADR-1074](docs/decisions/ADR-1074-an-application-server-hears-which-phones-have-an.md)).
- **An application server orders the quality of a connection** at its edge site; each order can have a price
  ([ADR-1062](docs/decisions/ADR-1062-an-application-server-orders-the-quality-of-a-phone-s.md)).
- **An application server learns where a phone is**, if the operator allows its provider; each answer can have a price
  ([ADR-1061](docs/decisions/ADR-1061-an-application-server-may-ask-where-a-phone-is-when-the.md)).
- **An application moves to another edge site while it is used**: the server is told to hand over, the phone gets
  the new address and hears when it is done. Moves can have a price
  ([ADR-1059](docs/decisions/ADR-1059-an-application-moves-to-another-edge-site-while-it-is-used.md)).
- **An edge site gets what it needs to know of a phone from the site where it was**
  ([ADR-1058](docs/decisions/ADR-1058-what-an-edge-site-knows-of-a-phone-goes-with-it-to-the-next.md)).
- **All phones of a group play on one edge server**: a phone tells the edge server which application
  server it chose and gets the one of its group
  ([ADR-1057](docs/decisions/ADR-1057-a-phone-tells-the-edge-server-which-application-server-it.md)).
- **A phone hears of changes of the edge servers it can use**: when one comes, goes or changes, and
  when the phone moves into or out of a server's area
  ([ADR-1056](docs/decisions/ADR-1056-a-phone-hears-of-changes-of-the-edge-servers-it-can-use.md)).
- **Functions reach each other by name:** each registers its name at the NRF, so the certificates fit in Kubernetes too. Operators set
- **The settings of all functions are in PostgreSQL tables**, with a history on the console of who changed what;
- **A restart of a function** no longer lets a read of another one fail: the read is asked again on a new connection
- **Functions found through the NRF are reached in Compose:** the certificates have the addresses of the containers;
  before, for example the CBCF got no answers to emergency warnings ([ADR-1040](docs/decisions/ADR-1040-a-lab-opens-its-ports-to-its-own-machine-only-and-has.md)).
- **The AMF, the MFAF and the UDSF are called back by their names:** with an IP address the certificate check refused
- **Settings without a restart** ([ADR-1029](docs/decisions/ADR-1029-settings-take-effect-while-a-node-runs.md)): a running node takes a changed setting within ten seconds. First: the request limit, the alternative instances and the SCP address of every node, the policy tables of the PCF, the list of stolen phones of the EIR, and what the SEPP lets each partner network do. The console names what still needs a restart. Also the traffic and analytics rules of the PCF and the default products of the CHF ([ADR-1035](docs/decisions/ADR-1035-rules-of-the-pcf-and-default-products-follow-the-settings.md)), and the P-CSCF addresses, congestion limits and quota threshold of the SMF ([ADR-1036](docs/decisions/ADR-1036-p-cscf-addresses-and-limits-of-the-smf-follow-the-settings.md)), with its DNS servers and edge sites ([ADR-1037](docs/decisions/ADR-1037-dns-servers-and-edge-sites-of-the-smf-follow-the-settings.md)). And the slices of the NSSF and the AMF ([ADR-1038](docs/decisions/ADR-1038-slices-of-the-nssf-and-the-amf-follow-the-settings.md)).
- **Installation in Kubernetes with one command** ([ADR-1030](docs/decisions/ADR-1030-one-command-installs-the-core-in-kubernetes-with-its.md), [guide](docs/operations/kubernetes-installation.md)): the settings store, PostgreSQL and Valkey with takeover, and 14 nodes. First step, run in a cluster of one machine.
- **Edge near you:** a new function, the Edge Configuration Server `nfs/ecs`, tells a phone which edge site serves its place and has its application, and tells it again when it moves or a site changes ([ADR-1032](docs/decisions/ADR-1032-the-edge-configuration-server-and-the-rest-of-the-ees.md), step 1 of 5). The EES registers itself there (`ecs.enabled`).
  ([ADR-1039](docs/decisions/ADR-1039-a-read-is-asked-again-when-the-peer-ended-the-connection.md)).
  what others had to tell them, for example the end of a session ([ADR-1040](docs/decisions/ADR-1040-a-lab-opens-its-ports-to-its-own-machine-only-and-has.md)).
- **A first start waits for its databases:** the migrations no longer begin while PostgreSQL is still making them ([ADR-1040](docs/decisions/ADR-1040-a-lab-opens-its-ports-to-its-own-machine-only-and-has.md)).
- **Fix:** from the moment a purse ends, its members pay with their own balance; before, they were refused until the purse was cleaned up ([ADR-1002](docs/decisions/ADR-1002-a-purse-pays-for-a-purpose-and-gives-back-the-rest.md)).
- **A manual of the operator console:** from the first start to networks, products and customers, with a reference of all settings ([docs/console-manual](docs/console-manual/README.md)).
- **Products on the operator's screens:** one form for a whole product with every rule of its prices, 146 ready products and 12 ready purses to start from, screens for purses and for what prices depend on ([ADR-1043](docs/decisions/ADR-1043-products-purses-and-what-prices-depend-on-are-set-on-the.md)).
- **A new operator console:** the product's logo, colour themes and detailed menus; every network function has its own page with status, settings by topic, products and prices, interfaces, databases, versions and restart ([ADR-1066](docs/decisions/ADR-1066-the-operator-console-is-a-product-brand-themes-detailed.md)).
- **Databases on the operator's screens:** tables, columns, sizes, sessions and server settings of each function's databases, never a row of data; an explanation for every setting; the console in the colours of the logo ([ADR-1068](docs/decisions/ADR-1068-the-console-shows-a-database-as-its-administrator-sees-it.md)).
- **Postpaid members of a purse or a shared balance** draw from it now, and their bill leaves it out. Before, the cost went on their bill and the purse stopped nobody ([ADR-1071](docs/decisions/ADR-1071-a-shared-balance-also-pays-for-a-postpaid-member-and-the.md)).
- **Packages that end at the same moment** are renewed together. Before, they were renewed one after the other, and with thousands of them some customers had no package for up to 20 minutes ([ADR-1072](docs/decisions/ADR-1072-packages-that-end-at-the-same-moment-are-renewed-together.md)).
- **Load of the databases and of the event bus:** charts, the statements that cost the most, and improvements for PostgreSQL, Doris and Kafka; block diagrams of the system and of each function; the full name and the specification of every function ([ADR-1069](docs/decisions/ADR-1069-the-console-shows-the-load-of-databases-and-of-the-event.md)).
- **Every parameter in a price:** any member of an N40, Gy/Ro or CAP message can decide a price, with tests such as "at least", "starts with" or "is missing" ([ADR-1042](docs/decisions/ADR-1042-every-parameter-of-a-protocol-can-be-used-in-a-price.md)).
- **Products on the operator's screens:** one form for a whole product with every rule of its prices, 146 ready products and 12 ready purses to start from, screens for purses and for what prices depend on ([ADR-1043](docs/decisions/ADR-1043-products-purses-and-what-prices-depend-on-are-set-on-the.md)).
- **Every network function can feed a price:** a setting names an operation and a parameter, and a price can ask for it; no program changes ([ADR-1044](docs/decisions/ADR-1044-any-parameter-of-any-network-function-can-decide-a-price-by.md)).
- **Edge abroad and team play:** edge configuration servers of two operators answer each other by an agreement, and a group of phones gets one common server ([ADR-1045](docs/decisions/ADR-1045-the-edge-configuration-server-works-with-partners-and-keeps.md), step 2 of 5).
- **Prices by what the radio says:** why a phone connects, its cell or why a connection ends; any parameter of the readable NGAP messages ([ADR-1046](docs/decisions/ADR-1046-a-price-can-ask-for-any-parameter-of-an-ngap-message.md)).
- **Prices by how a phone calls:** its cell, the kind of call, the codec or any other parameter of its SIP messages ([ADR-1047](docs/decisions/ADR-1047-a-price-can-ask-for-any-parameter-of-a-sip-message-of-a.md)).
- **Prices by what the user plane measures:** packets, quality, or any other parameter between the SMF and the UPF ([ADR-1048](docs/decisions/ADR-1048-a-price-can-ask-for-any-parameter-of-a-pfcp-message.md)).
- **Prices by what the phone itself asks for:** its slice, kind of session, or any other parameter of its NAS messages ([ADR-1050](docs/decisions/ADR-1050-a-price-can-ask-for-any-parameter-of-a-nas-message.md)).
- **Choose instead of type:** the console offers the operations, messages and parameters that a price can use ([ADR-1051](docs/decisions/ADR-1051-the-console-offers-what-a-price-rule-can-name.md)).
- **The phone's edge client registers** at the edge server and learns which of its applications are served ([ADR-1052](docs/decisions/ADR-1052-a-phone-s-edge-client-registers-at-the-ees.md)).
  etcd brings them to the running functions ([ADR-1053](docs/decisions/ADR-1053-the-settings-of-every-function-are-kept-in-postgresql-tables.md)).
  on the console which functions, networks and slices may use a function, without a restart ([ADR-1055](docs/decisions/ADR-1055-functions-are-reached-by-their-names-and-operators-set.md)).
- **CAPIF, the whole framework for applications of partners:** the CAPIF core function serves all APIs of TS 29.222
  ([ADR-0993](docs/decisions/ADR-0993-the-capif-core-function-serves-all-apis-of-ts-29-222.md)); the NEF,
  the drone, vehicle and edge servers publish their APIs there, check each call and charge it
  ([ADR-0994](docs/decisions/ADR-0994-the-nef-the-uae-server-the-vae-server-and-the-ees-are-api.md));
  two operators can share APIs, and a person can allow an application to use an API about them and take it back
  ([ADR-0995](docs/decisions/ADR-0995-capif-core-functions-share-service-apis-and-a-resource.md)).
- **Drones, the whole application server:** the UAE server serves all 8 APIs of TS 29.257 and sends messages to the
  drones: control modes, change of the drone system, collision warnings, flight path monitoring and no-transmit
  zones. A new product, drone traffic management, has a price for each request
  ([ADR-0996](docs/decisions/ADR-0996-the-uae-server-sends-messages-to-drones-and-serves-all-its.md)).
- **Vehicles, the application server:** the VAE server serves 10 of the 12 APIs of TS 29.486 and sends messages to the
  vehicles: messages to one or a group, sessions for remote driving, settings for vehicle to vehicle radio, and quality
  of service with a warning when the network cannot keep it. A QoS reference of an application now has an effect at
  the PCF (`qos_reference_policies`). A new product, connected vehicle services, has a price for each request
  ([ADR-0997](docs/decisions/ADR-0997-the-vae-server-sends-messages-to-vehicles-and-serves-ten-of.md)).
- **Vehicles in the core:** an idle phone is paged for its V2X policy, or gets it when it connects again; a vehicle stays
  authorized for direct communication when it moves to another AMF. A changed vehicle policy reaches the phone at once:
  the UDR now tells the PCF, and the PCF sends to the AMF that serves the phone
  ([ADR-0998](docs/decisions/ADR-0998-a-vehicle-keeps-its-v2x-authorization-at-a-new-amf-and-is.md)).
- **Ambient IoT:** running inventories and commands go on after a restart of the AIOTF
  ([ADR-0999](docs/decisions/ADR-0999-ambient-iot-operations-go-on-after-a-restart-of-the-aiotf.md)).
- **A person earns when an application asks about them:** a price can give a part of itself to the person whom a request is about (`personSharePercent`, ADR-1001).
- **Prices that depend on what happens in the network:** a price can be charged only while or only if something is true, can depend on the load of a slice or the size of a group, can make short calls free, and can refuse (ADR-1003). With shares and purses
  this gives 53 products that are not common, in `docs/PRODUCT_IDEAS.md`. The VAE and UAE servers, the NWDAF and the TSCTSF tell the CHF some of these facts, the test the others (ADR-1004). The SMF now sends the GPSI to the CHF.
- **Packages with several services:** a product can include amounts, such as 20 GB, 500 minutes and 100 SMS, for one price. They run out, can be shared with a limit for each member, and start again when the product is renewed
  ([ADR-1006](docs/decisions/ADR-1006-a-product-includes-amounts-that-run-out.md)). With it come 55 packages for people, drones, vehicles, IoT, medicine, industry and companies: [`docs/PRODUCT_PACKAGES.md`](docs/PRODUCT_PACKAGES.md).
- **Operator console:** a purchase can have members, a limit for each and a renewal, and a table shows what is left of the included amounts. CI now builds the web app and opens its screens; it did not compile since
  the company limits were added (no released version has this fault).
- **Balance:** the answer to a request is written once instead of twice, so the database has far less to clean up under load ([ADR-1007](docs/decisions/ADR-1007-the-balance-writes-the-answer-to-a-request-once.md)).
- **Two more products work without the test's help:** "No-wait promise" (the SMF tells that a phone has to wait) and "Green data" (the NWDAF tells the estimated energy for a GB) ([ADR-1008](docs/decisions/ADR-1008-the-smf-and-the-nwdaf-tell-two-more-facts-to-the-chf.md)).
- **Encrypted identity of phones:** the AMF takes a SUCI of profile A or B and only the UDM opens it, with the network's own keys ([ADR-1017](docs/decisions/ADR-1017-phones-encrypt-their-identity-and-only-the-udm-opens-it.md)).
- **Encrypted SIM keys:** K and OPc are encrypted in the UDR's database, also those of the customers of an earlier release ([ADR-1018](docs/decisions/ADR-1018-the-keys-of-the-sims-are-encrypted-in-the-udr-s-database.md)). Before an upgrade, run `scripts/gen-lab-pki.sh udr udm` or make the key files.
- **Encrypted user data on the radio:** the SMF tells the base station what to protect ([ADR-1019](docs/decisions/ADR-1019-the-smf-tells-the-base-station-to-encrypt-the-user-data.md)).
- **Login that counts:** the NEF charges a partner for each AKMA login that succeeds, and nothing for a failed try; tested with the real NEF and CHF (`NefCharging.APartnerPaysForALoginAndNotForAFailedTry`).
- **Drones:** only the drone control system (USS) that authenticated a drone can take its authorization back ([ADR-1028](docs/decisions/ADR-1028-only-the-uss-that-authenticated-a-drone-can-take-its.md)). Before, any holder of a certificate of the operator could. v0.4.0 has the relay of the NEF with this fault too.
- **Certificates as 3GPP describes them:** they name the home domain, the type of the function and a revocation address ([ADR-1027](docs/decisions/ADR-1027-the-certificates-have-the-sba-profile-of-ts-33-310.md)). Limit: the ID of the running copy is not in them.
- **Partner networks see no internal address:** the SEPP hides the addresses of our network functions, limits the requests of each partner, and opens only the listed services ([ADR-1026](docs/decisions/ADR-1026-the-sepp-hides-the-topology-and-limits-what-a-partner-may-do.md)).
- **Passwords and keys in a vault:** the lab keeps them in OpenBao on three servers, and each network function gets only its own, in memory ([ADR-1025](docs/decisions/ADR-1025-the-passwords-and-keys-of-the-nodes-are-in-openbao.md)). Limit: the Helm charts still use Kubernetes Secrets.
- **Databases that survive a failure:** each network function reaches only its own data, with its certificate instead of a password. A second PostgreSQL and a second Valkey server take over when the first one fails ([ADR-1023](docs/decisions/ADR-1023-each-network-function-has-a-database-space-of-its-own-that.md)). Limit: Doris, with the charging records, still runs once.
- **All nodes in the operator console:** one dashboard shows what runs and whether its databases answer. The settings of 65 components can be changed, with a second person, and so can each node's databases. The settings are in three places at once (etcd), so one can fail ([ADR-1022](docs/decisions/ADR-1022-every-node-is-set-and-watched-from-the-operator-console.md)). Limit: a change takes effect with a restart.
- **Containers without root:** 62 of 63 images run as an ordinary user, and CI scans their packages ([ADR-1021](docs/decisions/ADR-1021-the-containers-run-without-root-and-their-packages-are.md)). Limit: the UPF still needs root.
- **Load runs without a person:** a queue runs, checks, saves, cleans and starts the next run ([ADR-1020](docs/decisions/ADR-1020-load-runs-follow-each-other-without-a-person.md)).
- **Security diagram:** one picture of what protects the network, what is built in part and what is missing ([security page](docs/readme/security.md)).
- **It can wait:** an application asks the NEF for a time window, knows its price class before, and applies it to one customer ([ADR-1016](docs/decisions/ADR-1016-the-nef-asks-the-pcf-for-time-windows-and-applies-them-to.md)).
- **Patient machines:** the PCF offers and books time windows for data that can wait, and tells the CHF while one is open ([ADR-1015](docs/decisions/ADR-1015-the-pcf-offers-time-windows-for-data-that-can-wait-and.md)).
- **Message on time, Hands on the wheel:** an SMS that comes late is free for its receiver ([ADR-1013](docs/decisions/ADR-1013-the-smsf-tells-whether-an-sms-came-late-before-its-charge.md)), and remote driving is paid while its session stands ([ADR-1014](docs/decisions/ADR-1014-the-vae-tells-whether-a-person-steers-a-vehicle-from-afar.md)).
- **Pay while it moves, Silent guard:** the NWDAF tells whether a rental car moves or a tracker left its area, never where it is ([ADR-1012](docs/decisions/ADR-1012-the-nwdaf-tells-whether-a-listed-thing-moves-or-left-its.md)).
- **Strange use stops:** the customer is asked by SMS, and without an answer the use goes on ([ADR-1011](docs/decisions/ADR-1011-use-that-looks-strange-stops-the-customer-is-asked-and.md)).
- **Found or free:** the NEF can charge only the results of an API, so a search for a tag costs only when the tag answers ([ADR-1010](docs/decisions/ADR-1010-a-search-for-a-tag-costs-only-when-the-tag-answers.md)).
- **Two drone products:** "Pay on arrival" and "No flight, no fee" get their signal from the UAE server ([ADR-1009](docs/decisions/ADR-1009-the-uae-server-tells-whether-a-drone-arrived-or-may-not-fly.md)).
- **Proof of place:** the NEF can sign its location reports, so that others can check them later (ADR-1005).
- **Purses:** a shared balance with a purpose, an end and limits, which gives back the rest, or pays the seller when both sides have confirmed (ADR-1002). A session now stays with the balance that holds its money when its customer joins or leaves a shared one.
- **Shared balances under a rush:** when many people used one nearly empty balance at the same moment, some uses were not paid. The balance now settles a use in one step
  ([ADR-1000](docs/decisions/ADR-1000-a-settlement-debits-in-one-step-and-patterns-of-use-find.md)). With it come 106 new product cases (250 in all) and nine patterns of use as tests.
- **NRF memory:** the NRF kept the result of every discovery for ever and grew by about 2 MB an hour in the 8 million run.
  A result is now kept for its validity period, and at most 10,000 of them.
- **Charging PostgreSQL for append-heavy tables** ([ADR-0817](docs/decisions/ADR-0817-balance-audit-record-partitioned-by-day-and-charging.md)):
  `balance_mgmt.audit_record` is partitioned by day under pg_partman, like the other balance event
  tables, and `postgres-chf` vacuums in smaller, more frequent passes with 1 GB `shared_buffers`
  and 4 GB `max_wal_size`. New deployments only; an existing database keeps its table until an
  operator migrates it. The values are candidates until the A/B load run reports.
- **Charging database** ([ADR-0991](docs/decisions/ADR-0991-the-charging-database-writes-its-checkpoints-by-time.md)):
  checkpoints come by time and no longer after each GB written, which slowed the CHF in a long run.
- **Training on usage**
  ([ADR-0990](docs/decisions/ADR-0990-the-usage-model-learns-only-from-subscribers-with-enough.md)):
  the NWDAF learns only from subscribers with enough history. Many customers with one session no longer take their places.
- **Signalling storms:** the NWDAF tells which AMF gets too many requests and which phones send them (`SIGNALLING_STORM`). The limits are on its operator screen ([ADR-0946](docs/decisions/ADR-0946-nwdaf-signalling-storm-which-amf-gets-too-many-requests-and.md)).
- **Signalling per phone:** the AMF counts the registrations, service requests and NAS messages of each phone, and those it refused, and reports them at the period a subscriber asks for ([ADR-0945](docs/decisions/ADR-0945-amf-counts-the-requests-of-each-phone-and-reports-them.md)).
- **Movement in an area:** the NWDAF tells how many phones were in an area and which share of them moved (`MOVEMENT_BEHAVIOUR`), without speed and direction, which nothing here measures ([ADR-0944](docs/decisions/ADR-0944-nwdaf-movement-behaviour-how-many-phones-are-in-an-area-and.md)).
- **Load per slice instance:** the NWDAF tells the load of a slice and its instance with the numbers of phones and sessions (`NSI_LOAD_LEVEL`). The slices and their maximums are on its operator screen ([ADR-0943](docs/decisions/ADR-0943-nwdaf-nsi-load-level-the-load-of-a-slice-and-its-instance.md)).
- **Expected traffic:** the NWDAF tells how much of a phone's traffic is in the flows that the policy expects in a session (`PDU_SESSION_TRAFFIC`). The UPF's usage reports now have the volume per flow, and calls are in the volume of the session, where they were missing ([ADR-0942](docs/decisions/ADR-0942-nwdaf-pdu-session-traffic-from-volumes-per-flow-and-calls.md)).
- **Where data is used:** the NWDAF tells at which cells and on which slices phones use their data (`DISPERSION`, data volume) ([ADR-0941](docs/decisions/ADR-0941-nwdaf-dispersion-at-which-cells-and-on-which-slices-phones.md)).
- **Congestion experience:** the NWDAF tells which phones had to wait much, some or little for their sessions (`SM_CONGESTION`) ([ADR-0940](docs/decisions/ADR-0940-nwdaf-sm-congestion-how-long-congestion-control-kept-each.md)).
- **Congestion:** the operator can limit the new sessions per minute of a data network or a slice. A refused phone is told how long to wait, each a different time ([ADR-0939](docs/decisions/ADR-0939-the-smf-refuses-sessions-under-congestion-and-says-how-long.md)).
- **Performance of a data network:** the NWDAF tells the traffic rate per DNN and slice (`DN_PERFORMANCE`) from the UPF's counters. Packet delay and loss are refused, because nothing measures them yet ([ADR-0938](docs/decisions/ADR-0938-nwdaf-dn-performance-the-traffic-rate-per-dnn-and-slice.md)).
- **Analytics for applications outside the core:** the NEF offers `AnalyticsExposure` (TS 29.522): ask once or subscribe, by phone number or external group. Subscriber IDs never leave the core; cells, areas, DNN and slice are hidden unless the operator shows them ([ADR-0937](docs/decisions/ADR-0937-an-application-asks-the-nef-for-the-nwdaf-s-analytics.md)).
- The interval at which CDRs go into Doris (`cdr_flush_interval_ms`) now holds also while sessions end all the time. Before, the search for missing CDRs sent them on in many small loads, and the disk had more to write ([ADR-0965](docs/decisions/ADR-0965-the-search-for-missing-cdrs-no-longer-cuts-the-loads-into.md)).
- **Several minutes of a call granted at once** ([ADR-0989](docs/decisions/ADR-0989-the-chf-can-grant-several-minutes-of-a-call-at-once.md)):
  a price for a time can say how many units the CHF grants together (`unitsPerGrant`). When the balance is too small for
  them, one is tried before the call is refused.
- **An offering names its network profile**
  ([ADR-0988](docs/decisions/ADR-0988-an-offering-names-its-network-profile-in-the-catalogue.md)):
  `serviceCandidate.id` in the catalogue chooses the entry of `network_profiles`, so a new product with speed steps needs
  no new setting and no restart.
- **Limits in a company**
  ([ADR-0987](docs/decisions/ADR-0987-a-company-s-shared-balance-has-a-limit-for-each-department.md)):
  each department and each employee can have a limit on the
  company's shared balance, for a day, a month or for good. A request over the limit of any level is refused as a whole
  and holds nothing. Set on the operator screen "Company limits".
- **A day pass with one price**
  ([ADR-0986](docs/decisions/ADR-0986-a-product-for-a-time-is-bought-once-and-ends-by-itself.md)):
  the order `buy` adds a product for a time to a customer and takes its price once, from the balance
  or on the bill. It ends by itself, and the next session has the customer's own price. New setting:
  `product_end_check_seconds` in the provisioning.
- An analysis of sensing with the 5G radio (ISAC, TS 22.137): Release 19 has requirements but no
  architecture or API, so nothing is built yet: [`docs/ISAC_ANALYSIS.md`](docs/ISAC_ANALYSIS.md)
  ([ADR-0984](docs/decisions/ADR-0984-sensing-isac-waits-for-a-3gpp-architecture.md)).
- The AMF recognises RedCap and eRedCap devices, such as watches and sensors, and tells the SMF, the
  SMSF, the UDM, the PCF and the CHF, so they can have their own price and policy
  ([ADR-0983](docs/decisions/ADR-0983-the-amf-tells-everyone-that-a-phone-is-a-redcap-device.md)).
- The NEF can charge each northbound API on its own rating group: `rating_groups` in
  `exposure_charging`
  ([ADR-0981](docs/decisions/ADR-0981-ambient-iot-the-aiotf-takes-inventories-and-sends-commands.md)).
- The AIOTF (`nfs/aiotf`, TS 29.569) finds Ambient IoT devices, checks that they are genuine, and
  reads, writes or disables them. Applications outside ask the NEF, which answered 501 before
  ([ADR-0981](docs/decisions/ADR-0981-ambient-iot-the-aiotf-takes-inventories-and-sends-commands.md)).
- The AMF carries the NGAP messages of Ambient IoT between the AIOTF and the gNBs
  ([ADR-0980](docs/decisions/ADR-0980-ambient-iot-the-amf-carries-ngap-between-the-aiotf-and-the.md)).
- The ADM (`nfs/adm`, TS 29.369) has the profiles and the keys of Ambient IoT devices
  ([ADR-0979](docs/decisions/ADR-0979-ambient-iot-the-adm-keeps-the-keys-of-the-devices.md)).
- The VAE server (`nfs/vae`, TS 29.486) tells V2X services which other vehicles are near one of
  theirs, and whether a V2X service is offered in an area
  ([ADR-0978](docs/decisions/ADR-0978-the-vae-server-tells-v2x-services-which-vehicles-are-near.md))
- The NRF finds a PCF by the V2X, A2X and ProSe support in its profile; our PCF registers V2X and
  A2X
  ([ADR-0977](docs/decisions/ADR-0977-a-pcf-is-found-by-the-v2x-a2x-and-prose-support-that-it.md)).
- The AMF authorizes vehicles for V2X over PC5 at the gNB, asks the PCF for their UE policy and
  carries it to the phone
  ([ADR-0976](docs/decisions/ADR-0976-the-amf-authorizes-v2x-over-pc5-at-the-gnb-and-asks-the-pcf.md)).
- The UAE server plans flight routes for drones: round the areas the operator has closed and only
  where the planned radio quality is good enough (`flight_routes` in `uae.json`)
  ([ADR-0975](docs/decisions/ADR-0975-the-uae-server-plans-flight-routes-round-closed-areas-and.md)).
- Drones and their controllers register at the UAE server with the key of their SIM (AKMA, TS
  24.257), each only for itself; off by default (`drone_link` in `uae.json`)
  ([ADR-0973](docs/decisions/ADR-0973-a-drone-registers-at-the-uae-server-with-the-key-of-its-sim.md)).
- A new network function for drones, the UAE server (`nfs/uae`, TS 29.257): a drone operator's
  system hears where its drones are, whether they are connected, and which other drones are near; 2
  of the 8 APIs
  ([ADR-0972](docs/decisions/ADR-0972-the-uae-server-tells-drone-systems-where-their-drones-are.md)).
- A drone is authenticated by its USS over the NEF, at registration (AMF) or when it sets up a
  session (SMF). The USS can ask again or take the authorization back, and decides about C2
  communication with the controller. Off by default: `uas` in `amf.json` and `smf.json`
  ([ADR-0971](docs/decisions/ADR-0971-a-drone-is-authenticated-by-its-uss-at-registration-or-when.md)).

### Changed

- CHF: calls of one IMS node no longer wait for each other, up to 32 sessions of a Diameter
  connection are served at a time (`diameter_lanes_per_connection`)
  ([ADR-0974](docs/decisions/ADR-0974-the-chf-serves-the-sessions-of-one-diameter-connection-side.md)).

### Fixed

- **An application that asks for the place of a phone now gets it.** The request was accepted, but the UDM never asked
  the AMF, so no report came from a real phone. This also concerned the drone server, the vehicle server and "Proof of
  place" ([ADR-1064](docs/decisions/ADR-1064-the-udm-asks-the-amf-where-a-phone-is.md)).
- **Open files:** a CHF with many busy Diameter connections used up its 1,024 open files and refused customers. Every
  program now raises that limit when it starts ([ADR-1060](docs/decisions/ADR-1060-every-program-may-open-as-many-files-as-the-system-allows.md)).
- **CDR retention lost CDRs** (only with `cdr_retention_days` set; the default is 0, off): rows that became old while the
  archive was written were deleted without being archived, and four columns were not in the archive. Affects v0.1.0 to
  v0.4.0 ([ADR-0283](docs/decisions/archive/ADR-0283-cdr-retention-and-archival-p14-archive-first-delete-second.md)).
- **Broken connections:** a customer was refused when one connection between the CHF and the balance system broke. The
  CHF now asks once more, and logs the reason ([ADR-1054](docs/decisions/ADR-1054-a-broken-connection-to-the-balance-system-does-not-refuse-a.md)).
- **Held money:** after a session with thousands of updates its whole reservation could stay held, although the charge
  was right. The balance now gives back exactly what the session holds
  ([ADR-1041](docs/decisions/ADR-1041-a-session-gives-back-all-the-money-it-holds.md)).
- **The console's forms:** the first click on a submit button could miss it, and values entered quickly one after
  another could be lost. The hint of each field is now always shown.
- **The console starts in a new Compose lab:** it could not read its own key, and `make lab-status` did not show that it
  started again and again ([ADR-1040](docs/decisions/ADR-1040-a-lab-opens-its-ports-to-its-own-machine-only-and-has.md)).
- The Compose lab opens its ports on its own machine only (`LAB_BIND` opens them), can have another network (`LAB_SUBNET`), and has logins for the operator console: `make lab-operators`
  ([ADR-1040](docs/decisions/ADR-1040-a-lab-opens-its-ports-to-its-own-machine-only-and-has.md)).
- A database without traffic for more than a week makes its daily partitions again, and Doris no longer reads the whole CDR table for its statistics
  ([ADR-1034](docs/decisions/ADR-1034-the-daily-partitions-are-made-after-a-pause-too.md)).
- The upgrade from v0.4.0, the way back and the second upgrade are run for real, and eleven faults are corrected; five of them would
  have stopped a new Compose lab too: nodes with a hyphen in their name had no settings, the CHF ended at its start, Keycloak could not read
  its key, OpenBao could not read its own, and a restart of OpenBao stopped the lab
  ([ADR-1033](docs/decisions/ADR-1033-an-installation-of-v0-4-0-is-upgraded-and-brought-back-for.md)).
- A Valkey server that starts again waits until the watchers have decided which one is the primary; two at once were possible when it had a new address (ADR-1023).
- The services that a partner network may call (`allowed_services` of the SEPP) can be set in the console (ADR-1026).
- The CHF speaks CAP the way an MSC does: octet strings as in TS 29.078, Continue and ReleaseCall,
  calls from mobiles, and several calls at once on an association. It had worked only with our own
  test client ([ADR-0985](docs/decisions/ADR-0985-the-chf-speaks-cap-the-way-an-msc-does.md)).
- An AMF that asks the SMF to release a session gets it released for every cause
  ([ADR-0971](docs/decisions/ADR-0971-a-drone-is-authenticated-by-its-uss-at-registration-or-when.md)).

## [0.4.0] - 2026-12-29

A minor release on v0.3.3, targeting 3GPP Release 19 (5G-Advanced). Phones register with the IMS
and call each other through the P-CSCF, I-CSCF and S-CSCF with a voice QoS flow per call, and calls
are charged per minute, on Nchf and on Diameter Ro. SMS goes from phone to phone through the new
SMSC and is charged on N46. The UPF holds a session to its speed in both directions, so spending
limits (N28) throttle downloads too, in steps of 100, 10 and 1 Mbps. Each customer can be charged for
the product they bought, and 2G/3G calls reach the bill. All 84 reference points from N0 to N100 have code
at both ends, not yet every procedure of each, and can be configured at each node from the operator screens
([what is missing](docs/REFERENCE_POINTS.md)). The UPF forwards no data beyond the granted amount, a session gets at most
512 MB at once, and phones on Wi-Fi reach the core through our own N3IWF and TNGF. Postpaid bills now
ask for what was used, not for what was reserved.

**Before upgrading:** use this release's configuration files; the CHF and the SMSF need new
settings. Prices per customer are off until `customer_products` is enabled in the CHF's configuration.
Customers onboarded before this version can use SMS once their network data is written again.
SMS charging is on by default: without a reachable CHF, SMS are refused unless
`sms_charging.enabled` is false in the SMSF's configuration. CDRs written by earlier versions keep
the reserved amount.

**Tested before publication, on 29 December 2026.** 100,000 customers and 2,007,731 CDR rows on one laptop: 612,398 calls and SMS, 0 failed; 787,209 charges, 0 wrong;
the octets of the UPF, the CHF and the CDRs are equal. 107 product cases for 21,400 more customers, 5,000 roaming sessions, 301 bills and the speed steps of 100, 10 and
1 Mbps are right too. The README has the results.

**What the test does not show.** The target was 2 million CDRs in place of the 30 million planned before, so faults that need days are not shown. Data comes from 250 simulated phones; calls,
SMS and the product cases are requests to the CHF, without radio. 80 % of the customers of the main run are consumers; half and half begins with v0.5.0. 12.7 % of the calls and SMS started
more than a second late, cause unknown. The model for abnormal use had too little data to be trained: the analytics judged by the average of the day. That slowed a running session of a bundle with 100 MB quotas from 212 to 4.7 Mbit/s; with the 10 GB
bundle, then one single quota, it did not act before the session ended. That is why the CHF now grants at most 512 MB at once (ADR-0970), a change made after the main run. A retest with it charged
the 107 cases for 21,614 new customers with 0 wrong, kept the full speed (186.8 Mbit/s with and without the limit, on a simulated radio that gives about 200) and slowed a session of the 10 GB bundle from
194.2 to 4.7 Mbit/s, 62.6 seconds and 1.53 GB after its burst began. The main run was not repeated.

**A slow disk can cost calls.** After the main run a longer run went on, on the same laptop; this is its state at 01:53 UTC on 30 December. In two short phases in which the disk took 0.5 to 1.6 seconds for one write, the answer of the CHF
to 62 of about 590,000 calls and SMS came later than the 5 seconds the client waits: 31 VoNR and 31 VoLTE calls. The CHF serves the calls of one Diameter connection one after the other, so they queue.
No finished charge was wrong, and the CHF closed the calls that stayed open and gave the held money back. From v0.5.0 the CHF serves several calls of a connection side by side.

**2G and 3G calls work with this project's test client only, not with a real exchange (MSC).** The CHF packs two CAP parameters in another way than an exchange, refuses calls
made from a mobile, never tells the exchange to go on, and holds one call per connection. The test client had the same faults, so the tests did not show it. The amounts charged in the
tests are right. The correction is written and comes with v0.5.0; it has not met a real exchange either.

**Not built:** settlement with roaming partners, delivery of bills, a day pass with one fixed price, a company hierarchy with limits, and shared balances in GB or minutes (they share money).

### Added

- The README is a short front page with an index; its details are 14 pages in `docs/readme/`, word for word ([ADR-0992](docs/decisions/ADR-0992-the-readme-is-a-short-front-page-and-its-details-are-pages.md)).
- The CHF grants at most 512 MB of data at once (`max_volume_grant_megabytes`), so a session comes back for the next part and its speed can be changed while it runs, also on a 10 GB bundle ([ADR-0970](docs/decisions/ADR-0970-a-data-grant-is-at-most-512-mb-so-a-session-comes-back-for.md)).
- The test plan of v0.5.0: cases and CDRs spread equally over 50,000 consumer and 50,000 enterprise customers ([ADR-0969](docs/decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)).
- **Slice prices (S-NSSAI) and enterprise bundles shared by a department**, and the rule for the test of each release: 100,000 customers, half enterprise, 2 million CDRs, every product ([ADR-0968](docs/decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)).
- **Six new products** (4G data, Wi-Fi data, MMS, edge services, nearby discovery, API calls), and every product of the README is charged and checked in every load run ([ADR-0967](docs/decisions/ADR-0967-every-product-of-the-readme-is-charged-and-checked-in-every.md)).
- **Every diagram shows v0.4.0 and has the release in its file name**; the editions of earlier releases are [kept to compare](docs/diagrams/releases/README.md) ([ADR-0966](docs/decisions/ADR-0966-the-name-of-each-diagram-ends-with-the-release-it-shows.md))
- The UPF starts a new flow together with its counter and its gate. Before, a packet in the moment between missed the flow's counter; at a UPF near the phone it was on no bill ([ADR-0964](docs/decisions/ADR-0964-a-new-flow-its-counter-and-its-gate-start-together-at-the.md))
- The SMF sends the opening and the closing of a charging session again until the CHF has answered, also after a restart. Before, a slow or restarting CHF could keep a refused session open with the customer's money reserved, and could miss the last usage of a session ([ADR-0963](docs/decisions/ADR-0963-the-smf-repeats-the-opening-and-the-closing-of-a-charging.md)).
- **No PDU session stays open because a release got lost** ([ADR-0962](docs/decisions/ADR-0962-a-pdu-session-that-the-amf-gives-up-is-released-however.md)): the AMF sends a release that the SMF did not answer again until it does, also after a restart, and the SMF first releases the old session, with its charging, when a phone sets the same one up again. Before, 16 of 500 sessions kept their customers' credit when 250 phones signed off at once
- **A longer `cdr_flush_interval_ms` no longer risks more CDRs** ([ADR-0961](docs/decisions/ADR-0961-the-cdr-journal-is-on-disk-every-second-however-seldom.md)): the CHF forces its CDR journal to the disk every second, also when Doris is written to less often. `cdr_flush_interval_ms` now also holds under traffic: before, the CHF sent one small load after the other, about 3.7 a second, whatever the setting was, and a bill could wait for as long as traffic arrived
- **Phones that leave without a connection are deregistered** ([ADR-0960](docs/decisions/ADR-0960-a-phone-can-sign-off-without-a-connection-and-a-silent.md)): a phone that is switched off while idle, or that falls silent (AMF setting `reachability`, 68 minutes as shipped), no longer keeps its sessions, its reserved credit and its place in the slice. A phone that comes back with its old 5G-GUTI is asked for its identity at once and not left waiting
- PDU sessions give their place in the network slice back when they end or when their set-up fails. Before, a slice filled up with sessions that were long gone, and new ones were refused ([ADR-0959](docs/decisions/ADR-0959-a-pdu-session-gives-its-place-in-the-slice-back-when-it-ends.md)).
- The CHF gives back money that the balance held for a request although the CHF or Valkey went away before the session counted it ([ADR-0958](docs/decisions/ADR-0958-a-reservation-that-no-session-counts-is-given-back.md))
- The CHF no longer leaves the data of every ended charging session in Valkey: it goes away an hour after the end; the CDRs and the ledger stay ([ADR-0957](docs/decisions/ADR-0957-valkey-forgets-an-ended-charging-session-after-an-hour.md))
- A request no longer fails because Valkey was restarted while its connection was idle: connections idle for 10 seconds are opened again before their next use ([ADR-0956](docs/decisions/ADR-0956-a-store-connection-that-was-idle-is-opened-again-before-its.md)).
- Money is no longer held for a call whose client went away: the CHF closes Diameter (Gy, Ro) and CAP sessions that stop reporting, charges what they reported and gives the rest back. New setting: `credit_session_validity_seconds` in the CHF ([ADR-0955](docs/decisions/ADR-0955-a-charging-session-that-nobody-ends-is-closed-and-its-money.md)).
- The ADRF survives a restart of Valkey; before, the process ended. The NWDAF had the same weakness in four of its background threads ([ADR-0954](docs/decisions/ADR-0954-background-work-goes-on-after-a-store-restarted.md)).
- A speed limit that starts while a session is being set up is applied to that session. Before, the session ran at the earlier speed until it ended ([ADR-0953](docs/decisions/ADR-0953-a-policy-update-during-the-set-up-of-a-session-waits-and-is.md)).
- The architecture map in the README shows v0.4.0: 70 built and 34 planned tiles, with the Wi-Fi gateways, IMS, messaging and slice management; the earlier
  edition is kept [to compare](docs/diagrams/releases/README.md)
- The Road to 6G poster shows the v0.4.0 state: the reference points that are built on both sides, the Wi-Fi gateways and the new functions. The earlier edition stays in [`docs/diagrams/releases/`](docs/diagrams/releases/README.md) to compare.
- The UDR writes its two test subscribers and test documents only with `test_data` on. Before, each start gave customers with the numbers 999700000000001 and 999700000000002 the test keys and data. On in the lab, off in the Helm chart; [ADR-0952](docs/decisions/ADR-0952-the-test-subscribers-of-the-udr-are-a-setting.md).
- The UPF sends its reports to the address that the SMF gives for the session, as TS 29.244 says, and not to the one a request came from. With address translation on N4 no report arrived ([ADR-0951](docs/decisions/ADR-0951-the-upf-sends-its-reports-to-the-address-of-the-cp-f-seid.md)).
- A speed limit by spending starts where it should: the part of a grant that is given up for the next one is no longer counted as spent. A phone was slowed down at 0.72 GB in place of 1 GB ([ADR-0950](docs/decisions/ADR-0950-what-is-left-of-a-grant-is-not-counted-as-spent.md)).
- Each service of a session has its own final charging record, with its octets and its amount. Before, a session with several services, such as a phone's IMS session, had one for all, and neither the bill nor a check could say what the money was for. The NWDAF's usage tables add them up ([ADR-0949](docs/decisions/ADR-0949-each-service-of-a-session-has-its-own-final-charging-record.md)).
- **The NWDAF stops in seconds** although a peer or a query of the feature store does not answer; it took up to 60 s. The tests of its usage pipeline run in CI now. [ADR-0948](docs/decisions/ADR-0948-the-nwdaf-stops-in-seconds-although-a-peer-or-a-query-does.md)
- **The speed limit of a session without a subscribed one is a setting** of the PCF, `default_session_ambr`, 1 Gbps each way as before. [ADR-0947](docs/decisions/ADR-0947-the-speed-limit-of-a-session-without-a-subscribed-one-is-a.md)
- **A customer's network slice is ordered as a TMF640 service** ([ADR-0936](docs/decisions/ADR-0936-network-slices-are-ordered-as-a-tmf640-service.md)) and is in the network when the answer comes: `bss/provisioning` orders it from a new slice manager, `nfs/nsms` (TS 28.531), and that one has the core's part made by `nfs/nssms`. Taken out, changed and ended the same way. An order that the network cannot do is refused and not stored. New setting `network_slices`.
- **A slice of the core can be ordered while the network runs** ([ADR-0935](docs/decisions/ADR-0935-slice-subnets-of-the-5g-core-are-ordered-over-a-management.md)): a new manager, `nfs/nssms`, takes a slice profile (TS 28.531), puts the slice in the NSSF, the NSACF and the AMFs, and takes it out again. The AMF tells its base stations. New setting `management` of the three functions. Only the 5G core; radio and transport have no manager.
- The NSSF maps slices for phones of partner networks, applies slice restrictions for them, and respects groups of slices that go together (NSSRG) and radio groups (NSAG). A requested slice is now compared with the subscription; before, only with the network's own slices ([ADR-0934](docs/decisions/ADR-0934-the-nssf-maps-slices-for-visitors-and-knows-restricted.md)).
- A phone that asks for a slice its AMF does not serve goes on at an AMF that does, during its registration: the NSSF names the AMF set, the NRF its AMFs, and the security context goes along. New settings `nssf_slices.ask_at_registration` and `amf_name` ([ADR-0933](docs/decisions/ADR-0933-the-amf-hands-a-phone-to-the-amf-that-serves-its-slice.md)).
- **The AMF tells the NSSF which slices are served in which tracking area** ([ADR-0932](docs/decisions/ADR-0932-the-amf-tells-the-nssf-its-slices-per-tracking-area.md)), from what the base stations announce. New setting `nssf_slices`. The NSSF then refuses a session for a slice that the area does not have.
- **The NSSF answers a registration completely and reads ranges of tracking areas** ([ADR-0931](docs/decisions/ADR-0931-the-nssf-names-the-target-amf-set-and-reads-ranges-of.md)): after an outside review. A 200 names the target AMF set or the candidate AMFs, `taiRangeList` counts, and ten more faults of its two APIs are fixed. New setting `amf_sets` per slice.
- N26: a phone goes from 5G to a 4G core and back in idle mode without a new sign-in; the AMF and the MME hand over its identity and its keys. PDU sessions do not move, and a call does not go on. Off as shipped; the MMEs are in the AMF's setting `n26` ([ADR-0930](docs/decisions/ADR-0930-the-amf-speaks-n26-a-phone-goes-between-5g-and-4g-in-idle.md)).
- 5G VN groups: the phones of a group reach each other as in a private network, at one UPF or over N19 between UPFs, and a closed group reaches nobody else. Each phone's packets are charged as before. IPv4 unicast; the groups are the SMF's setting `vn_groups` ([ADR-0929](docs/decisions/ADR-0929-5g-vn-groups-with-n19-between-the-upfs-of-a-group.md)).
- A new 5G DDNMF, `nfs/ddnmf`: phones announce themselves to phones near them, find others, and have what they heard checked; announcing, listening and a match are charged at the CHF (N48). A phone signs in with the key of its SIM. Open discovery (model A) in the own network; off as shipped is the charging, setting `prose_charging` ([ADR-0928](docs/decisions/ADR-0928-a-5g-ddnmf-lets-phones-find-each-other-nearby-and-charges.md)).
- A new Edge Enabler Server, `nfs/ees`: application servers register near the phones, phones ask which one they can use, and the server's provider pays at the CHF (N49). A provider without credit can't register a server, and phones aren't sent to its servers. Two of the 19 APIs of an EES; off as shipped is the charging, setting `edge_charging` ([ADR-0927](docs/decisions/ADR-0927-the-ees-registers-edge-application-servers-and-is-charged.md)).
- A new MMS centre, `nfs/mmsc`: phones send and fetch multimedia messages, and both are charged at the CHF (N100). A message can be fetched only once it is paid for, and nobody pays twice when an answer is lost. Phones are not told yet that a message waits. On the bill, API calls are now called "API calls" instead of "Data usage" ([ADR-0926](docs/decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md)).
- A new Data Channel Signalling Function, `nfs/dcsf`, decides which data channels a call may have, by what the HSS keeps for the user (N72). Without its consent the call goes on without data channels ([ADR-0925](docs/decisions/ADR-0925-the-dcsf-decides-which-data-channels-a-call-may-have-from.md)).
- Traffic to a server near the phone leaves at the UPF of the I-SMF (N88a). The SMF of the data network still decides, gives the quota and charges it ([ADR-0924](docs/decisions/ADR-0924-local-offloading-by-an-i-smf-n88a.md)).
- A session goes to the I-SMF of the area where an idle phone comes back (N38). The address, the policy and the charging stay the same ([ADR-0923](docs/decisions/ADR-0923-the-i-smf-changes-when-an-idle-phone-comes-back-in-another.md)).
- Sessions through two SMFs (N16, N16a): a visitor's data can leave in the home network, and a phone outside the area of its data network's SMF is served through an SMF and UPF near it ([ADR-0922](docs/decisions/ADR-0922-a-session-can-go-through-two-smfs-at-home-and-near-the.md)).
- An application can give its phones the network time over the radio, in an area and for a period: the TSCTSF serves `Ntsctsf_ASTI` with the AMFs, the BSF, the PCF and the UDM, and the gNB gets the setting (N89). The NEF's `ASTI` API now does what it accepts. The BSF also knows the PCF of a UE, and the AMF reports who enters and leaves an area ([ADR-0921](docs/decisions/ADR-0921-applications-can-give-phones-the-network-time-over-the.md)).
- An application function can be told when a data channel opens or closes in a call, for named users or for any user: a new IMS application server, `nfs/imsas`, with the HSS and the NEF (N71, N91, N92). The S-CSCF now tells application servers who registers and who leaves ([ADR-0920](docs/decisions/ADR-0920-the-network-sees-the-data-channels-of-a-call-an-ims.md)).
- Visitors are charged by their home network (N47), [ADR-0919](docs/decisions/ADR-0919-visitors-are-charged-by-their-home-network-n47.md): a visiting phone gets its quota from its own operator's CHF, and ours keeps a record for the settlement between the operators. How to set it up: [Roaming partners](docs/operations/roaming.md). Also fixed: when a new service of a session took over the usage counter of an ended one, its first usage reports were not charged by an update.
- The PCFs of two networks work together (N24), [ADR-0918](docs/decisions/ADR-0918-the-pcfs-of-two-networks-work-together-n24.md): a visiting phone gets the UE policies of its home network, for example for V2X, and our subscribers abroad get ours. How to set it up: [Roaming partners](docs/operations/roaming.md). Also fixed: the PCF took a trigger that an AMF reported for one that it had asked for.
- The radio priority of a phone can depend on its sessions (N43), [ADR-0917](docs/decisions/ADR-0917-the-pcf-of-a-session-tells-the-pcf-of-its-ue-n43.md): the PCF of a session tells the PCF of the phone, and that one gives the AMF and the gNB another RFSP index. The AMF now takes policy updates from the PCF. New PCF setting `access_policies`, empty by default.
- The NSSFs of two networks work together (N31), [ADR-0916](docs/decisions/ADR-0916-the-nssfs-of-two-networks-work-together-n31.md): for a session that runs through the subscriber's network, the visited network gets the slice and the NRF there. How to set it up: [Roaming partners](docs/operations/roaming.md).
- The NRFs of two networks work together (N27), [ADR-0915](docs/decisions/ADR-0915-the-nrfs-of-two-networks-work-together-n27.md): a function finds functions of a partner network, gets a token there and hears of changes, all through the SEPPs. How to set it up: [Roaming partners](docs/operations/roaming.md).
- Several NSACFs keep one slice limit together (N99), and roamers are held to what their home network allows (N97), [ADR-0914](docs/decisions/ADR-0914-one-slice-limit-for-several-nsacfs-and-for-roamers-n99-and.md). A refusal by another vendor's NSACF is obeyed now: our AMF, SMF and NSACF had the list of refusals in a wrong form. How to set it up: [Slice limits](docs/operations/slice-limits.md).
- A phone gets the server near it, and its traffic leaves there from the first packet on: the EASDF (N88), [ADR-0913](docs/decisions/ADR-0913-a-phone-gets-the-server-near-it-the-easdf-n88.md). How to set up a site: [Servers near the phone](docs/operations/edge-servers.md). The SMF also gives phones the DNS servers in its settings; before, they got none.
- A phone joins a WLAN with its SIM, without a password and without the 5G core: the NSWOF (N60), [ADR-0912](docs/decisions/ADR-0912-a-phone-joins-a-wlan-with-its-sim-the-nswof-n60.md). How to connect a WLAN: [Wi-Fi with the SIM](docs/operations/wifi-with-the-sim.md).
- Applications of the operator recognise a customer by the SIM, also on Wi-Fi: the GBA bootstrapping function (N65, N66, N67, N68), [ADR-0911](docs/decisions/ADR-0911-applications-know-the-customer-by-the-sim-the-gba.md). How to use it: [Applications that know the customer by the SIM](docs/operations/sim-sign-in.md).
- Public warnings: an authority sends one to the new CBCF, and all gNBs of the area broadcast it, with update, cancel and end time; the AMF had answered such messages without sending them (N50, [ADR-0910](docs/decisions/ADR-0910-public-warnings-reach-the-phones-of-an-area-cbcf-n50.md)).
- A phone's radio capabilities get a short ID from the new UCMF, so that a gNB need not ask the phone for them each time; a phone's maker can give its own IDs, through the NEF or directly (N55, N56, N57). The AMF keeps the capabilities of idle phones also without it ([ADR-0909](docs/decisions/ADR-0909-a-phone-s-radio-capabilities-get-a-short-id.md)).
- Phones with the login of their company (N83): the name `user17@example.com` is sent to the company's AAA server by EAP over RADIUS, by the realms in `aaa_realms` (UDM) and `realms` (NSSAAF); off as shipped ([ADR-0908](docs/decisions/ADR-0908-the-first-login-of-a-phone-goes-to-the-aaa-server-of-its.md)).
- Slices with an authentication of their own (`nfs/nssaaf`, new, port 7834, RADIUS disconnect port 3799/udp): a phone gets such a slice only after the AAA server of the slice's owner lets it in, and the owner can take it back, which ends its sessions (N58, N59). **A slice whose subscription asks for this (`requiredAuthnAuthz`) is refused while `slice_authentication.enabled` of the AMF is off, which is the default; before, it was given.** New certificate and RADIUS secret: `scripts/gen-lab-pki.sh nssaaf` ([ADR-0907](docs/decisions/ADR-0907-a-phone-is-authenticated-for-a-slice-by-the-slice-s-owner.md)).
- The operator's own application (`nfs/akma-af`, new, port 7833): a phone signs in with the key from its 5G registration, without a password, and reads its own balance (N62). `GET bucket` of the balance service takes the filter `logicalResource.id`. New certificate: `scripts/gen-lab-pki.sh akma-af` ([ADR-0906](docs/decisions/ADR-0906-the-operator-s-own-application-signs-a-phone-in-with-its.md)).
- A phone keeps its registration and its PDU sessions when its AMF dies and it comes back with a registration update (N18): with the new AMF setting `context_backup` an encrypted copy of its context is kept at the UDSF, and another AMF of the set goes on from it; needs the key file `amf/context-backup.kek` (`scripts/gen-lab-pki.sh`) ([ADR-0905](docs/decisions/ADR-0905-another-amf-of-the-set-finds-a-phone-at-the-udsf-when-its.md)).
- The IMS charging gateway can charge calls over the CHF's 5G interface (N45): setting `charging_interface` = `nchf`; as shipped it stays Diameter Ro. The CHF settles an IMS call on the sum of its reports ([ADR-0904](docs/decisions/ADR-0904-ims-calls-can-be-charged-over-nchf-n45.md)).
- A phone that comes from another AMF keeps its registration and its PDU sessions (N14): the new AMF finds the old one at the NRF by the 5G-GUTI and fetches the phone's context; new AMF setting `context_transfer` ([ADR-0903](docs/decisions/ADR-0903-a-phone-that-comes-from-another-amf-keeps-its-registration.md)).
- The TSCTSF finds its UDM and BSF at the NRF (N96); `udm_base_url` and `bsf_base_url` are empty as shipped, a URL there is used instead. The UDM lists its services at the NRF ([ADR-0902](docs/decisions/ADR-0902-the-tsctsf-finds-its-udm-and-bsf-at-the-nrf-n96.md)).
- An application can learn when a phone's data session starts and ends (N29): the NEF asks the UDM, the UDM the SMFs, and the SMF reports to the NEF. New UDM setting `smf_base_urls`. The SMF now ends event subscriptions at their expiry and report limit ([ADR-0901](docs/decisions/ADR-0901-pdu-session-status-for-applications-n29.md)).
- **The NSSF avoids a full slice at a registration** ([ADR-0900](docs/decisions/ADR-0900-the-nssf-avoids-a-full-slice-with-the-nwdaf-s-load-figures.md), N34) with the load figures of the NWDAF. Off by default: NSSF setting `slice_load`.
- **An application can ask how many phones are in an area** ([ADR-0899](docs/decisions/ADR-0899-the-nef-asks-the-amfs-how-many-ues-are-in-an-area.md), N51): tracking areas or cells, once or periodically, from the last known locations. NEF setting `amf_base_urls`.
- **An application can ask how full a network slice is** ([ADR-0898](docs/decisions/ADR-0898-the-nef-asks-the-nsacf-how-full-a-slice-is.md), N82): the number of phones or sessions, as a number or a percentage, once, periodically or at a threshold. NEF settings `nsacf_base_url` and `af_services`. The NSACF now ends a subscription at its expiry.
- **API calls through the NEF can be charged** ([ADR-0897](docs/decisions/ADR-0897-api-calls-through-the-nef-are-charged-at-the-chf.md), N44): the application function is the customer, and each call or notification is a unit that has a price in the product catalogue; an application function without credit can be refused. Off by default: set `exposure_charging` of the NEF. The new setting `application_functions` says which application function each caller may act as; **set it before you charge**, as nothing is checked while it is empty.
- **The AMF registers at the UDM, and the network can deregister a phone** ([ADR-0896](docs/decisions/ADR-0896-the-amf-registers-at-the-udm-and-the-network-can-deregister.md), N8): the UDM knows the AMF of each phone, tells the old AMF when another one takes over, and `dereg-amf` at the UDM ends a registration; the phone is told. A deregistration now also gives back the place in the slice and ends the SMS. **Upgrade:** set `udm_registration` of the AMF (on in the shipped file, off when missing). The UDM now refuses a change of a registration by an AMF whose GUAMI is not the registered one.
- **The AMF tells the CHF about registrations** ([ADR-0895](docs/decisions/ADR-0895-the-amf-tells-the-chf-about-registrations.md), N41 and N42): a charging record for each registration, update and deregistration. Off by default: set `registration_charging` of the AMF. The CHF now keeps a record of every one-time event, also of one without units.
- **The AMF asks the 5G-EIR about a phone when it registers** ([ADR-0894](docs/decisions/ADR-0894-the-amf-asks-the-5g-eir-about-a-phone-when-it-registers.md), N17): a prohibited phone is refused. Off by default: set `equipment_check` of the AMF and `equipment_lists` of the 5G-EIR. **Upgrade:** the three example devices in the 5G-EIR's code are gone.
- **The SMF works with another vendor's UPF** ([ADR-0893](docs/decisions/ADR-0893-the-smf-works-with-another-vendor-s-upf-and-the-core-and.md)): tried with Open5GS 2.7.7. Six faults on N4 are gone; with such a UPF downlink data was not charged. The core and the UPF also ran on two machines, with that UPF and with ours. New UPF setting `n3_bind_address` for hosts behind address translation. Scripts run the core and the UPF on two machines.
- **Architecture diagrams of v0.4.0**: the README overview and the core, NWDAF, deployment and charging diagrams are drawn again from the current state.
- `scripts/lab/upgrade-test.sh`: upgrade, rollback and upgrade again as one command, with a phone and the data checked after each (OPS-01). It passed on a second
  machine. `make lab-upgrade` also works when the old containers do not run, and when Docker has deleted the layers of the old images.
- **`make lab-upgrade` keeps the old images also when the build of the new version deleted them** (ADR-0874). With Docker's containerd image store it stopped halfway, with the lab down and no way back. An image is then made from the old container, and an upgrade that stops says how to start the old version again.
- **SMF: its N4 address, port and PFCP identity are settings** ([ADR-0859](docs/decisions/ADR-0859-the-smf-s-n4-address-port-and-pfcp-identity-are-settings.md)). It told every UPF its address is 127.0.0.1. **Upgrade:** `config/smf.json` needs `pfcp_bind_address`, `pfcp_bind_port` and `pfcp_advertised_ipv4`; the SMF does not start without them.
- **CHF: charging records are kept on disk until Doris has them** ([ADR-0861](docs/decisions/ADR-0861-charging-records-are-kept-on-disk-until-doris-has-them.md)). A CHF killed during a Doris outage no longer loses them. Set `cdr_journal_dir`; Compose and Helm do.
- **SMS charging: no money stays held when a message is lost or the SMSF, CHF or balance system fails** ([ADR-0862](docs/decisions/ADR-0862-sms-charging-leaves-no-money-held-when-a-message-is-lost-or.md)). Settlements are repeated until the balance has them, and move money once; this holds for data and voice too. **Upgrade:** apply `deploy/db/charging/71-balance-idempotency.sql` before the new balance management starts.
- **Certificates, CAs and token keys change without a restart** ([ADR-0875](docs/decisions/ADR-0875-certificates-cas-and-token-keys-change-without-a-restart.md)): the NFs see changed files within a second, and a peer of a removed CA is refused on its open connection too. Setting `tls_crl_path` for a revocation list; `scripts/rotate-lab-pki.sh`.
- **Orders change a customer** ([ADR-0876](docs/decisions/ADR-0876-orders-change-a-customer-product-suspend-resume-end.md)): another product, suspend, resume, end, also in the operator screens. The SMF checks the subscription at the UDM (N10) and ends sessions when it changes; the CHF gives a suspended or ended customer nothing. **Changed:** a second activation of a customer who exists is refused (409).
- **The AMF handles UEs at the same time** ([ADR-0877](docs/decisions/ADR-0877-the-amf-handles-the-messages-of-each-ue-in-a-queue-of-its.md)): one queue per UE instead of one thread per gNB, so a slow answer for one UE does not hold up the others. Setting `ngap_workers`.
- **N9 and local breakout** ([ADR-0878](docs/decisions/ADR-0878-n9-and-local-breakout-an-uplink-classifier-at-a-upf-near.md)): traffic that a PCF rule names leaves at a UPF near the gNB, the rest goes over N9 to the central one. Settings: `traffContDecs` in the PCF's `dnn_policy_decisions`, `dnais` in the UPF's `served_slices`. The UPF also reports the usage of a session that only has flow-based usage rules.
- **Bit rates per flow** ([ADR-0879](docs/decisions/ADR-0879-the-upf-enforces-the-bit-rates-of-each-service-data-flow.md)): the UPF holds each service data flow to the maximum rate of its PCF rule, a non-GBR flow also counts in the session's limit, and new rates apply to the running flow.
- **CHF: a slow charging request that is repeated no longer holds the money more than once** ([ADR-0880](docs/decisions/ADR-0880-a-charging-request-that-comes-again-is-never-done-twice.md)). New setting `idempotency_claim_seconds`.
- **IPv6 and IPv4v6 sessions** ([ADR-0881](docs/decisions/ADR-0881-ipv6-and-ipv4v6-sessions-the-smf-announces-the-prefix-the.md)): one session carries both, with one limit and one bill. Off until `ue_ipv6_prefix_pools` (SMF) and an IPv6 network in `n6.ue_pools` (UPF) are set; `n4u` in the SMF. The UPF now drops uplink packets from an address that is not the phone's. The PCF sends a session binding again until the BSF has it (`bsf_retry_seconds`).
- **Handover moves the traffic** ([ADR-0882](docs/decisions/ADR-0882-handover-moves-the-traffic-over-n2-and-with-a-path-switch.md)): over N2 and with a path switch (Xn), with End Marker and forwarding, no packet lost in the lab. Before, the packets to the phone went to the old gNB after a path switch. Settings `handover` in the AMF and the SMF. NGAP, CAP and MAP messages no longer wait up to 200 ms for an acknowledgement. The simulator is now based on UERANSIM v3.4.0: delete `simulators/ransim/vendor/UERANSIM` and fetch it again.
- **An application moves its traffic** ([ADR-0883](docs/decisions/ADR-0883-an-application-moves-its-traffic-and-network-functions-talk.md)): a traffic influence request to the NEF changes the path of a running session to a UPF at the named location, and back. Off until the PCF has `traffic_influence_policies` for the data network; the NEF finds the PCF through the BSF (`bsf_base_url`). The simulator changed again: delete `simulators/ransim/vendor/UERANSIM` and fetch it again.
- **The SCP forwards requests** (ADR-0883): `scp_base_url` in an NF sends its requests through the SCP, which also finds the target itself. Empty (default): direct, as before. What to expect: [`docs/operations/sbi-communication.md`](docs/operations/sbi-communication.md).
- **Charging records become a model and a policy** ([ADR-0885](docs/decisions/ADR-0885-charging-records-become-usage-features-a-model-and-a-policy.md)): the NWDAF computes each subscriber's usage from the CHF's records, trains a model on it and reports usage far above the expected; the PCF can lower the session's speed for a while (`analytics_actions`, logs only by default). Guide: [`docs/operations/usage-analytics.md`](docs/operations/usage-analytics.md). **Upgrade:** `config/nwdaf.json` needs `usage_model` and Doris the table `subscriber_usage` (`nfs/chf/schema.features.doris.sql`; Compose creates it).
- **The daily usage features are right** (ADR-0885). They added up running totals, and counted sessions without Updates as 0. Compute the days that matter again with `tools/chf-features/extract_features.py`.
- **Charging answers do not wait for Doris** ([ADR-0889](docs/decisions/ADR-0889-charging-answers-do-not-wait-for-doris-and-the-core.md)): with a journal (`cdr_journal_dir`) the CHF sends its records to Doris in batches (`cdr_batch_size` 0 = automatic, `cdr_flush_interval_ms`). 100 sessions at once take 0.3 s in the place of 6.4 s. A host that loses power can lose about the last second of records.
- **Charging records survive Doris and the CHF both being killed under load** (ADR-0889, gap BSS-03): nothing missing, nothing double, tried with 16 phones. The SMF uses a request number again that never reached a CHF, so the CHF raises no false alarm for lost records.
- **SMS are paid once, whatever is killed** (ADR-0862, gap BSS-04): 200 SMS with lost answers while the CHF and the balance management are killed ten times; seven runs, each delivered SMS paid once and no money held (`scripts/test/sms-charging-in-containers.sh`).
- **Measured against free5GC v4.3.0** (ADR-0889, first part): 100 phones register at once in about 0.23 s, at free5GC in 0.60 to 0.66 s; ours needs more memory. [`docs/BENCHMARK_RESULTS.md`](docs/BENCHMARK_RESULTS.md) has all runs. Sessions and data speed followed on 2026-12-28, which closes PERF-01: with a session each 0.32 s against 0.49 to 0.51 s, one phone 2.1 against 1.8 Gbit/s of TCP; free5GC needs less processor time per gigabyte and less memory, and ran without quota.
- **The simulator no longer crashes with many phones at once** (ADR-0889): delete `vendor/UERANSIM` and run `simulators/ransim/fetch-and-build.sh` again.
- **A second CHF takes over** ([ADR-0888](docs/decisions/ADR-0888-a-second-instance-takes-over-and-nothing-is-charged-twice.md)): `sbi_alternatives` in each NF names instances that share their state; the SMF sends an idempotency key, and the second CHF finishes what the first one began. Tried by killing a CHF under load: nothing charged twice, nothing left held. Empty by default. Guide: [`docs/operations/failover.md`](docs/operations/failover.md).
- **CHF: each service of a session is charged at its own price** ([ADR-0890](docs/decisions/ADR-0890-paid-voice-and-sms-between-phones-of-other-vendors-and-each.md)). A session with several rating groups, such as data and a call, was settled at the average price of all of them: too little or too much. Sessions with one rating group were right. Bills already written are not corrected.
- **A standard phone gets SMS over NAS** (ADR-0890). The AMF read the phone's request for SMS only from the unencrypted first message, where a standard phone does not put it, and forgot the permission when the phone came back from idle.
- **VoNR, VoLTE, 2G, 3G and SMS traffic for load runs** ([ADR-0856](docs/decisions/ADR-0856-charged-vonr-volte-2g-3g-and-sms-traffic-for-the-load-runs.md)). `tools/service-traffic-gen` charges such calls at the CHF and sends SMS from phone to phone at a fixed rate. Calls have no SIP, radio or voice packets.
- **Bundles and customers for load runs** ([ADR-0857](docs/decisions/ADR-0857-the-bundles-and-the-100-000-customers-of-the-load-run.md)). `scripts/e2e-voice/seed_bundles.py` creates nine consumer and enterprise bundles and onboards any number of customers through the order API. `check_charges.py` then checks every charge and balance of a run, and [`RUN.md`](scripts/e2e-voice/RUN.md) is the plan of the v0.4.0 run.
- **Settings of a new version on a machine that has its own**: `scripts/lab/carry_settings.py` takes the new settings, carries over what the machine had changed, and names what needs a look. That includes each new setting with a port, which has this version's port and not the machine's.
- **Shorter interruption when a flow is replaced**: the SMF asks the CHF for the new quota before it ends the old flow, about 5 instead of 25 ms without a rule (ADR-0883, ADR-0891).
- **One charging record for each service of a request, and faster charging records** ([ADR-0892](docs/decisions/ADR-0892-the-cdr-table-keeps-one-record-for-each-service-and-takes.md)): the second service of a request replaced the record of the first. The CHF now loads records in bulk into Doris, about 7,700 instead of 850 a second with one connection. New setting `doris_load_urls`. **Upgrade:** the table `chf_cdr.cdr` gets a new key: `deploy/db/doris/migrate-cdr-key.sh` copies it, in Compose by itself; Doris needs disk space for a second copy. See [`docs/operations/lab-installation.md`](docs/operations/lab-installation.md).
- **What the phone says in a call is counted on the call's flow, and phones that use TCP can be called** (ADR-0890).
- **Paid calls and SMS tried with other vendors' software** (ADR-0890, gap ADV-02): Asterisk as IMS phones, libosmocore as SMS phones, over the simulated radio; sound, texts, records, balances and bills agree (`scripts/test/voice-in-containers.sh`, `sms-in-containers.sh`). **Upgrade:** delete `vendor/UERANSIM` and run `simulators/ransim/fetch-and-build.sh` again; the IMS pool 10.46.0.0/16 is new in the UPF's `n6.ue_pools`.
- **Our own gateways for phones on Wi-Fi** ([ADR-0887](docs/decisions/ADR-0887-our-own-n3iwf-and-tngf-in-c.md)): new programs `n3iwf` (untrusted Wi-Fi, tried with free5GC's phone) and `tngf` (trusted Wi-Fi, tried with free5GC's phone over simulated Wi-Fi), with Compose services and Helm charts. The AMF serves a TNGF ([ADR-0886](docs/decisions/ADR-0886-the-amf-serves-a-tngf-phones-on-trusted-wi-fi.md)). No rekeying yet. Guide: [`docs/operations/non-3gpp-access.md`](docs/operations/non-3gpp-access.md).
- **Phones on Wi-Fi** ([ADR-0884](docs/decisions/ADR-0884-a-phone-registers-over-an-untrusted-network-through-another.md)): the AMF serves an N3IWF (untrusted non-3GPP access), tried with free5GC's N3IWF and phone. One access at a time. How to connect one: [`docs/operations/non-3gpp-access.md`](docs/operations/non-3gpp-access.md).
- **AMF: a phone that registers anew leaves no open sessions** (ADR-0884). Its old sessions had no final charging record, and its old connection stayed. A SUCI with a routing indicator of fewer than four digits is accepted.
- **UPF: the last packet of a flow that ends is charged** (ADR-0883). A packet that was sent while its flow was removed could be on no bill.
- **CHF: a burst of charging records larger than `cdr_outage_buffer_rows` loses none while Doris works** (ADR-0861). The oldest left the memory as if Doris were away, and were lost without the journal. The default (200000) was not reached this way.
- **The lab installs from a fresh clone, and can be upgraded and rolled back with its data** ([ADR-0874](docs/decisions/ADR-0874-a-clean-installation-upgrade-and-rollback-that-anyone-can.md)): `make lab-upgrade`, `lab-rollback`, `lab-backup`, `lab-phone`; guide in [`docs/operations/lab-installation.md`](docs/operations/lab-installation.md). **Upgrade a v0.3.x lab only with `make lab-upgrade`:** its charging records are in the Doris container, and `make lab-up` would delete them.
- **`make lab-phone` no longer waits at a question about its log files after PASS** (ADR-0874).
- **CHF: charging records are not replaced after Valkey lost its data, and a Diameter watchdog no longer ends the connection** (ADR-0874).
- **SMF, NRF and AMF keep their state over a restart** ([ADR-0873](docs/decisions/ADR-0873-the-session-management-repository-and-access-functions-keep.md)): settings `redis_url` and `state_name` in the SMF and NRF, `keep_ue_contexts` and `default_dnn` in the AMF, `report_retry_seconds` and `report_retries` in the UPF. Sessions, traffic and charging go on when the SMF, NRF or AMF is killed and started again. The UPF repeats a usage report until the SMF has it. A phone whose session is gone learns it at once. **The compose lab now needs Valkey passwords for the SMF and NRF** (`scripts/gen-lab-pki.sh smf nrf`) and keeps Valkey on disk.
- **The SMF chooses the UPF by data network, slice and area, and handles a lost one** ([ADR-0872](docs/decisions/ADR-0872-the-smf-chooses-the-upf-by-data-network-slice-and-area.md)): `served_slices`, `served_tais` and `priority` in the UPF, `upf_heartbeat_seconds` and `require_upf` in the SMF. The sessions of a lost UPF are charged with its last figures and set up again elsewhere. A released session is now also released at the gNB, so the phone can set it up again. **A session that no UPF can carry is now refused**, unless `require_upf` is `false`.
- **A phone registers only on the slices of its subscription** ([ADR-0871](docs/decisions/ADR-0871-a-phone-registers-only-on-the-slices-of-its-subscription.md)): `supported_slices` and `slice_admission` in the AMF. The phone is told its allowed, rejected and configured slices. **A subscriber without slices in the UDM can no longer register**, unless `slice_admission` is `all`.
- **The AMF can choose the SMF by slice and data network** ([ADR-0870](docs/decisions/ADR-0870-the-amf-chooses-the-smf-by-slice-and-data-network.md)): `smf_selection`, off by default; the NSSF's slices are a setting (`network_slices`). A session request that reaches no SMF is returned to the phone with its cause.
- **An SMF can be found by slice, DNN and tracking area** ([ADR-0869](docs/decisions/ADR-0869-smf-discovery-by-slice-dnn-and-tracking-area.md)): NRF discovery applies `snssais`, `dnn` and `tai`; the SMF registers its services, port and `served_slices`.
- **NRF: a subscriber gets only the events it asked for and may see** ([ADR-0868](docs/decisions/ADR-0868-nrf-notifications-follow-the-subscription.md)): `subscrCond`, `reqNotifEvents`, `notifCondition`, `validityTime`, and NF_ADDED and NF_REMOVED. A filter the NRF cannot apply is refused.
- **Balance, charging record and bill carry the same amount, and an old charge can be calculated again** ([ADR-0867](docs/decisions/ADR-0867-one-amount-for-a-session-on-the-balance-the-record-and-the.md)). Amounts are rounded once to 6 decimals; `GET /chf-admin/v1/charges/{chargingDataRef}`. Test: `scripts/test/billing-in-containers.sh`.
- **UPF: uplink packets are no longer lost in a default-size receive buffer** ([ADR-0866](docs/decisions/ADR-0866-the-upf-receive-buffer-on-n3-is-a-setting-and-its-losses.md)). Setting `n3_receive_buffer_kilobytes`; what is still lost is counted. Test with charging: `scripts/test/traffic-in-containers.sh`.
- **AMF: an idle phone is paged for downlink data** ([ADR-0865](docs/decisions/ADR-0865-the-amf-pages-an-idle-phone-for-downlink-data-without-a-nas.md)). The AMF refused the SMF's request because it carried no NAS message. Run with a simulated phone: `scripts/test/idle-phone-in-containers.sh`.
- **UPF: downlink packets for an idle phone are kept, reported to the SMF for paging, and delivered in order** ([ADR-0863](docs/decisions/ADR-0863-the-upf-buffers-downlink-packets-for-an-idle-phone-and.md)). Limits in `config/upf.json` `dl_buffering`.
- **AMF: SNOW 3G (128-NEA1, 128-NIA1), and the NAS algorithms are chosen for each phone** ([ADR-0864](docs/decisions/ADR-0864-128-nea1-and-128-nia1-snow-3g-in-c-and-nas-algorithms.md)). A phone without AES can register. Order in `config/amf.json` `nas_security`; a phone with no allowed algorithm is rejected. The algorithm's owners ask its users for a signed undertaking; see the ADR.
- **Priority order for 26 gaps found in a comparison with free5GC v4.3.0** ([ADR-0860](docs/decisions/ADR-0860-priority-order-for-the-gaps-found-in-the-comparison-with.md)).
- **NWDAF: usage features also for days before its tables existed** ([ADR-0885](docs/decisions/ADR-0885-charging-records-become-usage-features-a-model-and-a-policy.md)): an installation with older charging records got none. The NWDAF also took every refusal of Doris for a lack of memory, and stopped late.
- **No data beyond the granted amount** ([ADR-0891](docs/decisions/ADR-0891-no-data-beyond-the-granted-amount.md)): the UPF stops at the last granted octet or second. A customer whom the CHF refuses, or for whom no CHF answers, gets no more data; a usage report without an answer is kept and sent again. **Upgrade:** `no_quota_action` of the SMF is gone. A customer without a balance or tariff now has no data. A network without a CHF needs `charging_enabled: false`, or its sessions are refused. New: `charging_retry_seconds`, `quota_threshold_percent` (80: when the SMF asks for the next grant).
- **AMF: a phone that answers at once** ([ADR-0877](CHANGELOG.md)): a phone that used its new 5G-GUTI on another connection right after the REGISTRATION ACCEPT could have its messages handled out of order and lose that connection.
- **S-CSCF, IMS-GWF, SMF and UDM stop cleanly**: at the end of the process a thread could still use what was already gone (found by ThreadSanitizer).
- **SMS charging on N46** ([ADR-0848](docs/decisions/ADR-0848-sms-is-charged-on-n46-reserved-first-and-paid-when-delivered.md)). The SMSF asks the CHF before it accepts an SMS and reports the outcome: reserved first and paid when delivered (ECUR, the default), at once (IEC) or afterwards (PEC). A subscriber without credit gets an error and the SMS goes nowhere. The CHF now handles one-time events (`oneTimeEvent`), rates a single SMS on its own rating group, and billing reads event records. New keys: `sms_charging` in `config/smsf.json` (on by default: without a CHF set `enabled` to false), `sms_rating_group` in `config/chf.json`.
- **Reference points are configured on the operator screens** ([ADR-0847](docs/decisions/ADR-0847-every-reference-point-is-configured-on-the-operator-screens.md)). Settings of 29 of the 31 built reference points have a full data model and can be changed at each node, for example the CHF's spending levels and the PCF's speeds for N28. CI checks it. Interception settings are locked, and keys inside lists are masked.
- **The UPF limits a session's speed in both directions** ([ADR-0846](docs/decisions/ADR-0846-the-upf-holds-a-session-to-its-uplink-and-downlink-session.md)). The Session-AMBR the PCF decides now holds for downloads and for the userspace uplink, and changes in the session take effect at once. IMS voice media is outside it. Before this only one uplink path was limited.
- **The SMSF registers at the UDM and checks the SMS subscription** ([ADR-0845](docs/decisions/ADR-0845-the-smsf-registers-at-the-udm-and-checks-the-sms.md)). N21: when the AMF activates SMS for a phone, the SMSF registers at the UDM (TS 23.502 4.13.3.1), reads the SMS Management Subscription data and refuses a user it does not allow; it deregisters on Deactivate. The subscription also decides each MO and MT SMS. With it the SMSC finds a recipient without help, and a phone that comes back into reach gets its waiting SMS. New `config/smsf.json` keys: `udm_base_url`, `plmn_id`, `udm_registration_enabled`, `allow_without_sms_subscription_data`.
- **The SMSC: SMS from phone to phone over SBI** ([ADR-0844](docs/decisions/ADR-0844-the-smsc-takes-stores-and-forwards-sms-over-sbi-sms-iwmsc.md)). A new NF, the SMS-IWMSC, SMS Service Centre and SMS-GMSC of TS 23.540. It takes a phone's SMS from the SMSF (`Niwmsc_SMService`), stores it in its own PostgreSQL before it answers, finds the recipient's SMSF at the UDM and delivers it. For an absent phone or a full memory it subscribes at the UDM and delivers on the alert. Docker, Compose and Helm included. Not yet: the SMSF does not register at the UDM, so outside the tests a recipient counts as absent; SMS charging and SMS over IMS follow.
- **The SMSF sends MO SMS to the SMS-IWMSC and returns the Service Centre's report to the phone** ([ADR-0843](docs/decisions/ADR-0843-the-smsf-sends-mo-sms-to-the-sms-iwmsc-over-niwmsc.md)). An SMS-SUBMIT gets its CP-ACK at once; the SMSF finds the SMS-IWMSC at the NRF (SMS_IWMSC, niwmsc-smservice), sends `Niwmsc_SMService_MoForwardSm` with the phone's CP-DATA (TS 23.540 5.2.2, TS 29.579), and gives the phone the SC's RP-ACK or RP-ERROR; an SMS-IWMSC error becomes the RP-Cause of TS 23.540 table 5.3.2-2. With no SMS-IWMSC the phone gets the RP-ERROR of before. `TS29579_Niwmsc_SMService.yaml` is now generated; its `SmsData`/`SmsDeliveryData` and the IP-SM-GW's carry their file tag (ADR-0017). Second of three SMS PRs; the SMSC follows. Not yet: SMS-IWMSC selection by SUPI/GPSI/SC address, RP-SMMA to the UDM.
- **The UDM routes SMS by GPSI and tells the SMS-GMSC when a phone can take SMS again** ([ADR-0842](docs/decisions/ADR-0842-the-udm-resolves-a-gpsi-in-sendroutinginfoforsm-and.md)). `Nudm_UECM_SendRoutingInfoForSM` resolves the GPSI an SMS-GMSC sends (TS 23.540 5.1.2) to the SUPI through the UDR's Identity Data and names the registered SMSF. `Nudm_EE` now sends notifications: an SMSF registration raises `UE_REACHABILITY_FOR_SMS` and an SMSF update with `ueMemoryAvailableInd` raises `UE_MEMORY_AVAILABLE_FOR_SMS` (TS 23.540 5.1.8), to subscriptions made by GPSI or SUPI, which the UDM then deletes. First of three SMS PRs (UDM, SMSF, then the SMSC). Not yet: reachability through the AMF, reachability flags, notification retry.
- **The IMS-GWF: online charging of IMS calls over Diameter Ro** ([ADR-0841](docs/decisions/ADR-0841-the-ims-gwf-charges-ims-calls-online-over-diameter-ro-as-a.md)). A new NF, a SIP AS the S-CSCF reaches over ISC. An originating INVITE waits at 100 Trying while the HSS gives the served user's IMSI and a CCR-I (Service-Context-Id `32260@3gpp.org`, Node-Functionality AS) reserves CC-Time from the CHF; a CCR-U goes before the grant runs out and a CCR-T on BYE or a failed set-up. No units means 403 Forbidden; when a refused update's last units are used, both parties get a BYE with Reason 403 (TS 32.260 5.3.2.3.2). The HSS now lists the IMSI in private-identities; the NRF matches the NF type IMS_AS to a certificate named ims-as. Docker, Compose and Helm included. It charges on rating group 12 of its own (user decision), apart from the bearer's rating group 2 at the SMF; the lab's shared iFC set 1 now sends every originating call through it, and the voice seed script prices RG 12 per minute (Ro).
- **The S-CSCF routes calls to application servers over ISC** ([ADR-0840](docs/decisions/ADR-0840-the-s-cscf-runs-the-served-user-s-initial-filter-criteria.md)). The served user's initial filter criteria from the HSS (own and shared sets) are ordered and matched per TS 29.228 (CNF/DNF, Request-URI, method, headers, session case, SDP); a matching request goes to the AS with an original dialog identifier and P-Served-User, and on to the next one when it comes back. An AS that stays silent or fails before ringing is passed by unless its default handling ends the session. Groundwork for the IMS-GWF that sends Diameter Ro (voice step 4b).
- **README badges aligned, with N28, Diameter Ro, reference points and network functions** ([ADR-0820](docs/decisions/ADR-0820-readme-maturity-badges-with-counts-ci-keeps-from-overstating.md)). One centered table with a labelled row per group. The charging badge names N28 and Diameter Ro. New counted badges show the reference points N0-N100 (built and one side, of 84) and the network functions. The counts are refreshed.
- **Diameter Ro at the CHF for IMS voice** ([ADR-0839](docs/decisions/ADR-0839-the-chf-answers-diameter-ro-for-ims-voice-cc-time-units-ims.md)). A CCR with Service-Context-Id `32260@3gpp.org` is rated as protocol Ro in seconds (CC-Time), its IMS-Information goes into the CDR as IMSChargingInformation, the CCR-T settles on every second and octet the session reported (fixing Gy as well), and a rating group the balance cannot cover gets Result-Code 4012. Fixed: the CHF aborted on every time grant (per-minute prices).
- **UPF: a single service data flow can be removed** ([ADR-0837](docs/decisions/ADR-0837-a-voice-qos-flow-ends-with-its-call-the-upf-removes-the.md)). Remove PDR, URR and QER take
  the rules of one call's voice flow away, and the response reports its final usage. A Remove QER no longer deletes
  the session's own QER when it names another one.
- **SMF: a voice flow can end before the PDU session** (ADR-0837). When the PCF removes a PCC rule, the SMF takes
  the flow off the UPF, the phone and the radio, and charges its last usage. Usage reports of a flow added
  to a running session are no longer discarded.
- **PCF: the rules of an AF session follow it** (ADR-0837). Changing or deleting the AF session of a call now
  changes or removes its PCC rules at the SMF, and two calls never share a precedence.
- **N28: policy counters follow the subscriber's spending** ([ADR-0833](docs/decisions/ADR-0833-policy-counters-follow-the-subscriber-s-spending.md)): new
  `config/chf.json` key `policy_counters` (empty by default). The CHF counts each subscriber's spending
  and tells the PCF when a limit is reached; the PCF limits the session and lifts the limit again.
- **IMS calls** ([ADR-0835](docs/decisions/ADR-0835-phone-to-phone-calls-through-the-p-cscf-and-s-cscf.md)): registered phones call each other through the P-CSCF
  and S-CSCF, and the network can end a call. No voice QoS, call charging or emergency calls yet. New
  settings: `max_dialogs` (P-CSCF, S-CSCF), `icscfs` and `sip_max_transactions` (S-CSCF).
- **S-CSCF, registration state** ([ADR-0832](docs/decisions/ADR-0832-the-s-cscf-reports-registration-state-to-the-phone-and-its.md)): a phone and
  its P-CSCF can subscribe to the registration state and are told of every change, also when the
  network ends a registration.
- **P-CSCF, registration** ([ADR-0831](docs/decisions/ADR-0831-the-p-cscf-registers-phones-and-protects-them-with-ipsec.md)): a new NF,
  `nfs/pcscf`, where phones enter the IMS. It passes registrations to the I-CSCF and protects the
  phone's signalling with the kernel's IPsec, keyed by IMS AKA. No calls yet. Docker image, compose
  entry, Helm chart; the container needs `NET_ADMIN`.
- **P-CSCF: calls get their own voice QoS flow** ([ADR-0838](docs/decisions/ADR-0838-the-p-cscf-asks-the-pcf-for-the-qos-of-each-call-over-n5.md)).
  The P-CSCF reads the media both ends agreed on, finds the phone's PCF through the BSF and asks it for
  the call's QoS (N5); a call whose QoS is refused or lost is released. The call does not wait for its
  flow. New settings `port`, `self_base_url`, `bsf_base_url`, `ims_dnn`, `policy_worker_threads`,
  `call_without_qos`; the P-CSCF now listens on 7831 for the PCF.
- **Register of every reference point from N0 to N100** ([ADR-0834](docs/decisions/ADR-0834-a-register-of-every-reference-point-from-n0-to-n100-checked.md)):
  `docs/REFERENCE_POINTS.md` and a README table say which points are built, built on one side only or
  still in the pipeline. CI checks them against the code.
- **I-CSCF** ([ADR-0825](docs/decisions/ADR-0825-the-i-cscf-routes-registrations-and-incoming-calls-to-the-s.md)): a new NF, `nfs/icscf`. It routes
  SIP registrations and incoming calls to the user's S-CSCF, named by the HSS or selected by
  capabilities, and tries another one when that is silent. Docker image, compose entry, Helm chart.
- **SMF: choice for subscribers without balance** ([ADR-0830](docs/decisions/ADR-0830-operator-choice-for-packets-without-quota.md)): new
  `config/smf.json` key `no_quota_action`, `allow` (default, as before) or `drop`, and
  `no_quota_retry_seconds`. The CHF now answers `QUOTA_LIMIT_REACHED` for an empty account.
- **CI hardening from the OpenSSF Scorecard findings** ([ADR-0821](docs/decisions/ADR-0821-ci-hardening-from-the-openssf-scorecard-findings.md)): read-only workflow
  tokens, actions and CI service images pinned by hash, and CodeQL code scanning on every PR.
- **First VoNR step: IMS voice indication and P-CSCF address delivery** ([ADR-0818](docs/decisions/ADR-0818-the-amf-indicates-ims-voice-over-ps-and-the-smf-delivers-p.md)).
  The AMF can tell UEs that IMS voice over PS is supported (`ims_voice_over_ps_3gpp`), and the SMF
  gives a UE that asks the P-CSCF IPv4 addresses on the IMS DNN (`pcscf`). Both ship off: there is
  no P-CSCF yet.
- **CI checks the R19 completeness register** ([ADR-0816](docs/decisions/ADR-0816-ci-checks-that-the-r19-completeness-register-matches-the.md)):
  the `lint` job runs `gen_r19_deferred_register.py --check`, so code that starts using a REL-19
  YAML without regenerating `docs/R19_COMPLETENESS.md` fails (the register itself was
  regenerated by the docs review below: 297 files unused, not 305).
- **S-CSCF, increment 1** ([ADR-0824](docs/decisions/ADR-0824-the-s-cscf-registers-and-authenticates-ims-users-against.md)): a new NF, `nfs/scscf`. IMS users register,
  re-register and deregister over SIP with IMS AKA, checked against the HSS over TS 29.562. SIP is
  accepted only from `sip_trusted_networks`. No calls yet. Docker image, compose entry, Helm chart.
- **SIP layer for the IMS call servers** ([ADR-0823](docs/decisions/ADR-0823-the-cscfs-use-resiprocate-behind-a-shared-sip-library.md)): `libs/ims-sip`, on the open-source
  reSIProcate stack, gives the coming P-, I- and S-CSCF a SIP endpoint over UDP and TCP, IMS AKA
  digest authentication and charging-header access. No network function uses it yet.
- **README maturity badges** ([ADR-0820](docs/decisions/ADR-0820-readme-maturity-badges-with-counts-ci-keeps-from-overstating.md)): twelve badges for quality, standards and platform,
  each linked to its proof. CI checks that the counts never claim more than the repository holds.
- **Docs: the seamless 5G-to-6G logo and the expanded Road to 6G poster** (#248): the README hero,
  the eight crystal diagrams and the 32K poster carry the approved logo, each on its live version.
  The poster's SVG edition (`docs/diagrams/the-road-to-6g-32k.svg`) adds a clickable
  protocol and reference-point register. `docs/diagrams/README.md` lists the wording the artwork
  still owes (v0.3.3 badge, CAPIF and UAS partial, 50/43 tiles), checked against `main`.
- **Docs review against `main` (2026-12-19).** `docs/R19_COMPLETENESS.md` regenerated: 297 REL-19
  files unused, not 305 (the four CAPIF APIs, `Naf_Authentication` and three OAM specs are now
  used). Corrected in place, dated: AKMA and CAPIF partially implemented
  (`docs/SECURITY_COMPLIANCE.md`), the MCP server exists (`docs/AI_AGENTS_AND_MODELS.md`),
  `ai_advisory_ref` is built (`docs/DATA_MODEL.md`), N3IWF is in the pipeline
  (`docs/PERFORMANCE_MAPPING.md`), the SMF populates `pDUSessionChargingInformation`
  (`docs/CHARGING_MAPPING.md`). Added: a dated status update to `docs/COMPLIANCE_P1_P15.md`
  (NWDAF, event bus, 38 Helm charts, NEF exposure), the qualification run in
  `docs/RELEASING.md`, and today's six CI runners in `docs/project-context/host-toolchain.md`.
- **README loads faster; the overview and coverage atlas from the diagram suite.** The README
  overview and the Release 19 coverage atlas are now the dark editions from the 2026-12-19 diagram
  suite. The four large README images (hero, overview, poster preview, atlas) are shown as WebP
  previews in `docs/diagrams/web/` (about 1 MB together instead of about 7 MB), each linking to its
  full-resolution file. `tools/diagrams/check_readme_sync.py` accepts the overview's preview as the
  lead image and still requires the full PNG and SVG to be linked.
- README append-only check: a line the user approved removing can be listed with the quoted approval in `docs/project-context/readme-approved-removals.txt`; the check then allows that removal for the change that adds the entry, and for no later change (ADR-0810, extends ADR-0548).

- **Per-minute voice charging: UPF duration measurement and `usedUnitContainer.time` from the SMF** ([ADR-0806](docs/decisions/ADR-0806-upf-measures-duration-and-the-smf-reports-usedunitcontainer.md)). The UPF measures duration for URRs with Measurement Method DURAT (TS 29.244 5.2.2.2.1, Inactivity Detection Time, Time Threshold/Quota, Duration Measurement); the SMF arms it from the CHF `grantedUnit.time` and reports `usedUnitContainer.time`. New SMF keys `usage_inactivity_detection_time_s` (default 2) and `no_grant_report_seconds` (default 60). A call whose flow ends before its PDU session (ADR-0837) reports and charges its seconds too (Modification Response, Update, Release).
- **Usage reports can carry the usage since the last report (TS 29.244 5.2.2.3.1), UPF and SMF, behind `usage_reporting_mode`** ([ADR-0803](docs/decisions/ADR-0803-usage-reports-carry-the-usage-since-the-last-report-behind.md)), stage 1 of ADR-0793 option B. Default `"cumulative"` keeps today's behaviour; switch both NFs only together with stage 2 (CHF settlement on the sum of intervals).
- **The CHF can settle a session on the sum of its usage intervals** ([ADR-0804](docs/decisions/ADR-0804-chf-settles-a-converged-charging-session-on-the-sum-of-its.md)). New `config/chf.json` key `usage_settlement_mode`: `release_figure` (default, unchanged) or `sum_of_intervals`, which adds every Update's usedUnitContainer interval and the Release's, per ChargingDataRef in Redis, and counts a retransmitted Update (same invocationSequenceNumber) once. Pairs with the SMF/UPF `usage_reporting_mode` of ADR-0803 (#223); the two flip together.

- Network slice management (NSMF/NSSMF roles, TS 28.531/28.541/28.532) recorded as its own pipeline track with a README status row (ADR-0795); no code yet.

- NRF: NFDiscover filters AIOTFs by `aiot-area-ids` (TS 29.510 Query-AIoT, TS 23.369 5.3.1), a JSON array per TS 29.501 5.3.13; an AIOTF matches only if it serves all listed areas (ADR-0797).

- **CAPIF core function, PR 1: API Provider Management and API Invoker Management** ([ADR-0794](docs/decisions/ADR-0794-capif-core-function-pr-1-api-provider-management-and-api.md)).
  New `nfs/capif` (TS 23.222 / TS 29.222 / TS 33.122): API provider domains register with a regSec
  credential, API invokers onboard with an OAuth 2.0 credential on a server-certificate-only
  listener (port 7827), and the CCF issues each a client certificate (CN = its ID) for mutual TLS
  on port 7826. Resources are in Valkey. sbi-core gains an opt-in
  `TlsConfig::require_client_cert` (default unchanged). New config `config/capif.json`, compose
  service, Helm chart, `scripts/gen-lab-pki.sh capif` and `tools/capif/mint_credential.py`.
  Publish/Discover (PR 2) and Security/Events (PR 3) follow.
- **CAPIF core function, PR 2: Publish Service API and Discover Service API** ([ADR-0794](docs/decisions/ADR-0794-capif-core-function-pr-1-api-provider-management-and-api.md), update).
  An API publishing function publishes, retrieves, updates (PUT, merge-patch PATCH) and
  unpublishes service APIs for the API exposing functions of its own provider domain
  (`/published-apis/v1`). An onboarded API invoker discovers them with the TS 29.222 filters
  (`/service-apis/v1/allServiceAPIs`), including ApiSupportedFeatureQuery and
  MultiStepDiscovery. An invoker's allowed "apiList" is now the requested APIs that are
  published, and with CAPIF_Ext1 the rest go in "failureReasons". Deregistering a provider domain
  unpublishes its APIs. Every merge-patch now applies only its *Patch schema's members. Topology
  hiding, the Service API Update notifications and CAPIF-6 interconnection are not built.
- **The UDR opens one bounded PostgreSQL pool instead of a connection per store** ([ADR-0800](docs/decisions/ADR-0800-the-udr-s-stores-share-one-bounded-postgresql-pool.md)). 83 store classes opened 89 connections at start-up (measured); they now lease from one `nf_config::PgPool` of `db_pool_size` (default 8) connections. Start-up-flake fix 2 ("udr never became reachable").
- NEF: `Nnef_Authentication` relays UUAA (TS 23.256 5.2.2.2, 5.2.3) to the USS over `Naf_Authentication` (TS 29.255, now generated), and relays the USS's re-authentication, update and revocation notifications to the consumer; USS chosen by configuration; a USS test double for the tests (ADR-0798). Replaces the fixed 403.

### Fixed

- ctest asks each test program for its tests when it starts. Before, a parallel build could leave
  tests out without a word
  ([ADR-0982](docs/decisions/ADR-0982-ctest-asks-each-test-program-for-its-tests-when-it-starts.md)).
- AMF: two threads could use one flag at the same time, when the network ended a registration while the phone's gNB went away.
- NWDAF: a stop ends a model training that is running. It waited for the training, for up to ten minutes.
- Helm: the script for the lab certificates gives the UCMF and the CBCF their Valkey passwords, which it did not
  (ADR-0927).
- CHF: a session that asks for a number of units (one message, one call of an API) holds the price of that many. It held the price of the whole price unit, e.g. of 100
  messages ([ADR-0926](docs/decisions/ADR-0926-the-mmsc-charges-sending-and-fetching-a-multimedia-message.md)).
- The nightly fuzz test of the UPF's GTP-U parser builds again; it had been failing to build since 25 December.
- **UDM: phones without a concealed identity, behind another vendor's AMF or at a WLAN.** The UDM read the number in such a SUCI with swapped
  digits and did not find the subscriber ([ADR-0912](docs/decisions/ADR-0912-a-phone-joins-a-wlan-with-its-sim-the-nswof-n60.md)).
- An AMF that is told to stop goes on answering the SMF until its own work for the gNBs is done. Before, each could wait for the other ([ADR-0908](docs/decisions/ADR-0908-the-first-login-of-a-phone-goes-to-the-aaa-server-of-its.md)).
- UPF: when a session at an uplink classifier ended, a packet under way could leave there without being counted. It goes to the anchor UPF now, where it is counted ([ADR-0908](docs/decisions/ADR-0908-the-first-login-of-a-phone-goes-to-the-aaa-server-of-its.md)).
- EAP-AKA': KAUSF is made as TS 33.501 6.1.3.1 says (from the EMSK), and a phone whose counter is ahead of the network's is asked again; the AMF offers EAP-AKA' to phones now ([ADR-0908](docs/decisions/ADR-0908-the-first-login-of-a-phone-goes-to-the-aaa-server-of-its.md)).
- The AMF waits for the threads of its base stations when it stops; before, one could use memory that was already freed (ADR-0896).
- **CHF: ending a charging session no longer waits for Doris** ([ADR-0858](docs/decisions/ADR-0858-the-check-for-missing-cdrs-runs-in-the-background-not.md)). Under load SMS charges were settled too slowly and could be lost. The check for missing CDRs now runs in the background, also after a Doris outage.
- **Throttled bundles with three speeds** ([ADR-0855](docs/decisions/ADR-0855-speed-levels-of-100-10-and-1-mbps-for-throttled-bundles.md)). Customers of such a bundle go to 100, 10 and 1 Mbps as their monthly spending rises.
- **SMS for customers created through an order** ([ADR-0852](docs/decisions/ADR-0852-customer-onboarding-stores-the-sms-subscription.md)). Onboarding now stores the SMS subscription; before, only the test subscribers had one. Their number now leads to them, so they can also receive SMS.
- **2G/3G calls charged over CAP reach the bill**, and bill lines show the rating group, the volume and roaming ([ADR-0853](docs/decisions/ADR-0853-the-final-charging-record-names-the-rating-group-the-volume.md)).
- **N6 and the HSS on the operator screens** ([ADR-0854](docs/decisions/ADR-0854-n6-and-the-hss-on-the-operator-screens.md)). SIM keys stay masked, and saving keeps each subscriber's own key.
- **SMF: roaming-, radio- and UPF-specific prices work with real sessions** ([ADR-0851](docs/decisions/ADR-0851-the-smf-tells-the-chf-the-networks-the-radio-and-the-upf-of.md)). The SMF now tells the CHF the serving and home network, the radio type and the UPF of a session. The new `home_plmns` setting lists the operator's own network and its roaming partners.
- **CHF: each customer pays for the product they bought** ([ADR-0850](docs/decisions/ADR-0850-the-chf-rates-each-customer-from-the-products-they-bought.md)). The CHF charged everybody from the first matching price of the catalogue. With `customer_products.enabled` it uses the customer's own products, then the operator's standard tariff, and a postpaid customer no longer needs a balance. Off by default.
- **CHF: a postpaid bill asks for what was used, not for what was reserved** ([ADR-0849](docs/decisions/ADR-0849-the-final-charging-record-carries-what-the-session-cost-and.md)). The final CDR of a data or voice session carried the whole reservation and no currency; it now carries the amount settled against the balance and its currency, on Nchf and on Diameter Gy/Ro. A session that cost nothing makes no bill line. Records written before this are not corrected.
- **SBI: an exhausted connection pool answers 500 SYSTEM_FAILURE, not 503** ([ADR-0807](docs/decisions/ADR-0807-problemdetails-cause-audit-against-ts-29-500-table-5-2-7-2.md), finding 2).
  TS 29.500 table 5.2.7.2-1 gives SYSTEM_FAILURE the status 500; its 503 causes are for overload
  control. Every NF answered a handler's `PoolExhaustedError` with 503 SYSTEM_FAILURE.
- **CHF: CDRs survive a Doris outage** ([ADR-0829](docs/decisions/ADR-0829-cdrs-survive-a-doris-outage.md)): after a
  Doris restart every CDR was lost until the CHF was restarted. They are now held in memory (new
  `config/chf.json` key `cdr_outage_buffer_rows`, default 200,000) and stored when Doris is back.
- **AMF: a Valkey restart no longer ends the AMF** ([ADR-0827](docs/decisions/ADR-0827-the-amf-survives-losing-its-valkey-connection.md)) when a
  gNB leaves afterwards, and the UEs' downlink NAS COUNT is still saved.
- **NFs recover by themselves after a PostgreSQL restart** ([ADR-0828](docs/decisions/ADR-0828-postgresql-connections-are-opened-again-after-the-server.md)):
  the UDR, CHF and the BSS services answered 500 until they were restarted too.
- **SMF: a session the CHF grants nothing to keeps reporting its usage** ([ADR-0826](docs/decisions/ADR-0826-smf-keeps-reporting-usage-when-the-chf-grants-nothing.md)): the
  SMF stopped asking for usage reports after an Update answered without a grant, so the session was
  never reported to the CHF again, even after the CHF recovered. New `config/smf.json` key `no_grant_report_octets` (default 1,000,000).
- **GUI: Vite 8.3.5 -> 8.3.7** (dev dependency, `gui/web`), for GHSA-p4f5-76q4-ffq7 / CVE-2026-140097 (critical: a network-exposed Vite dev server permits remote code execution; fixed in 8.3.7). Only `npm run dev` with the server exposed was affected; the shipped GUI bundle is static. Vite's own dependencies move with it (rolldown 1.2.14 -> 1.2.19, postcss 8.5.31 -> 8.5.35, an optional wasm32 binding).
- **NFs stop at once on SIGTERM** ([ADR-0822](docs/decisions/ADR-0822-nfs-exit-at-once-instead-of-waiting-for-the-metrics-endpoint.md)): the metrics endpoint held every process for up
  to 2 s at exit. The 18 HSS tests went from 36.4 s to 1.5 s.
- **SEPP: an n32f-terminate for an unknown N32-f context is 404 with no cause** ([ADR-0807](docs/decisions/ADR-0807-problemdetails-cause-audit-against-ts-29-500-table-5-2-7-2.md), finding 1).
  It carried CONTEXT_NOT_FOUND, which TS 29.573 defines only for N32-f, with 403; the N32 Handshake
  API's table 6.1.6.3-1 has no cause for this case.
- **Balance management serves its SBI on the worker pool, not one thread** ([ADR-0808](docs/decisions/ADR-0808-balance-management-serves-its-sbi-on-the-worker-pool-not.md)).
  Every CHF grant calls reserveBalance, and a bare `ioc.run()` made those reserves queue behind
  one thread: the v0.3.3 qualification calibration measured 90.6 CDR/s at 250 UEs and 72.7 at
  350. It now uses `sbi_core::run_multi_threaded` like the NFs; each reserve stays one conditional
  UPDATE on its own pooled connection. The gain is not measured yet. A test now runs the binary
  itself on 4 worker threads: a reserve blocked on one bucket's row lock no longer holds up a
  reserve on another bucket, and 32 parallel reserves on one bucket lose no update.
- **Product catalog serves its SBI on the worker pool** ([ADR-0815](docs/decisions/ADR-0815-product-catalog-subscriber-management-and-roaming.md)).
  Each of its three stores already leases a pooled PostgreSQL connection per call, so its handlers
  now run on `sbi_core::run_multi_threaded` like balance management. No gain is measured, and no
  test runs the binary on several threads.
- **Subscriber management and roaming interconnect serve their SBI on the worker pool** ([ADR-0815](docs/decisions/ADR-0815-product-catalog-subscriber-management-and-roaming.md)).
  Two of the three BSS services ADR-0808 left on one thread now use `sbi_core::run_multi_threaded`
  too. They keep their one locked connection per store, so their database calls stay one at a
  time. No gain is measured, and no test runs these binaries on several threads.
- **UDM: the MAP listener closes only after its accept thread is joined** ([ADR-0805](docs/decisions/ADR-0805-the-udm-s-map-listener-closes-only-after-its-accept-thread.md)).
  The destructor closed the listening SCTP socket while its accept thread was still inside
  `accept()`, a data race on the fd (the pattern TSan reported for the CHF's CAP listener). It now
  wakes the thread with the new `ss7_core::SctpSocket::wake()`, joins it, then closes. A new
  shutdown test runs the UDM with the MAP listener on.

- **Integration tests wait for NF start-up on the sanitizer-scaled deadline** ([ADR-0799](docs/decisions/ADR-0799-integration-tests-wait-for-nf-readiness-on-the-scaled.md)). 57 test files used an unscaled 100 ms x attempts loop; CI kept reporting "never became reachable" under ASan/TSan.
- **AKA resynchronisation MAC-S is checked in constant time** ([ADR-0801](docs/decisions/ADR-0801-aka-resynchronisation-mac-s-checked-with-a-constant-time.md)). `verify_and_decode_auts` used an early-exit compare; it now uses `CRYPTO_memcmp`, as the AUSF does.
- **NSSF: an unappliable JSON Patch on `nssai-availability/{nfId}` answers 400 INVALID_MSG_FORMAT, not 404** ([ADR-0802](docs/decisions/ADR-0802-nssf-an-unappliable-json-patch-on-nssai-availability-nfid.md)).
  A patch that cannot be applied to existing NSSAI availability data (RFC 6902) was answered 404
  RESOURCE_NOT_FOUND, as if the resource were gone. An unknown nfId still answers 404
  RESOURCE_NOT_FOUND (TS 29.531 table 6.2.7.3-1). The subscriptions PATCH has the same
  conflation and is disclosed, not changed.

- **ADRF stops and joins its NRF lifecycle thread before it exits** ([ADR-0774](docs/decisions/ADR-0774-the-adrf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the ADRF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No ADRF crash had been observed.
- **TSCTSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0778](docs/decisions/ADR-0778-the-tsctsf-stops-and-joins-its-nrf-lifecycle-thread-before.md)).
  The same change as the UDR's (ADR-0757), for the TSCTSF: a `std::jthread` whose registration
  retries and heartbeats end on a stop request (it has no NRF probe loop). No TSCTSF crash had been
  observed.
- **LMF stops and joins its NRF lifecycle thread before it exits** ([ADR-0777](docs/decisions/ADR-0777-the-lmf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the LMF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No LMF crash had been observed.
- **GMLC stops and joins its NRF lifecycle thread before it exits** ([ADR-0776](docs/decisions/ADR-0776-the-gmlc-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the GMLC: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No GMLC crash had been observed.
- **DCCF stops and joins its NRF lifecycle thread before it exits** ([ADR-0775](docs/decisions/ADR-0775-the-dccf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the DCCF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No DCCF crash had been observed.
- **UDSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0773](docs/decisions/ADR-0773-the-udsf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the UDSF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No UDSF crash had been observed.
- **NEF stops and joins its NRF lifecycle thread before it exits** ([ADR-0772](docs/decisions/ADR-0772-the-nef-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the NEF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No NEF crash had been observed.
- **SMSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0771](docs/decisions/ADR-0771-the-smsf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the SMSF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No SMSF crash had been observed.
- **NSACF stops and joins its NRF lifecycle thread before it exits** ([ADR-0770](docs/decisions/ADR-0770-the-nsacf-stops-and-joins-its-nrf-lifecycle-thread-before.md)).
  The same change as the UDR's (ADR-0757), for the NSACF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No NSACF crash had been observed.
- **UDM stops and joins its NRF lifecycle thread before it exits** ([ADR-0769](docs/decisions/ADR-0769-the-udm-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the UDM: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No UDM crash had been observed.
- **PCF stops and joins its NRF lifecycle thread before it exits** ([ADR-0768](docs/decisions/ADR-0768-the-pcf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the PCF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No PCF crash had been observed.
- **AUSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0767](docs/decisions/ADR-0767-the-ausf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the AUSF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No AUSF crash had been observed.
- **5G-EIR stops and joins its NRF lifecycle thread before it exits** ([ADR-0766](docs/decisions/ADR-0766-the-5g-eir-stops-and-joins-its-nrf-lifecycle-thread-before.md)).
  The same change as the UDR's (ADR-0757), for the 5G-EIR: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No 5G-EIR crash had been observed.
- **BSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0765](docs/decisions/ADR-0765-the-bsf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the BSF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No BSF crash had been observed.
- **NSSF stops and joins its NRF lifecycle thread before it exits** ([ADR-0764](docs/decisions/ADR-0764-the-nssf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the NSSF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No NSSF crash had been observed.
  23 NFs still detach theirs.
- HSS, increment 1 (ADR-0796): a new NF, `nfs/hss`, serving the TS 29.563 UDM-HSS interworking
  services Nhss_UEAU (GenerateAV: 5G HE AKA and EAP-AKA' vectors, SQN resynchronisation),
  Nhss_SDM (UE context in PGW data, subscriptions), Nhss_UECM (DeregisterSN, IMEIUpdate,
  RoamingStatusUpdate), Nhss_EE and Nhss_PP, registered with the NRF with `hssInfo`. Subscriber
  data is seeded from `config/hss.json` into memory; no S6a/Diameter; EE monitoring is refused 501
  (no MME). Docker image, compose entry and Helm chart.
- HSS for IMS (ADR-0819): `nfs/hss` also serves TS 29.562 to the CSCFs. Nhss_imsUECM authorizes a
  registration, stores the S-CSCF and its restoration information, and tells an S-CSCF that was
  replaced; Nhss_imsUEAU gives IMS AKA vectors; Nhss_imsSDM gives the profile, filter criteria and
  charging information, and notifies registration changes. Several devices and registration sets per
  subscription. Registration state is in memory; SIP Digest and wildcarded identities are not built.

## [0.3.3] - 2026-12-13

A patch release on v0.3.2, targeting 3GPP Release 19 (5G-Advanced). Its main fix is the SMF's PFCP
sequence number (ADR-0758), which wrapped wrongly after 2^24 requests and stopped the v0.3.1
qualification run's charging at 16,777,214 PFCP requests. The UPF's counter gets the same fix
(ADR-0759), and the UDR no longer crashes in OpenSSL at shutdown (ADR-0757). The commit hook and
CI now reject every AI tool's co-author trailer (ADR-0760). It also carries the first v0.4.0 work:
nightly line coverage with PFCP and GTP-U fuzzing (ADR-0761), versioned schema migrations with a
tested backup/restore (ADR-0762), and the NSSF chart's replica count, run with two replicas in a
kind cluster (ADR-0763). The qualification run of v0.3.2 with the SMF fix had not yet crossed 2^24
PFCP requests when this version was set.

### Added

- **Nightly line coverage, and PFCP and GTP-U fuzzing** ([ADR-0761](docs/decisions/ADR-0761-nightly-line-coverage-and-pfcp-and-gtp-u-fuzzing-v0-4-0.md)).
  `coverage-nightly.yml` dispatches ci.yml with a gcov/gcovr coverage leg (report artifact, 30
  days), and the fuzz nightly gains `fuzz_pfcp` and `fuzz_gtpu`. No coverage figure is measured yet.

- **Versioned schema migrations and a tested backup/restore for PostgreSQL** ([ADR-0762](docs/decisions/ADR-0762-versioned-schema-migrations-and-a-tested-backup-and-restore.md)).
  `scripts/db/migrate.py` (`status`, `up`, `baseline`) applies the migrations listed in
  `deploy/db/migrations.json` for the udr, adrf and charging stores and records them in
  `schema_migrations`. The procedure is in `docs/operations/schema-migrations-and-backup.md`, with
  one measured dump and restore. Not wired into compose or Helm start-up yet.

- **NSSF runs with two replicas in Kubernetes** ([ADR-0763](docs/decisions/ADR-0763-two-nssf-replicas-in-a-kind-cluster-the-first-kubernetes.md)).
  The NSSF chart takes `replicaCount` (default 1). In a kind cluster, two NSSF pods registered with
  the NRF and were both discovered, and 45 of 45 NSSelection requests succeeded while one pod was
  deleted. The deleted pod stays discoverable for about 35 s, because the NSSF does not deregister
  on shutdown.

### Changed

- **Commit hook and CI reject every AI tool's co-author trailer** ([ADR-0760](docs/decisions/ADR-0760-reject-every-ai-tool-s-co-author-trailer-not-only-claude-s.md)).
  `.githooks/commit-msg` and the `attribution-check` job now reject Codex, OpenAI, ChatGPT, Copilot
  and Gemini co-author and "Generated with" lines as well as Claude's.

### Fixed

- **SMF stops and joins its NRF lifecycle thread before it exits** ([ADR-0788](docs/decisions/ADR-0788-the-smf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the SMF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No SMF crash had been observed.
- **The NRF stops and joins its heartbeat-expiry sweeper before it exits** ([ADR-0787](docs/decisions/ADR-0787-the-nrf-stops-and-joins-its-heartbeat-expiry-sweeper-before.md)).
  It was a detached thread that could be inside OpenSSL during exit; its wait now ends on shutdown.
  The sweep interval is configuration: `heartbeat_sweep_interval_seconds` (default 5).
- **AMF stops and joins its NRF lifecycle thread before it exits** ([ADR-0785](docs/decisions/ADR-0785-the-amf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the AMF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No AMF crash had been observed.
- **UPF stops and joins its NRF lifecycle thread before it exits** ([ADR-0784](docs/decisions/ADR-0784-the-upf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the UPF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No UPF crash had been observed.
- **SCP stops and joins its NRF lifecycle thread before it exits** ([ADR-0783](docs/decisions/ADR-0783-the-scp-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the SCP: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No SCP crash had been observed.
- **AAnF stops and joins its NRF lifecycle thread before it exits** ([ADR-0780](docs/decisions/ADR-0780-the-aanf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the AAnF: a `std::jthread` whose registration
  retries and heartbeats end on a stop request. No AAnF crash had been observed.
- **A spawned NF that ignores SIGTERM fails the test instead of hanging it** ([ADR-0779](docs/decisions/ADR-0779-a-spawned-nf-that-ignores-sigterm-fails-the-test-instead-of.md)).
  The integration tests' `SpawnedProcess` teardown waited without a bound after SIGTERM; a shutdown
  regression hung a run for 540 s (ADR-0778). It now SIGKILLs the child after 10 s (scaled for
  sanitizer builds) and fails the test, naming the pid.
- **LI MDF2 and MDF3 exit promptly on SIGTERM** ([ADR-0792](docs/decisions/ADR-0792-the-li-mdf2-and-mdf3-keepalive-wait-ends-on-shutdown-so.md)). Their
  keepalive thread slept 10 s between ticks and was joined at exit, so shutdown waited up to 10 s;
  the wait now ends on the shutdown request. The 10 s tick is unchanged while running.
- **MFAF stops and joins its NRF lifecycle thread before it exits** ([ADR-0781](docs/decisions/ADR-0781-the-mfaf-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  The same change as the UDR's (ADR-0757), for the MFAF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No MFAF crash had been observed.
- **NWDAF stops and joins its NRF lifecycle thread before it exits** ([ADR-0782](docs/decisions/ADR-0782-the-nwdaf-stops-and-joins-its-nrf-lifecycle-thread-before.md)).
  The same change as the UDR's (ADR-0757), for the NWDAF: a `std::jthread` whose NRF probe loop,
  registration retries and heartbeats end on a stop request. No NWDAF crash had been observed.
- **The CHF stops and joins its NRF lifecycle, catalog snapshot refresh and CDR retention threads
  before it exits** ([ADR-0786](docs/decisions/ADR-0786-the-chf-stops-and-joins-its-nrf-lifecycle-catalog-snapshot.md)). They were detached and never ended; their
  waits now end on shutdown. The ADR-0353 CDR flush still runs first.
- **The SMF handles Downlink Data Reports on a bounded queue joined at exit** ([ADR-0789](docs/decisions/ADR-0789-the-smf-handles-downlink-data-reports-on-a-bounded-joined.md)),
  not a detached thread per report that could outlive `main()`'s objects after SIGTERM. New keys
  `dl_report_workers` (16) and `dl_report_queue_bound` (1024); a full queue logs, counts
  (`smf_dl_data_reports_dropped_total`) and drops the report; on stop, queued reports are dropped and
  the one in flight finishes.

- **UDR no longer crashes at SIGTERM in OpenSSL** ([ADR-0757](docs/decisions/ADR-0757-the-udr-stops-and-joins-its-nrf-lifecycle-thread-before-it.md)).
  Its NRF lifecycle thread was detached, so it could still be in a TLS handshake when the exit
  handlers cleaned up OpenSSL (found by the v0.3.2 ASan run). It is now a `std::jthread` that is
  stopped and joined before `main()` returns; `libs/sbi-core` gained a stop-aware
  `run_heartbeats` and `sleep_unless_stopped`. Shutdown may wait for one in-flight NRF request.
  The other 24 NFs still detach theirs.

- **SMF PFCP sequence number wraps within its 3 octets** ([ADR-0758](docs/decisions/ADR-0758-the-smf-s-pfcp-sequence-number-wraps-within-its-three-octets.md)).
  It was a 32-bit counter that the header cut to 24 bits; after 2^24 PFCP requests no response
  matched and every Session Modification timed out -- the cause of the v0.3.1 qualification run's
  drop from 176 to 10.6 CDR/s after 16,777,214 requests. It now wraps 1..0xFFFFFF (TS 29.244
  7.2.2), and a response is kept only while its request is waiting for it. The UPF's own counter
  wraps the same way (ADR-0759, below).

- **UPF PFCP sequence number wraps within its 3 octets** ([ADR-0759](docs/decisions/ADR-0759-the-upf-s-pfcp-sequence-number-wraps-within-its-three-octets.md)).
  The Sx Session Report Request's Sequence Number was a 32-bit counter that the header cut to 24
  bits. It now wraps 1..0xFFFFFF, as the SMF's does (ADR-0758). The UPF does not match Session
  Report Responses yet, so this changed no observed behaviour; it removes a latent mismatch.

## [0.3.2] - 2026-12-11

A patch release on v0.3.1, targeting 3GPP Release 19 (5G-Advanced). It carries the fixes found by
the v0.3.0 and v0.3.1 qualification runs (ADR-0744) -- CHF rating, the SMF's N40 DNN and S-NSSAI,
the AMF's registration update and user-plane re-activation -- and the NWDAF's UE_COMMUNICATION
statistics. The AMF's user-plane re-activation (ADR-0755) is not yet verified with UERANSIM; the
v0.3.2 qualification run is to measure it.

### Added

- **NWDAF: UE_COMMUNICATION statistics for one SUPI** ([ADR-0756](docs/decisions/ADR-0756-nwdaf-ue-communication-statistics-from-the-upf-usage.md)), TS 23.288 6.7.3, on
  Nnwdaf_AnalyticsInfo and Nnwdaf_EventsSubscription. A subscription makes the NWDAF subscribe at
  the SMF (Nsmf_EventExposure UPF_EVENT, ADR-0662) for the UPF's per-session usage reports
  (ADR-0661), which the UPF sends to the NWDAF directly. A communication is a run of reports whose
  volume grew; per DNN and S-NSSAI, the NWDAF reports the average and variance of start time,
  duration and UL/DL volume, and whether the UE communicates periodically. Statistics only: no
  predictions, no UE groups, no per-application analytics (appIds are refused), and start and stop
  are known to the reporting period (10 s) only.

### Fixed

- **SMF sends the PDU session's DNN and S-NSSAI to the CHF on N40** ([ADR-0753](docs/decisions/ADR-0753-smf-sends-the-pdu-session-s-dnn-and-s-nssai-to-the-chf-on.md)).
  `pDUSessionChargingInformation` was left unset, so DNN- and slice-scoped prices never matched;
  found by the v0.3.0 qualification run.
- **CHF rates every price of an offering, not only the first** ([ADR-0752](docs/decisions/ADR-0752-chf-rates-every-price-of-an-offering-not-only-the-first.md)). An
  offering with separate prices per rating group (the voice kit's RG 1 data + RG 2 voice offering)
  never rated its second rating group; found by the v0.3.0 qualification run. First match in
  catalogue order is unchanged.
- **AMF answers the mobility and periodic registration update**
  ([ADR-0754](docs/decisions/ADR-0754-amf-mobility-and-periodic-registration-update-and-the-tai.md)).
  After a radio link failure, or on entering a TAI outside its (empty) TAI list, a UE sends a
  REGISTRATION REQUEST with its 5G-GUTI (TS 24.501 5.5.1.3.2); the AMF ignored it, so the UE never
  recovered -- the cause of the dead UEs in the v0.3.x qualification run (not a missing Service
  Request, as the v0.3.1 notes said). It is now accepted with a new 5G-GUTI and a TAI list, or
  rejected with cause #9; both Registration Accepts carry a TAI list, and the downlink NAS COUNT
  survives a reconnect. The UE's PDU sessions are not yet re-activated on the new connection.
- **AMF re-activates the user plane of a UE that reconnects**
  ([ADR-0755](docs/decisions/ADR-0755-amf-re-activates-the-user-plane-on-a-service-request-and-a.md)).
  On an AN release the AMF now tells the SMF the user plane is DEACTIVATED (TS 23.502 4.2.6); on a
  SERVICE REQUEST or a registration update it asks for ACTIVATING and sends the SMF's N2 SM
  information with the Accept in one INITIAL CONTEXT SETUP REQUEST (4.2.3.2). The SERVICE
  REQUEST's Uplink data status is now read from the deciphered NAS message container (TS 24.501
  4.4.6), and the SERVICE ACCEPT carries the PDU session reactivation result. Not yet verified with
  UERANSIM.

## [0.3.1] - 2026-12-06

A patch release on v0.3.0. Its AMF is the tree the v0.3.0 qualification run (ADR-0744) is
measuring: that run, started on 2026-12-06, was built from v0.3.0 plus a local merge of the
ADR-0666 fix, and `nfs/` and `libs/` of v0.3.1 are identical to that build's source. The fix passed
CI in run 47663692348 (build, ASan/UBSan, TSan). Its results are added to these notes and the
README when the run is frozen.

### Fixed

- **AMF keeps one UE state per RAN-UE-NGAP-ID on a gNB association**
  ([ADR-0666](docs/decisions/ADR-0666-amf-keeps-one-ue-state-per-ran-ue-ngap-id-on-a-gnb.md), #152).
  In v0.3.0 only the first UE on a gNB association could register; a second UE's authentication
  reply reached the first UE's state and was ignored. The per-UE state keeps the v0.3.0 voice
  changes: further PDU sessions while registered (ADR-0749) and the PDU Session Resource Modify
  Response, which is now routed to its own UE.

### Changed

- **CI:** self-hosted `build` and `lint` use 8 compile jobs on runners with 28 GiB or more
  ([ADR-0748](docs/decisions/ADR-0748-self-hosted-ci-build-and-lint-use-8-jobs-on-runners-with-28.md)).

### Known limitations (found by the v0.3.0 qualification run, unchanged in v0.3.1)

- The SMF sends no `pDUSessionChargingInformation` on N40, so DNN- and slice-scoped prices never
  match (fix: ADR-0753, after v0.3.1).
- The CHF consults only an offering's first price, so the voice kit's RG 2 price never rates (fix:
  ADR-0752, after v0.3.1); a single price with `ratingGroup` `[1, 2]` (ADR-0309) works.
- The CHF rates against the first matching offering in the catalogue, not the subscriber's own
  product.
- The build has one network slice (multi-slice qualification:
  [ADR-0751](docs/decisions/ADR-0751-release-qualification-runs-exercise-more-than-one-network.md)).
- **Corrected 2026-12-07:** these notes first said "The AMF does not implement Service Request".
  That was wrong. The AMF has handled SERVICE REQUEST since
  [ADR-0656](docs/decisions/ADR-0656-amf-paging-and-the-network-triggered-service-request-ngap.md).
  The run's dead UEs had two other causes, both fixed on main after v0.3.1 and not yet verified
  with UERANSIM:
  - The AMF ignored the GUTI-based mobility registration update a UE sends after a radio link
    failure, and sent no TAI list
    ([ADR-0754](docs/decisions/ADR-0754-amf-mobility-and-periodic-registration-update-and-the-tai.md),
    #159).
  - The AMF never re-activated the user plane when a UE reconnected
    ([ADR-0755](docs/decisions/ADR-0755-amf-re-activates-the-user-plane-on-a-service-request-and-a.md),
    #161).
- TMF620 has no PATCH and TMF654 no POST /bucket.

## [0.3.0] - 2026-12-06

The third tagged release. It records the work since v0.2.0 (2026-11-30 to 2026-12-06) on the v0.3.0
plan of
[ADR-0572](docs/decisions/ADR-0572-release-plan-for-v0-2-0-and-v0-3-0-ordered-execution-of-the.md).
It targets 3GPP Release 19. Its CI is the v0.3.0 voice release train (run 47619567437: build,
ASan/UBSan and TSan green), whose tree `main` equals exactly.

Highlights:

- **Voice over an IMS PDU session, charged per rating group**
  ([ADR-0745](docs/decisions/ADR-0745-voice-over-an-ims-pdu-session-charged-per-rating-group.md)).
  The PCF returns PCC rules per DNN from configuration; the SMF installs the voice rule as its own
  QoS flow with SDF PDRs, QER and URR; the UPF classifies by SDF filter and reports each flow under
  its own URR, so the CHF charges voice and data on separate rating groups. Per-call voice (phase 2):
  an N5 AF session makes the PCF push a PCC rule and the SMF runs a network-requested PDU session
  modification through the AMF and the gNB.
- **NWDAF analytics:** SLICE_LOAD_LEVEL, NETWORK_PERFORMANCE (number of UEs), UE_MOBILITY,
  QOS_SUSTAINABILITY and USER_DATA_CONGESTION statistics are new, the last two from a **simulated**
  OAM performance-data source (`simulators/oam-pm`).
- **Paging and the network triggered service request** (AMF and SMF parts), PDU session types IPv6
  and IPv4v6 in the control plane, the UPF's TS 28.552 measurements and USER_DATA_USAGE_MEASURES.
- **End-to-end fixes found with UERANSIM:** standard Aligned PER for the N2 SM transfers, the
  Registration Accept in Initial Context Setup, further PDU sessions while registered, UPF maps for
  262,144 sessions, and the CDR pipeline (no false sequence gaps, batch INSERT outside the writer
  lock).

Not in this release, or not measured (disclosed):

- Uplink octets of a call added mid-session (phase 2) are charged on the session's rating group,
  not the voice one, until Traffic Endpoints
  ([ADR-0750](docs/decisions/ADR-0750-voice-phase-2-n4-modification-installs-only-the-downlink.md)).
  The SDF QER's MBR is not enforced; SDF classification is IPv4 only. Voice media in the test kit
  is RTP-like and simulated, with no SIP/IMS signalling.
- The patched UERANSIM (public AGPL-3.0 fork,
  [ADR-0747](docs/decisions/ADR-0747-ueransim-is-patched-in-a-public-agpl-3-0-fork-for-network.md))
  does no uplink QFI marking.
- The remaining R19 NWDAF analytics IDs, LI CC-POI from the UPF datapath and TMF664 are not in this
  release. WLAN_PERFORMANCE and RED_TRANS_EXP need features that are not built.
- No end-to-end user-plane round trip (UE ping through the UPF) has been measured. The release's
  UERANSIM qualification run builds from the tag, as
  [ADR-0744](docs/decisions/ADR-0744-every-release-is-qualified-by-a-10m-cdr-ueransim-end-to-end.md)
  requires (this one targets 15M CDRs and 200,000 customers, voice included); its measured results
  are added to these notes and to the README section "End-to-end scale test — every release" when it
  is frozen. Until then, nothing in these notes is a v0.3.0 scale measurement.

### Added

- Voice test kit (ADR-0745 phase 1): a second UERANSIM PDU session on DNN `ims` (`simulators/ransim/config/ue.yaml`) and its SMF pool 10.46.0.0/16; `tools/voice-rtp/rtp_voice.py`, RTP-like media (12-octet RTP header, 160-octet PCMU-silence payload every 20 ms to port 5004; simulated, no SIP/IMS signalling) with an echoing N6-side sink; `scripts/e2e-voice/seed-voice-data-offering.sh`, a LAB offering pricing RG 1 data and RG 2 voice media by volume plus large per-SUPI balances; `scripts/e2e-voice/pilot.sh`, N UEs with data and voice, then CDRs per rating group.
- RAN simulator: UERANSIM is now fetched from the project's public AGPL-3.0 fork
  (github.com/core5gaBssOss/UERANSIM, v3.3.0 plus a patch). Its gNB answers PDU Session Resource
  Modify and its UE accepts a network-requested PDU Session Modification Command, so voice phase 2
  can be exercised over the air interface. Built, not yet run against the core; uplink QFI marking
  is not done. A `vendor/UERANSIM` built from upstream must be deleted and re-fetched
  ([ADR-0747](docs/decisions/ADR-0747-ueransim-is-patched-in-a-public-agpl-3-0-fork-for-network.md)).
- Voice phase 2, per-call QoS: an N5 AF session (Npcf_PolicyAuthorization) makes the PCF
  build a PCC rule per media component from operator templates (`media_component_policies`
  in `config/pcf.json`) and push it to the SMF. The SMF runs a network-requested PDU session
  modification (TS 23.502 4.3.3.2): the PDU SESSION MODIFICATION COMMAND and the PDU Session
  Resource Modify Request Transfer through the AMF, the NGAP PDU SESSION RESOURCE MODIFY
  REQUEST/RESPONSE, then the N4 SDF PDRs, QER and URR for the QoS flows the gNB accepted.
  Stock UERANSIM does not handle the modification; the patch plan waits for a decision
  ([ADR-0745](docs/decisions/ADR-0745-voice-over-an-ims-pdu-session-charged-per-rating-group.md)).
- CI: the self-hosted `build` and `lint` jobs use 8 compile jobs on runners with 28 GiB or more;
  `sanitize` stays at 4 (ADR-0748).
- CI: one machine can run several jobs at once (ADR-0746). The Test steps run ctest in a container
  on the job's own Docker network (`scripts/ci/run-in-job-network.sh`): a private loopback for the
  NFs the tests spawn, and loopback forwarders (`scripts/ci/loopback_forward.py`) to the service
  containers, which no longer publish host ports. Writers of the shared caches take a flock.
- pfcp-core: the SDF Filter IE (TS 29.244 8.2.5) and a parser and matcher for its Flow Description
  (an RFC 6733 IPFilterRule), so a PDR can detect one service data flow such as a voice media
  flow. The first part of voice over an IMS PDU session; forms outside the 3GPP subset are refused
  ([ADR-0745](docs/decisions/ADR-0745-voice-over-an-ims-pdu-session-charged-per-rating-group.md)).
- UPF: service data flow PDRs inside a session (the voice media PDR next to the default PDR). Every
  Create PDR/URR/QER is decoded; PDRs with the same CHOOSE ID share the session's F-TEID (TS 29.244
  8.2.3); packets are classified by PDR precedence against the SDF filters; each SDF URR is counted
  and reported (threshold, quota, deletion) under its own URR ID, and matched downlink G-PDUs carry
  the SDF QER's QFI; a closed SDF QER gate drops that flow's packets uncounted (the SMF's fail-closed
  rule when the CHF granted no units). IPv4 only; the SDF QER's MBR is not enforced
  ([ADR-0745](docs/decisions/ADR-0745-voice-over-an-ims-pdu-session-charged-per-rating-group.md)).
- PCF: PCC rules per DNN from configuration (`dnn_policy_decisions` in `config/pcf.json`). An SM
  policy for DNN `ims` carries the voice media rule, its 5QI 1 QoS decision and its own rating
  group (2), in the TS 29.512 shapes. A bad entry stops the PCF at startup (ADR-0745).
- SMF: PCC rules with service data flows are installed (ADR-0745). For the IMS voice rule the SMF
  adds a second QoS flow (5QI 1, GBR) to the NAS Accept and the N2 PDU Session Resource Setup;
  on N4 an uplink and a downlink PDR with the SDF filters, a QER, and a URR for the rule's rating
  group, all on the session's one N3 tunnel (F-TEID CHOOSE ID). The CHF Create asks for units per
  rating group; usage reports and the final Release are charged to the URR's own rating group. An
  online flow the CHF gave no units has its gate closed rather than pass uncounted.
- Every release is now qualified by a UERANSIM end-to-end run: 100,000 provisioned subscribers and
  10M CDRs. The first run reached 10,008,711 CDRs with 0 sequence gaps, at about 285 CDR/s on one
  laptop. The README has the measured results and what they do not show
  ([ADR-0744](docs/decisions/ADR-0744-every-release-is-qualified-by-a-10m-cdr-ueransim-end-to-end.md)).
- UPF: Nupf_EventExposure USER_DATA_USAGE_MEASURES. A subscription naming the session by
  `ueIpAddress` gets one-time or periodic NotificationData with the URR's total, uplink and
  downlink volumes (and the 201 `reportList` for `immediateFlag`); what the UPF cannot measure is
  refused 400 OPTIONAL_IE_INCORRECT. The UPF input of NWDAF UE Communication analytics. A session
  without a URR has nothing to report
  ([ADR-0661](docs/decisions/ADR-0661-upf-user-data-usage-measures-event-exposure-from-the-urr.md)).
- SMF: its part of the network triggered service request for downlink data (TS 23.502 4.2.3.3,
  4.2.6, 4.2.3.2). UpdateSMContext `upCnxState` DEACTIVATED turns downlink buffering on at the UPF
  (Update FAR, BUFF+NOCP); a PFCP Downlink Data Report leads to an N1N2MessageTransfer with the N2
  SM information; an unreachable UE or an N1N2TransferFailure notification discards the buffer
  (Apply Action DROP); ACTIVATING returns the N2 SM information. No UPF sends a Downlink Data
  Report yet and the AMF does not send DEACTIVATED/ACTIVATING, so it runs only in a test with a
  scripted UPF ([ADR-0660](docs/decisions/ADR-0660-smf-downlink-data-paging-trigger-buffering-on-at-an-release.md)).
- A **simulated** OAM performance-data source for the NWDAF (`simulators/oam-pm`, ADR-0740). It
  serves TS 28.550 measurement jobs and TS 28.532 file data reporting (subscriptions, notifyFileReady,
  file listing and HTTPS download), generated from the R19 SA5 YAML into the new `libs/sa5-generated`.
  The values are TS 28.552 NG-RAN UE throughput and air-interface delay and GTP delays, generated from
  `config/oam-pm.json`, not measured. The PM file is project-defined JSON, not the TS 28.550 format.
- SMF: Nsmf_EventExposure delivers PDU_SES_EST and PDU_SES_REL, and relays a UPF_EVENT
  subscription for a SUPI to the Nupf_EventExposure of each of its sessions' UPFs (found through the
  NRF), so the UPF notifies the consumer directly (TS 23.502 4.15.4.5.2); withdrawn at release and
  unsubscription. The SMF part of NWDAF UE Communication analytics. One SUPI per UPF_EVENT
  subscription; no any-UE, group target or UPF relocation
  ([ADR-0662](docs/decisions/ADR-0662-smf-nsmf-eventexposure-pdu-ses-est-pdu-ses-rel-delivery-and.md)).
- NWDAF: data collection from OAM (TS 23.288 6.2.3.2, ADR-0741). The NWDAF subscribes to TS 28.532
  file data reporting, creates its configured TS 28.550 measurement jobs, fetches each notified file
  from the configured OAM only, and stores one record per cell or N3 endpoint, measurement and period
  in the `oam_pm` collection timeline. Today the OAM is the simulated source, and every record says
  so.
- NWDAF: QOS_SUSTAINABILITY statistics (TS 23.288 6.9, ADR-0742) on Nnwdaf_EventsSubscription. For
  each granularity period and requested RAN UE throughput threshold (`ranUeThrouThds`), optionally
  per S-NSSAI or 5QI, it reports the NR cells whose collected throughput was below it. The input is
  the simulated OAM data; retainability and end-to-end delay thresholds are not computed.
- NWDAF: USER_DATA_CONGESTION statistics (TS 23.288 6.8, ADR-0743) on Nnwdaf_AnalyticsInfo and
  Nnwdaf_EventsSubscription: a user-plane congestion level per cell and granularity period
  (optionally per S-NSSAI), from the collected cell throughput. The level comes from operator-
  configured throughput bands, because TS 29.520 gives `congLevel` no scale. The input is the
  simulated OAM data.
- NWDAF: NETWORK_PERFORMANCE number of UEs (TS 23.288 6.6). The average number of UEs in each TA of
  the Area of Interest over the target period is computed from the same AMF location reports
  UE_MOBILITY collects, as TS 29.520 `nwPerfs` (NUM_OF_UE). The gNB, session and handover types
  need OAM data and are not done
  ([ADR-0653](docs/decisions/ADR-0653-nwdaf-network-performance-number-of-ues-per-ta-from-the-amf.md)).
- AMF: paging and the AMF part of the network triggered service request (TS 23.502 4.2.3.3). An
  N1N2MessageTransfer for a CM-IDLE UE is answered 202 ATTEMPTING_TO_REACH_UE with a Location
  header, the N1/N2 information is stored and an NGAP PAGING goes to the connected gNBs; the UE's
  Service Request gets the stored information, and T3513 expiry sends N1N2MsgTxfrFailureNotification
  UE_NOT_RESPONDING. The SMF/UPF downlink-data trigger is not built and no end-to-end paging run
  has been done ([ADR-0656](docs/decisions/ADR-0656-amf-paging-and-the-network-triggered-service-request-ngap.md)).
- PFCP: the whole TS 29.244 8.2.62 UE IP Address IE (IPv6 address, IPv4v6, IPv6 Prefix Delegation
  Bits and Prefix Length, the CHOOSE flags) in `libs/pfcp-core`, with the clause's flag rules
  enforced. The SMF and UPF do not use it yet
  ([ADR-0657](docs/decisions/ADR-0657-pfcp-ue-ip-address-ie-in-full-ipv6-address-ipv4v6-and-the.md)).
- NWDAF: UE_MOBILITY analytics for one SUPI (TS 23.288 6.7.2). The AMF's LOCATION_REPORT
  notifications are collected through the DCCF, and each stay in a TAI + NR cell becomes a time
  slot in TS 29.520 `ueMobs`, over Nnwdaf_AnalyticsInfo and Nnwdaf_EventsSubscription. Statistics
  only; groups, predictions and the AOI filters are not done yet
  ([ADR-0652](docs/decisions/ADR-0652-nwdaf-ue-mobility-statistics-for-one-supi-from-the-amf-s.md)).
- UPF: TS 28.552 measurements as metrics. GTP data packets and octets on N3 in each direction
  (GTP.InDataPktN3UPF, GTP.OutDataPktN3UPF, GTP.InDataOctN3UPF, GTP.OutDataOctN3UPF), N6 octets in
  each direction (the input of IP.N6IncLinkUsage / IP.N6OutLinkUsage) and SM.N4SessionEstabReq. No
  throughput figure is claimed yet
  ([ADR-0654](docs/decisions/ADR-0654-upf-ts-28-552-n3-n6-and-n4-measurements-from-the-datapath.md)).
- SMF: PDU session types IPv6 and IPv4v6 in the control plane. The requested type is decoded from
  the NAS request and selected on the DNN's pools (with cause #50/#51 when narrowed), a /64 is
  allocated from the optional `ue_ipv6_prefix_pools`, and the Accept and the PCF carry the selected
  type and addresses. Off until a DNN has an IPv6 prefix pool; Router Advertisement and the UPF
  IPv6 path are not done yet
  ([ADR-0655](docs/decisions/ADR-0655-smf-pdu-session-types-ipv6-and-ipv4v6-type-selection-64.md)).
- AMF: Namf_EventExposure_Notify. Subscribers of REGISTRATION_STATE_REPORT and LOCATION_REPORT
  are notified at registration, UE-originated deregistration, path switch and handover, with the
  NR TAI and cell (TS 23.502 4.15.4.2, TS 29.518 5.3.2.4). This is the AMF input of NWDAF UE
  mobility analytics. groupId targets, PERIODIC and the other event types are not done yet
  ([ADR-0651](docs/decisions/ADR-0651-amf-namf-eventexposure-notify-registration-deregistration.md)).
- NWDAF: SLICE_LOAD_LEVEL analytics (TS 23.288 6.3). The NSACF's per-slice counts of registered
  UEs and established PDU sessions are collected through the DCCF; the load level is the mean
  percentage of the slice's configured quota, exposed over Nnwdaf_AnalyticsInfo and
  Nnwdaf_EventsSubscription (with `loadLevelThreshold`). Statistics only; off until
  `data_collection.slice_quotas` is configured
  ([ADR-0649](docs/decisions/ADR-0649-nwdaf-slice-load-level-analytics-from-the-nsacf-slice.md)).
- Lab N6 for the UPF: the container routes the UE pool to `upf-tun0`, forwards IP and source-NATs
  on egress (`deploy/docker/upf-entrypoint.sh`, `UPF_N6_UE_POOL`), so a UE's traffic can leave and
  return. The end-to-end ping is not measured yet
  ([ADR-0650](docs/decisions/ADR-0650-lab-n6-for-the-upf-ue-pool-routed-to-upf-tun0-ip-forwarding.md)).

### Fixed

- AMF: a UE already holding a PDU session can establish another one (TS 24.501 5.4.5.2.3), so the
  IMS session of the voice pilot comes up next to the internet session; uplink NAS messages are
  checked against the COUNT estimated from their sequence number (TS 24.501 4.4.3.1), so one
  unprocessed uplink message no longer breaks every later one (ADR-0749).
- SMF: a voice call added to a running session (ADR-0745 phase 2) is installed on the UPF again; the
  N4 modification carries only the downlink SDF PDR, QER and URR, because the UPF rejects a
  CP-provided F-TEID (TS 29.244 5.5.1). Uplink voice of such a call is rated on the session's rating
  group until Traffic Endpoints (ADR-0750).
- UPF: the XDP datapath holds 262,144 sessions instead of 64, so beyond 64 UEs sessions are
  measured and charged again; its packet and usage-report ring buffers are larger. A packet that
  crosses both the Volume Threshold and the Volume Quota now produces one usage report, not a
  second near-empty one
  ([ADR-0669](docs/decisions/ADR-0669-upf-xdp-datapath-holds-262144-sessions-and-a-quota-report.md)).
- SBI: `SBI_WORKER_THREADS` sets the size of every NF's SBI handler thread pool (default unchanged:
  one per core). The CHF's handlers wait on outbound calls, so under load it needs more threads than
  cores ([ADR-0670](docs/decisions/ADR-0670-sbi-worker-threads-sizes-the-sbi-handler-thread-pool.md)).
- CHF: with CDR batching on, a batch INSERT into Doris no longer blocks every other CDR write; and a
  Doris INSERT that loads fewer rows than were sent is now logged instead of silently losing CDRs. CHF requests never wait for a Doris INSERT any more: full batches go to the flusher thread
  ([ADR-0672](docs/decisions/ADR-0672-chf-batch-cdr-insert-runs-outside-the-writer-lock-a-short.md)).
- Product catalog: a `prodSpecCharValueUse` without `id` is accepted, as TMF620 v4.1.0 allows
  (no required properties on that schema); before, the catalog rejected TMF620-valid offerings
  ([ADR-0671](docs/decisions/ADR-0671-tmf620-productspecificationcharacteristicvalueuse-id-is.md)).
- CI: two runners on one machine no longer rebuild each other's asn1c. The setup scripts build into
  the canonical shared `build-tools` path under a `flock`; before, each runner saw the other's build
  as foreign and deleted it, sometimes mid-build ([ADR-0664](docs/decisions/ADR-0664-asn1c-setup-builds-into-the-canonical-shared-build-tools.md)).
- sbi-core: the HTTP/2 server kept starting a second TLS read while one was pending whenever a
  worker-pool handler submitted its response, which corrupted the TLS stream and dropped the
  connection with all its in-flight streams (about every hundred requests at 8 concurrent
  streams). At most one read is now outstanding per connection ([ADR-0667](docs/decisions/ADR-0667-sbi-http-2-server-keeps-at-most-one-read-outstanding-per.md)).
- Charging: no more false CDR sequence-gap alarms, and an SMF session's charging Updates reach the
  CHF in order. The CHF's gap check now flushes its CDR batch first and runs only at Release; the
  SMF sends each session's Nchf_ConvergedCharging_Update requests one at a time, numbering them as
  they are sent, instead of one racing thread per usage report
  ([ADR-0668](docs/decisions/ADR-0668-no-false-cdr-sequence-gaps-chf-checks-after-flushing-smf.md)).
- AMF: the Registration Accept now reaches the gNB in an NGAP Initial Context Setup Request with the
  KgNB, the UE security capabilities and the GUAMI (TS 23.502 4.2.2.2.2 step 21, TS 38.413 8.3.1).
  Before, it went in a Downlink NAS Transport, so UERANSIM's gNB had no UE context and could not
  create the PDU session's tunnel. HandoverRequest's UE Security Capabilities now use the TS 38.413
  9.3.1.86 bit layout too ([ADR-0665](docs/decisions/ADR-0665-amf-sends-the-registration-accept-in-an-ngap-initial.md)).
- Build: a machine with a cold vcpkg cache can install onnxruntime again, whose source repository
  on GitHub now answers 404. mastermindAI serves its vcpkg binary cache read-only over the tailnet;
  self-hosted CI (`VCPKG_SHARED_CACHE` repository variable) and `make lab-build`/`lab-build-fast`
  (`VCPKG_SHARED_CACHE=<url>`) read it after their own cache ([ADR-0663](docs/decisions/ADR-0663-shared-read-only-vcpkg-binary-cache-over-the-tailnet-so-a.md)).
- NGAP: the N2 SM transfers were not standard Aligned PER (X.691), so UERANSIM's gNB could not
  decode the PDU Session Resource Setup Request Transfer and the PDU session failed. `libs/ngap-generated`
  is now generated by the mouse07410 asn1c fork (BSD-2-Clause, pinned), checked byte for byte against
  pycrate reference encodings; the LI codecs stay on vanilla asn1c
  ([ADR-0659](docs/decisions/ADR-0659-ngap-codec-generated-with-the-mouse07410-asn1c-fork-for.md)).
- CI: the `PR labels` check runs again. GitHub now restricts `pull_request_target` on public
  repositories by default, so since 2026-12-02 every run had ended in `startup_failure`. It now runs
  on `pull_request`, for PRs from branches of this repository only; fork PRs are skipped until
  outside contributions open
  ([ADR-0658](docs/decisions/ADR-0658-pr-labels-runs-on-pull-request-github-now-restricts-pull.md)).

## [0.2.0] - 2026-11-30

The second tagged release. It records the month after v0.1.0 (2026-11-01 to 2026-11-30) and
closes the v0.2.0 plan of
[ADR-0572](docs/decisions/ADR-0572-release-plan-for-v0-2-0-and-v0-3-0-ordered-execution-of-the.md),
which came from the 2026-11-10 in-depth evaluation. It targets 3GPP Release 19.

Highlights:

- **Spec-exact errors.** Every NF that answers a TS 29.500 Table 5.2.7.2-1 cause now sends it, and
  `invalidParams` for the NOTE 1 causes. Every BSS TM Forum server answers the TM Forum `Error`
  through `libs/tmf-core`.
- **Request values in peer URIs.** They are encoded as one path segment in every NF that builds
  them (ADR-0570 class closed).
- **PDU session setup reaches the gNB.**
  - The SMF sends the N2 SM information.
  - The AMF sends NGAP PDU Session Resource Setup Request and forwards the gNB's tunnel to the SMF
    (TS 23.502 4.3.2.2.1 steps 11-15).
  - The UPF has a userspace downlink and a userspace N3 uplink on its advertised address.
  - The URR counts both directions toward charging.
- **BSS.** TMF640 Service Activation (create, patch, delete, notifications); PCF V2X/A2X UE policy.
- **CI and docs.** Nightly fuzzing. Four self-hosted CI runners. An architecture diagram and status
  docs brought up to the code (ADR-0648).

Still **not deployable in production** (see [`docs/COMPLIANCE_P1_P15.md`](docs/COMPLIANCE_P1_P15.md)).
Not measured in this release: an end-to-end user-plane round trip (UE ping through the UPF). The
lab has no N6 route or NAT yet. The NWDAF serves all its R19 services, but 3 of the 23 R19
analytics IDs; analytics coverage is the v0.3.0 headline.

### Added

- UPF: a userspace N3 uplink. G-PDUs a gNB sends to the advertised address, UDP 2152, with or
  without extension headers (PDU Session Container), are matched on the session TEID and the UL
  gate, written to N6, fed to the LI CC-POI and counted in the URR; Echo Requests are answered
  (TS 29.281 7.2.1). The end-to-end ping still needs the lab's N6 route and NAT
  ([ADR-0647](docs/decisions/ADR-0647-upf-userspace-n3-uplink-g-pdus-on-the-advertised-address.md)).
- UPF: the URR counts downlink octets. Threshold and quota crossings are decided on uplink +
  downlink, and Session Report Request and Session Deletion Response carry the Total, Uplink and
  Downlink Volume (TS 29.244 5.2.2.2). The volume the SMF charges now includes the downlink
  ([ADR-0646](docs/decisions/ADR-0646-upf-counts-downlink-octets-in-the-urr-and-reports-uplink.md)).
- `pfcp_core::encode_volume_measurement`: a Volume Measurement IE with the Total, Uplink and
  Downlink Volume, the three counters TS 29.244 V19.6.0 5.2.2.2 requires in a usage report
  (Figure 8.2.44-1). `decode_volume_total` now also reads the Total Volume from such an IE, so the
  SMF keeps reading it once the UPF sends all three. Prerequisite of the UPF's downlink usage
  counting (next PR); split out because a PR may touch one area only.
- UPF: a userspace downlink. IP packets for a UE address, read from the N6-facing TUN device,
  are matched on the downlink PDR's UE IP and sent to the gNB as GTP-U G-PDUs with the PDU
  Session Container carrying the session QER's QFI (TS 29.281 5.2.2.7, TS 38.415 5.5.2.1); a
  closed DL gate drops them. Downlink half only: no end-to-end ping yet, no downlink usage
  counting ([ADR-0645](docs/decisions/ADR-0645-upf-userspace-downlink-n6-to-n3-gtp-u-with-the-pdu-session.md)).
- `pfcp_core::decode_ue_ip_address_ipv4`: the IPv4 address and S/D flag of a PFCP UE IP Address
  IE, TS 29.244 V19.6.0 8.2.62. Prerequisite of the UPF downlink datapath (v0.3.0 item 1, next
  PR), which matches downlink packets on the PDR's UE IP; split out because a PR may touch one
  area only. IPv6 fields are not read.
- AMF: at PDU Session Establishment, when the SMF's N1N2MessageTransfer carries N2 SM information,
  the AMF sends NGAP PDU Session Resource Setup Request (TS 38.413 9.2.1.1) instead of a Downlink
  NAS Transport and forwards the gNB's Response to the SMF in UpdateSMContext (TS 23.502 4.3.2.2.1
  steps 12-15), so the gNB's downlink tunnel reaches the UPF. No UE-AMBR is sent yet
  ([ADR-0643](docs/decisions/ADR-0643-amf-sends-ngap-pdu-session-resource-setup-request-and.md)).
- SMF: PDU Session Establishment's N1N2MessageTransfer now carries the N2 SM information (PDU
  Session Resource Setup Request Transfer, TS 38.413 9.3.4.1) next to the NAS Accept (TS 23.502
  4.3.2.2.1 step 11). The downlink PDR matches the UE's IPv4 address as destination and references
  the session QER, which now carries the QoS flow's QFI. The AMF does not send NGAP PDU Session
  Resource Setup Request yet, and the UPF has no downlink datapath yet; both are the next PRs
  ([ADR-0642](docs/decisions/ADR-0642-smf-sends-n2-sm-information-at-pdu-session-establishment.md)).
- `pfcp_core::encode_qfi`/`decode_qfi` and `IeType::Qfi` (124): the PFCP QFI IE, TS 29.244 V19.6.0
  8.2.89. Prerequisite of the SMF downlink QER (ADR-0642, next PR); split out because a PR may
  touch one area only.
- The TMF620 v4.1.0, TMF632 v4.0.0, TMF651 v4.0.0 and TMF654 v4.0.0 swaggers the BSS services
  cite are vendored in `specs/tmforum/`, byte for byte and pinned to a commit and SHA-256 in
  `specs/tmforum/SOURCES.md`; no code changes
  ([ADR-0611](docs/decisions/ADR-0611-vendor-the-tmf620-tmf632-tmf651-and-tmf654-swaggers-the-bss.md)).
- `libs/tmf-core`: a shared TM Forum `Error` helper for the BSS TM Forum servers.
  `tmf_core::error_response` builds the generated TMF640 `Error` `{code, reason, message, status}`
  as `application/json;charset=utf-8`, and `tmf_core::parse_json_body` answers a 400 TMF Error
  with no 3GPP cause. No BSS service uses it yet
  ([ADR-0612](docs/decisions/ADR-0612-shared-tm-forum-error-helper-in-libs-tmf-core-bss-sbi-03-pr.md)).
- TM Forum DTOs are generated by `tools/sbi-codegen` from the vendored TMF640 Swagger 2.0 file,
  never hand-written
  ([ADR-0568](docs/decisions/archive/ADR-0568-sbi-codegen-also-generates-the-tm-forum-dtos-from-swagger-2.md)).
- TMF640 Service Activation: `POST /service`, `GET /service` and `GET /service/{id}` in
  `bss/provisioning`. An `active` service writes the subscriber's network data to the UDR; SIM
  keys reach the UDR on their own OAM route and are never carried in a TMF640 body
  ([ADR-0569](docs/decisions/archive/ADR-0569-tmf640-activates-subscriber-network-data-sim-keys-reach-the.md)).
  PATCH, DELETE, notifications and TMF664 are deferred for future implementation.
- PCF V2X/A2X UE policy provisioning, increments 1-3, delivered over N1
  ([ADR-0551](docs/decisions/ADR-0551-pcf-v2x-a2x-ue-policy-provisioning-p1-p7.md),
  [ADR-0555](docs/decisions/archive/ADR-0555-pcf-v2xp-a2xp-ue-policy-delivery-over-n1-adr-0551-increment.md),
  [ADR-0563](docs/decisions/ADR-0563-pcf-v2x-a2x-ue-requested-policy-provisioning-and-pcf.md)).
- The NEF sweeps the five expiries its APIs make mandatory
  ([ADR-0538](docs/decisions/archive/ADR-0538-nef-sweeps-the-expiries-its-apis-make-mandatory-sus-02.md)).
- Helm charts for the BSS and a `bss/provisioning` image and compose service
  ([ADR-0516](docs/decisions/archive/ADR-0516-helm-charts-for-the-bss-and-a-bss-provisioning-image-dep-03.md));
  an NWDAF MTLF chart
  ([ADR-0517](docs/decisions/archive/ADR-0517-nwdaf-mtlf-helm-chart-the-nwdaf-certificate-names-nwdaf.md)).
- Every unimplemented Release 19 API family is registered as in pipeline
  ([ADR-0539](docs/decisions/ADR-0539-r19-completeness-every-unimplemented-rel-19-api-family.md)
  to [ADR-0547](docs/decisions/ADR-0547-oam-ts-28-xxx-and-media-ts-26-xxx-rel-19-apis.md));
  a functionality survey against mmt-studio-5g6g
  ([ADR-0550](docs/decisions/ADR-0550-functionality-survey-against-mmt-studio-5g6g-items-deferred.md));
  seven adoptions from the TMF/AI reference-architecture review
  ([ADR-0556](docs/decisions/ADR-0556-kafka-event-contracts-in-a-schema-registry-apicurio-schemas.md)
  to [ADR-0562](docs/decisions/ADR-0562-mcp-server-over-streamable-http-with-keycloak-issued-tokens.md)).
- README "R19 at a glance" area table and regrouped architecture diagram
  ([ADR-0553](docs/decisions/ADR-0553-readme-r19-at-a-glance-area-table-and-architecture-diagram.md));
  SBI TLS and OAuth2 review skills
  ([ADR-0552](docs/decisions/archive/ADR-0552-adopt-sbi-tls-and-oauth2-review-skills-adapted-from.md)).
- The 2026-11-10 in-depth evaluation and the release order for v0.2.0, v0.3.0 and v0.4.0
  ([ADR-0572](docs/decisions/ADR-0572-release-plan-for-v0-2-0-and-v0-3-0-ordered-execution-of-the.md)).
- `.github/workflows/fuzz-nightly.yml`: the seven libFuzzer codec harnesses run every night on the
  lab runner, 120 s each by default, with a persistent corpus and crash artifacts (clang-22; clang-18
  has no libFuzzer runtime on the lab machine)
  ([ADR-0579](docs/decisions/ADR-0579-nightly-libfuzzer-run-of-the-seven-codec-harnesses-on-the.md)).
- TMF640 `PATCH /service/{id}` (RFC 7396 merge-patch): `inactive` bars packet services at the UDR
  (`amData.odbPacketServices = ALL_PACKET_SERVICES`), `active` clears it; AMF/SMF do not enforce it
  yet
  ([ADR-0576](docs/decisions/ADR-0576-tmf640-patch-service-id-inactive-bars-packet-services-at.md)).
- `simulators/ransim/README.md`: a recorded UERANSIM NG Setup, registration and PDU session run, with
  the exact commands (ADR-0572 v0.2.0 item 5, second part).
- A second self-hosted CI runner (the laptop `mastermind-073-small`, label `5gc-lab-small`): `lint`
  and `docs-lint` run there, and it shares `build`, `sanitize` and `fuzz-nightly` with the lab host
  ([ADR-0580](docs/decisions/ADR-0580-ci-lint-job-runs-on-the-laptop-runner-5gc-lab-small-fork-pr.md),
  [ADR-0581](docs/decisions/ADR-0581-laptop-runner-also-carries-the-5gc-lab-label-and-shares.md)).
- TMF640 `DELETE /service/{id}`: an active or inactive Service is barred at the UDR, then removed;
  the subscriber stays provisioned (mapping row A5)
  ([ADR-0585](docs/decisions/ADR-0585-tmf640-delete-service-id-bars-at-the-udr-then-removes-the.md)).
- TMF640 event notifications: `POST`/`DELETE /hub` listeners; `ServiceCreateEvent`,
  `ServiceAttributeValueChangeEvent`, `ServiceStateChangeEvent` and `ServiceDeleteEvent` delivered best
  effort to `{callback}/listener/<event>`, with no access token
  ([ADR-0586](docs/decisions/ADR-0586-tmf640-event-notifications-hub-listeners-and-best-effort.md)).
- sbi-core: `problem_response` and `make_problem_details` can carry a ProblemDetails
  `invalidParams` array (TS 29.500 Table 5.2.7.2-1 NOTE 1), with builders for the four `param`
  encodings of `TS29571_CommonData.yaml`. No NF sends it yet; NFs follow one per PR
  ([ADR-0607](docs/decisions/ADR-0607-sbi-core-problemdetails-carry-invalidparams-sbi-03-step-1.md)).

### Changed

- Architecture diagram brought up to the repository's state: NWDAF MTLF, PCF V2X/A2X UE policy
  and BSS provisioning are solid tiles; N20 (AMF→SMSF), N84 (TSCTSF→PCF), AnLF→MTLF and MTLF→ADRF
  are drawn; other wired calls are listed in an "also wired, not drawn" note; the README "R19 at a
  glance" table now counts 49 built and 44 in pipeline; status docs no longer call merged PRs open
  ([ADR-0648](docs/decisions/ADR-0648-architecture-diagram-refresh-nwdaf-mtlf-pcf-v2x-and-bss.md)).

- `bss/roaming-interconnect` (TMF651 Agreement Management) answers its handler errors, a store
  rejection (400), a bad `POST /agreement` body (400) and an unknown agreement id (404), as the TM
  Forum `Error` via `libs/tmf-core` instead of 3GPP ProblemDetails. Statuses are unchanged; the
  sbi-core framework's own errors are not covered yet
  ([ADR-0616](docs/decisions/ADR-0616-bss-roaming-interconnect-answers-the-tmf651-error-via-libs.md)).
- `bss/provisioning` builds its TMF640 errors with `tmf_core::error_response`. The local
  `tmf_error` lambda no longer builds the body, `reason` is the status's reason phrase, and the
  content type is now `application/json;charset=utf-8`. The internal
  `GET /provisioning/v1/customerOrder/{id}` 404 is now ProblemDetails without a cause, replacing
  the ad-hoc `{"error": "order not found"}` body. No status changes
  ([ADR-0615](docs/decisions/ADR-0615-bss-provisioning-adopts-the-shared-tm-forum-error-helper.md)).
- `bss/product-catalog` (TMF620 Product Catalog Management) answers its handler errors, a store
  rejection (400), a store conflict (409), a bad `POST` body (400) and an unknown id on `GET` or
  `DELETE` (404), as the TM Forum `Error` via `libs/tmf-core` instead of 3GPP ProblemDetails.
  Statuses are unchanged; the sbi-core framework's own errors are not covered yet
  ([ADR-0619](docs/decisions/ADR-0619-bss-product-catalog-answers-the-tmf620-error-via-libs-tmf.md)).
- Docs: `docs/TRACEABILITY.md` rows for ADR-0604, 0606, 0607, 0609, 0610, 0611, 0612 and 0617,
  the REVIEW-5ae0ef1 SBI-03 ledger row, the ADR-0572 progress table, `docs/COMPONENT_STATUS.md`,
  the runner inventory in `docs/project-context/host-toolchain.md` and README brought current with
  `main` 3837d995 (SBI-03 `invalidParams` step 1 and the UDR and SEPP step 2, the BSS TMF `Error`
  series PR 0 and PR 1, the NEF and SMF URL-encoding fixes, the sanitizer-scaled readiness waits,
  and the 2026-11-22/23 runner label changes). No code changes.
- Docs: `docs/TRACEABILITY.md` rows for ADR-0605, 0608, 0613, 0614 and 0616, the REVIEW-5ae0ef1
  SBI-03 ledger row, the ADR-0572 progress table, `docs/COMPONENT_STATUS.md`, the runner inventory
  and README brought current with `main` 9022f3a6 (SBI-03 `invalidParams` step 2 for the UDSF, NRF
  and UDM, BSS TMF `Error` PR 3 for roaming-interconnect, the AMF URL-encoding fix, the open step 2
  PRs #72 and #74-#89 named as open, and mastermind-073 carrying `5gc-lab` again). No code changes.
- Docs: the same files brought current with `main` 4182d213: `docs/TRACEABILITY.md` rows for ADR-0615,
  0619, 0623 and 0634-0639 (BSS TMF `Error` PRs 2 and 5; SBI-03 step 2 for the NEF, GMLC, AMF, LMF,
  MFAF, TSCTSF and AAnF). `docs/decisions/_order.json` lists nine ADRs once instead of twice (the
  duplicates came in with #65). No code changes.
- `bss/subscriber-management` answers its TMF632 Party Management handler errors (a store
  rejection 400, a duplicate identifier 409, a bad `POST /individual` or `/organization` body 400,
  an unknown party 404) as the TM Forum `Error` via `libs/tmf-core` instead of 3GPP
  ProblemDetails. The internal `/bss-api/subscriberManagement/v1` POSTs no longer send a 3GPP
  `cause`, and their parse error no longer quotes the input. Statuses are unchanged; the sbi-core
  framework's own errors are not covered yet
  ([ADR-0620](docs/decisions/ADR-0620-bss-subscriber-management-answers-the-tmf632-error-via-libs.md)).
- `bss/balance-management` (TMF654 Prepay Balance Management) answers its handler errors, a store
  rejection (400), a bad `POST` body (400), a missing `bucket.id` (400), a missing
  `partyAccount.id` filter (400) and an unknown resource id (404), as the TM Forum `Error` via
  `libs/tmf-core` instead of 3GPP ProblemDetails. Statuses are unchanged; the sbi-core framework's
  own errors are not covered yet
  ([ADR-0618](docs/decisions/ADR-0618-bss-balance-management-answers-the-tmf654-error-via-libs.md)).
- Self-hosted CI parallelism follows the runner's RAM: `CI_JOBS=2` under 12 GiB, else 4, in `ci.yml`
  and `fuzz-nightly.yml`
  ([ADR-0582](docs/decisions/ADR-0582-self-hosted-ci-parallelism-follows-runner-ram-ci-jobs-2.md)).
- Pull requests from forks need approval for every external contributor before CI runs
  ([ADR-0580](docs/decisions/ADR-0580-ci-lint-job-runs-on-the-laptop-runner-5gc-lab-small-fork-pr.md)).
- Every NF registers its configured advertised address in its NFProfile, not `127.0.0.1`
  ([ADR-0518](docs/decisions/archive/ADR-0518-nfs-register-their-advertised-address-in-the-nfprofile-not.md)).
- The NRF keeps refusing a token request that fails TS 33.501 13.4.1.1.2, and the consumer logs the
  `AccessTokenErr` value
  ([ADR-0554](docs/decisions/archive/ADR-0554-strict-nrf-token-refusal-per-ts-33-501-13-4-1-1-2-consumer.md));
  a `5G_`-prefixed NF type matches the certificate named without the prefix
  ([ADR-0499](docs/decisions/archive/ADR-0499-sbi-oauth2-authorization-access-tokens-required-by-default.md)).
- The DCCF repairs stale collection records instead of trusting them
  ([ADR-0567](docs/decisions/archive/ADR-0567-dccf-repairs-stale-collection-records-instead-of-trusting.md)).
- The ADRF and NWDAF stores return `std::expected` instead of throwing (REVIEW-5ae0ef1 RULE-02).
- Dependabot no longer opens pull requests; vulnerability alerts stay
  ([ADR-0566](docs/decisions/archive/ADR-0566-dependabot-no-longer-opens-prs-vulnerability-alerts-stay.md)).
- The compose file header and the README point at `make lab-up` for the whole lab
  ([ADR-0571](docs/decisions/archive/ADR-0571-valkey-acl-follow-ups-users-acl-keeps-every-nf-helm-secrets.md)).
- 402 finished ADRs are archived under `docs/decisions/archive/`; the 52 live ADRs are the pending
  work
  ([ADR-0573](docs/decisions/ADR-0573-archiving-rule-widened-adrs-dated-before-the-2026-10-review.md)).
- UDSF: 400s with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carry `invalidParams` naming the query
  parameter (`query filter`, `query limit-range`, ...) or, for a MetaSchema tag without `sort`, the
  JSON Pointer `/metaTags/<i>/sort`. The multipart Content-Id 400 still has none
  ([ADR-0608](docs/decisions/ADR-0608-udsf-problemdetails-carry-invalidparams-sbi-03-step-2.md)).
- NWDAF: 400s with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carry `invalidParams` naming the
  query parameter (`query event-id`) or the body member as a JSON Pointer (`/modelIds`,
  `/mLEventSubscs/<i>/mLEvent`, both members of an unmet oneOf/anyOf, `""` for an empty Fetch
  body), in the AnLF and the MTLF. Causes and status codes are unchanged
  ([ADR-0625](docs/decisions/ADR-0625-nwdaf-problemdetails-carry-invalidparams-sbi-03-step-2-nwdaf.md)).
- PCF: the two 400s the PCF answers itself with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carry
  `invalidParams` naming the body member as a JSON Pointer (`/ascReqData` on
  Npcf_PolicyAuthorization create, `/evSubsc/eventNotifUri` on Npcf_AMPolicyAuthorization update).
  Causes and status codes are unchanged
  ([ADR-0626](docs/decisions/ADR-0626-pcf-problemdetails-carry-invalidparams-sbi-03-step-2-pcf.md)).
- CHF: the two 400s the CHF answers itself with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carry
  `invalidParams` naming the body member as a JSON Pointer (`/billNo`, ... on
  `POST /internal-billing/v1/runs`, `/currentStatus` on the `/chf-admin/v1/policy-counters` PUT).
  Causes and status codes are unchanged; the Nchf routes' `parse_json_body` 400s still have none
  ([ADR-0630](docs/decisions/ADR-0630-chf-problemdetails-carry-invalidparams-sbi-03-step-2-chf.md)).

### Fixed

- NF integration tests no longer give up on a spawned NF that is still starting under the
  sanitizer jobs. Readiness waits use one deadline helper, `nf_test::wait_until_ready`. Its bound
  is 3x under ASan and 5x under TSan, or the value of `TEST_READINESS_TIMEOUT_SCALE`; plain builds
  keep their bounds. `test_udm_ueau.cpp` also waits until the UDR is registered with the NRF
  ([ADR-0617](docs/decisions/ADR-0617-integration-tests-wait-for-spawned-nfs-against-a-deadline.md)).
- NRF NFUpdate, NFDeregister, UpdateSubscription and NFStatusUnSubscribe follow TS 29.510
  5.2.2.3-5.2.2.7: PATCH takes `application/json-patch+json` only (415 otherwise), is applied,
  validated and stored atomically, answers 204, 409 for an inapplicable op, 412 for a stale
  If-Match and 403 `MODIFICATION_NOT_ALLOWED` for a removed mandatory IE or a changed
  `nfInstanceId`; GET/PUT carry an `ETag`; `NF_PROFILE_CHANGED` only when the profile changed;
  DELETE of an unknown instance or subscription is 404; a subscription PATCH replaces
  `validityTime` only
  ([ADR-0574](docs/decisions/ADR-0574-nrf-nfupdate-and-nfderegister-conformance-json-patch-204-if.md)).
- NEF re-encodes the AF id before it puts it into a UDR application-data resource id
  (`iptvConfigData`, `serviceParamData`) or a callback URI, so an encoded `/` or `?` in `afId` no
  longer reaches another resource (ADR-0570 class, NEF part;
  [ADR-0575](docs/decisions/ADR-0575-nef-re-encodes-the-af-id-before-it-builds-a-udr-resource-id.md)).
- The UDM re-encodes request-path values before it builds a UDR URI, so a decoded `/` or `?`
  cannot address another UDR resource
  ([ADR-0570](docs/decisions/archive/ADR-0570-udm-re-encodes-request-path-values-before-it-builds-a-udr.md)).
- The UDR refuses writes for unprovisioned users with 404 `USER_NOT_FOUND`
  ([ADR-0565](docs/decisions/archive/ADR-0565-udr-refuses-writes-under-subscription-data-ueid-for-an.md))
  and bounds its subscription tables per table and per token subject
  ([ADR-0564](docs/decisions/archive/ADR-0564-udr-subscription-tables-bounded-per-table-and-per-token-sub.md));
  the NEF bounds its stores the same way
  ([ADR-0536](docs/decisions/ADR-0536-nef-store-bounds-per-store-and-per-token-sub-ts-29-122.md)).
- `scripts/gen-lab-pki.sh` keeps every existing NF's Valkey ACL user on a partial run; the Helm lab
  Secrets always carry `valkey.password` and the AAnF key, plus a `valkey-users-acl` Secret
  ([ADR-0571](docs/decisions/archive/ADR-0571-valkey-acl-follow-ups-users-acl-keeps-every-nf-helm-secrets.md)).
  `scripts/pipeline-clean.sh` signs in to Valkey as the CHF's ACL user.
- The README append-only check reads its approved-renames list from the base revision, so an
  unstaged approval no longer passes.
- Two review-ledger rows that still said "Open" for work merged in October (SPEC-05 PDU session
  release; NFs registering `127.0.0.1`) are closed; the ransim README no longer says its
  `gnb.yaml`/`ue.yaml` are missing from the repository.
- NRF `POST /oauth2/retrieve-key` for an unknown issuer answers 404 with `cause` `UNKNOWN_ISSUER`
  (TS 29.510 table 6.3.6.3-1); the other four NRF 404s have no cause defined by the specification
  and stay without one
  ([ADR-0577](docs/decisions/ADR-0577-nrf-error-responses-retrieve-key-404-carries-unknown-issuer.md)).
- NEF AMPolicyAuthorization: GET/PATCH/DELETE of an unknown Individual Application AM Context
  answer 404 with `cause` `APPLICATION_AM_CONTEXT_NOT_FOUND` (TS 29.522 table 5.17.5.3-1); the
  NEF's other 404s have no cause defined in the specifications in hand
  ([ADR-0578](docs/decisions/ADR-0578-nef-ampolicyauthorization-404-carries-application-am.md)).
- UDR: every Nudr_DataRepository 404 carries a `cause`: `DATA_NOT_FOUND`, `SUBSCRIPTION_NOT_FOUND`
  or `GROUP_IDENTIFIER_NOT_FOUND` (TS 29.504 table 6.1.6-2, TS 29.500 table 5.2.7.2-1)
  ([ADR-0583](docs/decisions/ADR-0583-udr-404s-carry-data-not-found-subscription-not-found-or.md)).
- UDM: every 404 carries the TS 29.503 cause for its service (`CONTEXT_NOT_FOUND` for UECM
  registrations, `DATA_NOT_FOUND`, `USER_NOT_FOUND`, `GROUP_IDENTIFIER_NOT_FOUND`, `AUTHORIZATION_NOT_FOUND`)
  ([ADR-0584](docs/decisions/ADR-0584-udm-404s-carry-the-ts-29-503-cause-for-their-service-sbi-03.md)).
- PCF: every policy-service 404 carries its spec's cause (`POLICY_ASSOCIATION_NOT_FOUND`,
  `APPLICATION_SESSION_CONTEXT_NOT_FOUND`, `APPLICATION_AM_CONTEXT_NOT_FOUND`,
  `MBS_POLICY_ASSOCIATION_NOT_FOUND`, `MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND`, `PDTQ_POLICY_NOT_FOUND`,
  `BDT_POLICY_NOT_FOUND`, `SUBSCRIPTION_NOT_FOUND`)
  ([ADR-0587](docs/decisions/ADR-0587-pcf-404s-carry-the-cause-their-service-spec-defines-sbi-03.md)).
- AMF: unknown-UE-context 404s carry `CONTEXT_NOT_FOUND`; `cancel-pos-info` for an unknown
  location session answers 403 `LOCATION_SESSION_UNKNOWN` (TS 29.518 table 6.4.7.3-1) instead of 404
  ([ADR-0588](docs/decisions/ADR-0588-amf-404s-carry-context-not-found-cancellocation-for-an.md)).
- SMF: unknown SM context or PDU session 404s carry `CONTEXT_NOT_FOUND`; the event-exposure GET
  carries `SUBSCRIPTION_NOT_FOUND`
  ([ADR-0589](docs/decisions/ADR-0589-smf-404s-carry-context-not-found-or-subscription-not-found.md)).
- NWDAF: unknown VFL subscription and ML model training subscription 404s carry
  `SUBSCRIPTION_NOT_FOUND`; the BSF's 404s need no cause (TS 29.521 defines none)
  ([ADR-0590](docs/decisions/ADR-0590-nwdaf-subscription-404s-carry-subscription-not-found-bsf.md)).
- SMSF: the PATCH, DELETE and sendsms 404s for a SUPI with no UE SMS context carry
  `CONTEXT_NOT_FOUND` (TS 29.540)
  ([ADR-0591](docs/decisions/ADR-0591-smsf-404s-carry-context-not-found-sbi-03.md)).
- NSSF: PATCH and DELETE of `nssai-availability/{nfId}` for an unknown nfId answer 404 with
  `RESOURCE_NOT_FOUND` (TS 29.531)
  ([ADR-0592](docs/decisions/ADR-0592-nssf-nssai-availability-404s-carry-resource-not-found-sbi-03.md)).
- AUSF: 404s carry `USER_NOT_FOUND` when the UDM does not know the user and `CONTEXT_NOT_FOUND`
  for an unknown authentication context (TS 29.509); the MFAF and CHF 404s need no cause
  ([ADR-0593](docs/decisions/ADR-0593-ausf-404s-carry-user-not-found-or-context-not-found-mfaf.md)).
- ADRF: `request-storage-sub-removal` for an unknown storage subscription answers 404 with
  `SUBSCRIPTION_NOT_FOUND`; the ML model file GET with a non-numeric id carries `ML_MODEL_NOT_FOUND`
  ([ADR-0594](docs/decisions/ADR-0594-adrf-storage-sub-removal-and-model-file-404s-carry-their.md)).
- DCCF: DELETE of an unknown data or analytics subscription answers 404 with
  `SUBSCRIPTION_NOT_FOUND`, as its PUT already did
  ([ADR-0595](docs/decisions/ADR-0595-dccf-subscription-delete-404-carries-subscription-not-found.md)).
- GMLC: CancelLocation for an unknown `ldrReference` answers 403 `LOCATION_SESSION_UNKNOWN`
  (TS 29.515), not a cause-less 404
  ([ADR-0599](docs/decisions/ADR-0599-gmlc-cancellocation-for-an-unknown-ldrreference-is-403.md)).
- EIR: the GetEquipmentStatus 404 for an unknown PEI carries `ERROR_EQUIPMENT_UNKNOWN`
  (TS 29.511)
  ([ADR-0597](docs/decisions/ADR-0597-eir-unknown-pei-404-carries-error-equipment-unknown-sbi-03.md)).
- CI: `scripts/setup-asn1c.sh` rebuilds a cached asn1c whose compiled-in skeleton path is not
  this checkout's, instead of reusing it; a stale runner cache had broken every asn1c-generated
  file (`asn_application.h` not found)
  ([ADR-0598](docs/decisions/ADR-0598-setup-asn1c-sh-rebuilds-a-cached-asn1c-whose-compiled-in.md)).
- LMF: CancelLocation for an unknown `ldrReference` answers 403 `LOCATION_SESSION_UNKNOWN`
  (TS 29.572), not a cause-less 404
  ([ADR-0600](docs/decisions/ADR-0600-lmf-cancellocation-for-an-unknown-ldrreference-is-403.md)).
- NEF: 50 more 404s carry their cause: `SUBSCRIPTION_NOT_FOUND` on subscription resources
  (including GET and the monitoring notification callback), `CONTEXT_NOT_FOUND` on Nnef_SMContext
  (TS 29.541), `MBS_SESSION_CONTEXT_NOT_FOUND` on MBS sessions (TS 29.522); the remaining 121 have
  no cause defined
  ([ADR-0601](docs/decisions/ADR-0601-nef-subscription-sm-context-and-mbs-session-404s-carry.md)).
- UDM: when the UDR answers 503 or 429, the Nudm_UEAU auth-data operations answer 502
  `INBOUND_SERVER_ERROR` (TS 29.500 6.4.2.1), not a cause-less 503
  ([ADR-0602](docs/decisions/ADR-0602-udm-answers-502-inbound-server-error-when-the-udr-answers.md)).
- AUSF: the `supiOrSuci` of a ue-authentications or prose-authentications request is encoded as
  one path segment before it goes into the UDM URI, so a value with `/` or `?` can no longer reach
  another subscriber's resource
  ([ADR-0603](docs/decisions/ADR-0603-ausf-encodes-supiorsuci-as-one-path-segment-before-it-calls.md)).
- NEF re-encodes the traffic-influence id `{afId}-{subscriptionId}` before it builds the UDR
  `influenceData` URI, and the SUPI and GPSI (from the AF's `externalId` / `msisdn`) before it
  builds a Nudm_SDM or Nudm_EE URI, so an encoded `/` or `?` no longer reaches another resource
  (ADR-0570 class, NEF part 2;
  [ADR-0606](docs/decisions/ADR-0606-nef-encodes-the-traffic-influence-id-and-the-ue-ids-it-puts.md)).
- SMF: the SUPI is encoded as one path segment before it goes into the AMF N1N2MessageTransfer
  URI (Establishment Accept and Release Command), so a SUPI with `/` or `?` can no longer reach
  another UE's AMF context
  ([ADR-0604](docs/decisions/ADR-0604-smf-encodes-the-supi-as-one-path-segment-before-it-calls.md)).
- UDR: the 400s whose cause TS 29.500 Table 5.2.7.2-1 NOTE 1 covers now carry `invalidParams`
  naming the query parameter(s) that are missing or wrong (only the absent ones, where several are
  required), `/expiry` for a subscription expiry that is not a date-time, or `""` for a JSON Patch
  body that is not an array; statuses and causes are unchanged
  ([ADR-0609](docs/decisions/ADR-0609-udr-problemdetails-carry-invalidparams-sbi-03-step-2-udr.md)).
- AUSF: Nausf_SoRProtection's 400 `MANDATORY_IE_MISSING` for a request without `sorHeader` (the
  AUSF's one TS 29.500 Table 5.2.7.2-1 NOTE 1 site) now carries `invalidParams` `/sorHeader`; status
  and cause are unchanged
  ([ADR-0627](docs/decisions/ADR-0627-ausf-problemdetails-carry-invalidparams-sbi-03-step-2-ausf.md)).
- SEPP: 400 answers with a TS 29.500 Table 5.2.7.2-1 / 5.2.7.4-1 NOTE 1 cause carry
  `invalidParams` naming the N32-c / N32-f IE (JSON Pointer), `3gpp-Sbi-Target-apiRoot` header or
  telescopic-mapping query parameter; one site, the reconstructed request's authority inside a
  JOSE-protected response, still has none
  ([ADR-0610](docs/decisions/ADR-0610-sepp-problemdetails-carry-invalidparams-sbi-03-step-2-ts-29.md)).
- NSSF: NSSelectionGet's 400 `MANDATORY_QUERY_PARAM_MISSING` carries `invalidParams` naming the
  absent required query parameter(s), `query nf-type` and/or `query nf-id`; status and cause are
  unchanged. The `parse_json_body` and post-PATCH DTO sites still have none
  ([ADR-0629](docs/decisions/ADR-0629-nssf-problemdetails-carry-invalidparams-sbi-03-step-2.md)).
- ADRF: every answer with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carries `invalidParams` naming
  the query parameter(s) or body IE(s) (JSON Pointer; every member of a oneOf / anyOf of which none
  is present; `/mlModels/<i>/<member>` for a missing MLModel member; `""` for an empty
  remove-stored-mlmodel list); statuses and causes are unchanged
  ([ADR-0624](docs/decisions/ADR-0624-adrf-problemdetails-carry-invalidparams-sbi-03-step-2-adrf.md)).
- BSF: the two 400s with a TS 29.500 Table 5.2.7.2-1 NOTE 1 cause carry `invalidParams`:
  `/supi` for a CreatePCFBinding without supi, `query mbs-session-id` for a GetPCFMbsBinding
  without (or with a non-JSON) mbs-session-id; statuses and causes are unchanged
  ([ADR-0628](docs/decisions/ADR-0628-bsf-problemdetails-carry-invalidparams-sbi-03-step-2-ts-29.md)).
- AMF: the SUPI is encoded as one path segment in the Nsmsf_SMService Activate and UplinkSMS URIs
  and in the `smContextStatusUri` it gives the SMF, so a SUPI with `?` or `/` (the AMF's NAS
  decoder writes `?` for an invalid BCD digit) can no longer reach another subscriber's resource
  ([ADR-0605](docs/decisions/ADR-0605-amf-encodes-the-supi-as-one-path-segment-in-the-uris-it.md)).
- PCF encodes the SUPI from the SmPolicyCreate body as one path segment in the UDR
  `policy-data/ues/{ueId}/sm-data` URI, and as a query value (not a path segment) in the UDR
  `serviceParamData?supis=` query, so a `?` or `&` in it can no longer reach another UE's data
  ([ADR-0641](docs/decisions/ADR-0641-pcf-encodes-the-supi-in-the-udr-sm-data-path-and-the.md)).
- NRF: the 400s whose cause TS 29.500 Table 5.2.7.2-1 NOTE 1 covers now carry `invalidParams`:
  the absent required members of a RetrieveKeyReq, NFProfile or SubscriptionData body as JSON
  Pointers (only the absent ones), `query target-nf-type` for a discovery without it, or the
  `requester-plmn-list` / `requester-snssais` query parameter that is not a JSON array; statuses
  and causes are unchanged
  ([ADR-0613](docs/decisions/ADR-0613-nrf-problemdetails-carry-invalidparams-sbi-03-step-2-nrf.md)).
- UDM: the 400s whose cause TS 29.500 Table 5.2.7.2-1 NOTE 1 covers now carry `invalidParams`
  naming the query parameter that is missing (`authenticated-ind`, `shared-data-ids`, or both
  `ext-group-id` and `int-group-id`), `{supiOrSuci}` or `/suci` for a SUCI that cannot be
  de-concealed, `/servingNetworkId` for an eap-aka-prime generate-av without it, or `/expires` /
  `/reportingOptions/expiry` for a subscription expiry that is not a date-time; statuses and causes
  are unchanged
  ([ADR-0614](docs/decisions/ADR-0614-udm-problemdetails-carry-invalidparams-sbi-03-step-2-udm.md)).
- NEF: the 400s whose cause TS 29.500 Table 5.2.7.2-1 NOTE 1 covers now carry `invalidParams`
  naming the query parameter (`application-ids`), the header (`Content-Type`) or the body IE
  (`/dnns` and `/snssais`, `/qosReference`, or `""` for a JSON Patch body that is not an array);
  status codes and causes are unchanged. The two malformed-multipart answers and the
  generated-DTO parse failures still carry none
  ([ADR-0623](docs/decisions/ADR-0623-nef-problemdetails-carry-invalidparams-sbi-03-step-2-nef.md)).
- GMLC: the LocationUpdate 400 `MANDATORY_IE_MISSING` for a body with neither `supi` nor `gpsi` now
  carries `invalidParams` naming both, `/supi` and `/gpsi`; status and cause are unchanged
  ([ADR-0634](docs/decisions/ADR-0634-gmlc-problemdetails-carry-invalidparams-sbi-03-step-2-gmlc.md)).
- AMF: the N1N2MessageTransfer 400 `MANDATORY_IE_MISSING` for a non-SMS N1 message without
  `pduSessionId` now carries `invalidParams` naming `/pduSessionId`; status and cause are unchanged
  ([ADR-0635](docs/decisions/ADR-0635-amf-problemdetails-carry-invalidparams-sbi-03-step-2-amf.md)).
- LMF: the DetermineLocation 400 `MANDATORY_IE_INCORRECT` for a malformed multipart/related body
  now carries `invalidParams` naming the whole body (`""`), and the ConfigureUp 400
  `MANDATORY_IE_MISSING` for an `UpConfig` with neither `supi` nor `gpsi` names both; statuses and
  causes are unchanged
  ([ADR-0636](docs/decisions/ADR-0636-lmf-problemdetails-carry-invalidparams-sbi-03-step-2-lmf.md)).
- MFAF: the four 400 `MANDATORY_IE_MISSING` answers now carry `invalidParams`: both members of
  `MfafConfiguration`'s oneOf when neither is given, each empty required `MessageConfiguration`
  member, `/refIds` on an empty Transfer, and `""` for an empty fetch body; statuses and causes are
  unchanged
  ([ADR-0637](docs/decisions/ADR-0637-mfaf-problemdetails-carry-invalidparams-sbi-03-step-2-mfaf.md)).
- TSCTSF: the four NOTE 1 400s on `POST /tsc-app-sessions` now carry `invalidParams`: an empty
  `/qosReference`, each unsupported `externalGroupId` / `ueMac` / `ethFlowInfo` / `enEthFlowInfo`,
  `/ueId` without the GMEC feature, and the missing target-UE IE(s); statuses and causes are
  ([ADR-0638](docs/decisions/ADR-0638-tsctsf-problemdetails-carry-invalidparams-sbi-03-step-2.md)).
- AAnF: the five NOTE 1 400s now carry `invalidParams`: `/kAkma` and/or `/aKId`, `/supi` and/or
  `/gpsi`, or `/supi` off its pattern on register-anchorkey, `/afId` on retrieve-applicationkey and
  `/supi` on remove-context; statuses and causes are unchanged
  ([ADR-0639](docs/decisions/ADR-0639-aanf-problemdetails-carry-invalidparams-sbi-03-step-2-aanf.md)).
- SMF: the 400s whose cause TS 29.500 Table 5.2.7.2-1 NOTE 1 covers now carry `invalidParams`:
  a CreateSMContext without `supi`, `pduSessionId`, `dnn` or `sNssai` names each absent member,
  and an UpdateSMContext whose `n2SmInfo` binary part does not decode as the transfer its
  `n2SmInfoType` declares names `/n2SmInfo`; statuses and causes are unchanged
  ([ADR-0621](docs/decisions/ADR-0621-smf-problemdetails-carry-invalidparams-sbi-03-step-2-smf.md)).
- 5G-EIR: GetEquipmentStatus's 400 `MANDATORY_QUERY_PARAM_MISSING` carries `invalidParams`
  naming the absent required query parameter, `query pei`; status and cause are unchanged. An
  empty `pei` still falls through to the 404 `ERROR_EQUIPMENT_UNKNOWN` without one
  ([ADR-0633](docs/decisions/ADR-0633-5g-eir-problemdetails-carry-invalidparams-sbi-03-step-2.md)).
- SMSF: the SendSMS and SendMtSMS 400 `MANDATORY_IE_MISSING` answers for a request without a
  Content-Type now carry `invalidParams` `header Content-Type` (TS 29.500 Table 5.2.7.2-1 NOTE 1);
  status codes and causes are unchanged. The malformed-multipart answers and the generated-DTO
  parse failures still carry none
  ([ADR-0632](docs/decisions/ADR-0632-smsf-problemdetails-carry-invalidparams-sbi-03-step-2-smsf.md)).

### Security

- The AAnF stores KAKMA sealed with AES-256-GCM under a key-encryption key file, never in the
  clear. In the lab, each NF signs in to Valkey as its own ACL user, and Valkey is no longer
  published on the host
  ([ADR-0514](docs/decisions/archive/ADR-0514-akma-anchor-keys-sealed-at-rest-aes-256-gcm-aanf-key.md)).
  An existing local `certs/` needs `scripts/gen-lab-pki.sh aanf` once, to create the key.
- The AAnF percent-encodes SUPI path segments and replaces an AKMA context atomically
  ([ADR-0549](docs/decisions/archive/ADR-0549-aanf-supi-path-encoding-and-atomic-akma-context-replace-sec.md)),
  and its roaming check fails closed when the UDM cannot answer
  ([ADR-0537](docs/decisions/archive/ADR-0537-aanf-roaming-check-fails-closed-when-the-udm-cannot-answer.md)).

## [0.1.0] - 2026-10-31

The first tagged release. It records the state of the project after its first three months of
development (2026-08-04 to 2026-10-31): a reference implementation that aims at production grade
and is **not deployable in production yet** (see
[`docs/COMPLIANCE_P1_P15.md`](docs/COMPLIANCE_P1_P15.md)).

### Added

- SBI framework (`libs/sbi-core`): HTTP/2 server and client, TLS 1.3 with mTLS, OAuth2 tokens from
  the NRF, `ProblemDetails`, `3gpp-Sbi-*` headers, logging and tracing.
- Code generation of every NF's API from the 3GPP Release 19 OpenAPI YAML (`tools/sbi-codegen`).
- Control plane: NRF, AMF, SMF, UDM, UDR, AUSF and PCF. UE registration and PDU session
  establishment run end to end over real NGAP and NAS.
- User plane: PFCP (N4) and a UPF with an eBPF/XDP uplink GTP-U path. This is a lab fixture, not a
  gNB-facing N3.
- Charging: the CHF of TS 32.290/32.291, with Diameter Gy/Rf, Sy and CAMEL/CAP, verified end to end
  in the lab.
- BSS: TM Forum SID-aligned product catalog (TMF620), subscriber management (TMF632), roaming
  interconnect (TMF651) and balance management (TMF654).
- NWDAF (AnLF and MTLF), DCCF, MFAF and ADRF; AI-assisted quota sizing in the CHF, off by default.
- Release 19 NFs: 10 of 16 Tier 2 NFs, and the SEPP, AAnF and TSCTSF in part. Lawful Interception:
  ADMF, MDF2/MDF3 and IRI-POIs in several NFs.
- Operator console: React and JSON Forms, behind a C++ backend-for-frontend with Keycloak login.
- Lab packaging: Docker Compose and Helm charts, in part.
- Project setup:
  - `NOTICE`, `REUSE.toml` and `LICENSES/`, compliant with REUSE 3.3 (ADR-0507).
  - Display name "AI-Boosted 5G-Advanced Core, BSS and OSS" and a shorter README (ADR-0508).
  - `CODEOWNERS`, area and size labels, Dependabot, OpenSSF Scorecard, Markdown lint and this
    changelog (ADR-0509).
- Helm charts for the 17 NFs that had none (CHF, NEF, NSSF, SCP, BSF, ADRF, DCCF, EIR, GMLC,
  LI-MDF, LI-MDF3, LMF, MFAF, NSACF, NWDAF, SMSF, UDSF), in the ADR-0513 shape
  ([ADR-0515](docs/decisions/archive/ADR-0515-helm-charts-for-the-17-nfs-without-one-dep-03-nf-half-the.md)).

### Changed

- The README is the full project page again, updated for the organization move, licensing and
  process changes, with four stale security-compliance rows corrected
  ([ADR-0511](docs/decisions/archive/ADR-0511-readme-restored-to-the-full-project-page-updated-reverses.md)).
- `README.md` is append/update only: nothing is ever removed from it. Enforced by a pre-commit hook
  and a `readme-append-only` CI job
  ([ADR-0512](docs/decisions/archive/ADR-0512-readme-md-is-append-update-only-nothing-is-ever-removed.md)).

### Removed

- 3GPP and ETSI specification documents, from the tree and from the whole git history
  (ADR-0507). `tools/specs/fetch_3gpp_specs.py --from-manifest` fetches the versions the code
  cites.

### Fixed

- The LI-ADMF Helm chart's database URL pointed at 127.0.0.1; chart configs now take the settings
  compose passes through the environment (ADR-0515).

### Security

- GitHub private vulnerability reporting, code scanning (CodeQL), Dependabot alerts and secret
  scanning with push protection are enabled ([`.github/SECURITY.md`](.github/SECURITY.md)).

[Unreleased]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.4.0...HEAD
[0.4.0]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.3.3...v0.4.0
[0.3.3]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.3.2...v0.3.3
[0.3.2]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.3.1...v0.3.2
[0.3.1]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.3.0...v0.3.1
[0.3.0]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/core5gaBssOss/core5gaBssOss/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/core5gaBssOss/core5gaBssOss/releases/tag/v0.1.0
