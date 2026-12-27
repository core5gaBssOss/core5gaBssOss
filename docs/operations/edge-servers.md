# Servers near the phone

With the EASDF (`nfs/easdf`, ADR-0913, TS 23.548) a phone that asks for a name gets the server near it, and its traffic with that server
leaves the network there. Other traffic goes the central way.

## Set up a site

1. Put a UPF at the site. In its settings, name the site in `served_slices`, `dnns`, `dnais`, for example `"dnais": ["site-1"]`. Give it a
   higher `priority` value than the central UPF, so that sessions are still anchored there.
2. EASDF: put the DNS servers of the network in `dns_servers`, and the address ranges of your phones in `phone_networks`. As shipped there
   is no DNS server, and no name resolves.
3. SMF: set `edge_discovery` (operator screens, network function SMF, "Servers at the edge (N88)"):

```json
"edge_discovery": {
  "easdf_base_url": "https://easdf:7841",
  "dnns": ["internet"],
  "sites": [{
    "dnai": "site-1",
    "domains": ["video.example"],
    "servers": ["203.0.113.0/28"],
    "client_subnet": "198.51.100.0/24",
    "rating_group": 2
  }]
}
```

| Setting | Meaning |
|---|---|
| `domains` | These names and all below them |
| `servers` | The application's servers at the site. Only an answer with one of these addresses opens the way there |
| `client_subnet` | What the application's DNS server is told instead of the phone's address. It must know this network as the site |
| `dns_servers` | DNS servers of the site, if it has its own |
| `rating_group` | One for each site, not used for anything else, with a price in the product catalogue. |
| `five_qi`, `priority_level` | The quality of the flow |

The settings are read at the start. A change needs a restart of the SMF or the EASDF.

The phone must be able to reach the EASDF at port 53 (UDP and TCP) through the central UPF, and the EASDF needs a route back to the phones.
A phone with a DNS server of its own, or with DNS over HTTPS, does not use the EASDF.

## Data networks without sites

`dns` in the settings of the SMF has the DNS servers for each data network, for example `"dns": {"internet": ["192.0.2.53"]}`. Phones that
ask for a DNS server get them.

## When something is wrong

| What you see | Look at |
|---|---|
| No name resolves | `dns_servers` of the EASDF; the route from the EASDF to the phones. `easdf_dns_queries_total` (port 9538) with `result="not_a_phone"`: `phone_networks` |
| The phone gets the central server | The application's DNS server does not know `client_subnet`, or the site has no UPF in reach (the log of the SMF: "uplink classifier") |
| The first answer takes `smf_answer_time_ms` | The SMF did not open the way in time; its log has the reason. The traffic takes the central way |
| The right server, but no traffic | The CHF granted nothing for the rating group of the site (its log): check the price and the balance |
