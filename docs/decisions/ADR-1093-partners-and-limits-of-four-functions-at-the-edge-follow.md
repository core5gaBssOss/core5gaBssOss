## ADR-1093: Partners and limits of functions at the edge follow the settings

**Date:** 2027-01-02. **Status:** Accepted (point 9 of ADR-1024).

**Context.** ADR-1022 lets a program take a new setting while it runs. 13 programs could not do that for any setting. In seven of them an operator changes lists and limits often: a new Wi-Fi partner, a new S-CSCF, a new application, a larger number of recipients. A restart there ends logins, calls or discoveries that are under way.

**Decision.** From the next request on, these follow the settings:

| Function | Settings |
|---|---|
| NSWOF (Wi-Fi logins) | `wlan_peers`, `home_plmns`, `login_seconds`, `max_logins`, `session_seconds` |
| I-CSCF | `scscfs`, `sip_trusted_networks` |
| 5G DDNMF (ProSe) | `applications`, the minutes of announcing, monitoring and matching, `max_offset_seconds`, `match_report_max_age_seconds` |
| MMSC | `max_recipients`, `max_content_octets`, the validities, `acknowledge_seconds`, `message_id_domain` |

| IMS gateway (call charging) | `rating_group`, `requested_seconds`, `reauthorise_before_seconds`, `charge_terminating`, `continue_uncharged`, `max_calls`, `sip_trusted_networks` |
| N3IWF and TNGF (Wi-Fi gateways) | `max_phones`, `cookie_threshold`, the times and repetitions of IKE, `narrow_traffic_selectors`; the TNGF also `access_points` |

A value that cannot be used is refused, the program says so on the console, and goes on with the one before.

**Rejected alternatives.**

- *All settings of these programs.* Addresses, ports and threads belong to sockets that are open. They need a restart, which the console shows.
- *Closing the connection of a WLAN partner that is taken out.* It would end the logins of its phones at that moment. It cannot connect again.

**Limits.**

- `max_content_octets` above the value at the start needs a restart, because the listener for phones was opened with that size. The console says so. Until then the other limits of the MMSC wait with it, because they are taken together.
- A call that is under way keeps its rating group. A login through an access point that is taken out gets no answer any more.
- Algorithms, areas and addresses of the N3IWF and the TNGF need a restart.
- What a phone got stays valid for its time: a ProSe code of an application that was taken out, a Wi-Fi session.
- The charging settings of the MMSC and the DDNMF still need a restart.
- The LI MDF and MDF3, the MCP server, the console's own server and the measurement simulator still take nothing live. They have identities, addresses and sign-in data that are set at the installation, and a restart of them ends no call, session or login of a customer.

**Verified.** 2027-01-02: `scripts/test/node-config-cluster.py`, 124 of 124: the NSWOF, I-CSCF, DDNMF, MMSC, IMS gateway and TNGF each take a good change while they run, and refuse a wrong one. `nswof_tests` (12), `icscf_proxy_tests` (21), `ddnmf_tests` (15), `mmsc_tests` (13), `imsgwf_tests` (16) and `non3gpp_gateway_tests` (26) pass. Not tried: a running N3IWF, which has the same code as the TNGF; and a change while calls, logins or messages are under way on the test machine.
