## ADR-1088: Groups and profiles of vertical applications: the SEAL server

**Date:** 2027-01-02. **Status:** Accepted (point 1 of ADR-1024; the steps A to E of SEAL were approved by the user on 2027-01-02, this is step A).

**Context.** A dispatch application, a bus company or a factory (TS 23.434: a vertical application, VAL) needs the same services: groups of its users, their profiles, a network of their own for a group. TS 23.434 V19.8.0 and TS 29.549 V19.9.0 define them once for all.

**Decision.** A new function, `nfs/seal`, serves

- `SS_GroupManagement` (TS 29.549 7.2.1): an application server makes, lists, reads, replaces, changes and ends groups. Who acts for one service of a group reads it, who acts for all of them changes it. Members must be users of a service of the group. A group ID is the only one in a service. The groups are in Valkey and outlive a restart.
- `SS_UserProfileRetrieval` (7.3.1) and `SS_VALServiceData` (7.3.2): profiles, for who acts for the service, and the services of users, for the SEAL servers that the operator names.
- **5G LAN groups** (`com5GLanType`, TS 23.434 10.3.2.2): the server makes the group at the NEF with `5GLANParameterProvision`, with the 5G identities of the members and the data network, slice and applications of the service. The network comes first: what it refuses is not stored. If the NEF has forgotten the group, it is made again and then changed or ended.

The operator keeps services, servers, users, profiles and the 5G LAN of a service in the setting `val_services`, because the standard has no interface that writes a profile. It is taken while the server runs (ADR-1087). Each request can be charged to the application (`exposure_charging`, TS 32.254); the product is "team groups".

**A gap of the NEF is closed.** It stored a 5G LAN group and told nobody. TS 29.522 4.4.15.2 to 4.4.15.4 want it at the UDM before the application hears of it. The NEF now makes, changes and ends it there with `Nudm_ParameterProvision`. Group ID, DNN, slice, session types and user plane security cannot be changed, and no application function takes over the group of another. `vn_groups_at_udm` switches this off.

**Rejected alternatives.**

- *Groups at the UDM only.* A group of an application has users without a phone number, and most groups need no network of their own.
- *An interface of our own for profiles.* No invented API; the settings have a screen.

**Limits.**

- No SEAL client on phones (GM-UU, CM-UU). Events came with step B (ADR-1089). No groups by place (step C): `locInfo`, `addLocInfo` and `valSvcAreaId` are refused.
- The SMF takes every session of the data network and slice of a 5G LAN into the group (ADR-0929). It does not check the member list, and the members need the data network in their subscription: neither the NEF nor the UDM adds it.
- Of a 5G LAN request the NEF does not pass on `cpParams`, `npConfigParams`, `lpiParams`, `acsParams`, `ecsAddrParams` and `dnnSnssaiParams`, and it sends no events to `notifUri`.
- The NEF forgets its documents of 5G LAN groups when it restarts; the groups stay at the UDM, and the same application function may make them again.
- When the settings take a user away, the user stays in existing groups until the group is changed.
- One server: it reads the groups at its start only.

**Verified.** 2027-01-02: `seal_tests`, 11 of 11: the rules, and with the real NRF, UDR, UDM and NEF that a 5G LAN group and its change are in the subscriber data, that another application function gets 403, that the group stays when the NEF cannot be reached, and that it ends after a restart of the NEF. The charge of a request reaches a scripted CHF. All 53 NEF and PATCH tests of `integration_tests` pass. `scripts/test/node-config-cluster.py`: 89 of 89; a running SEAL server takes new services and refuses two users with one ID. Not tried: data between two phones of such a group.
