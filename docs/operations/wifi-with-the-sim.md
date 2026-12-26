# Wi-Fi with the SIM

The NSWOF (`nfs/nswof`, ADR-0912, TS 33.501 annex S) lets phones join a WLAN with their SIM. Their data go to the internet from the WLAN. They
do not pass the 5G core and are not charged there. For access to the 5G core over Wi-Fi see [Non-3GPP access](non-3gpp-access.md).

## Connect a WLAN

1. The controller of the WLAN, or the AAA proxy in front of it, speaks Diameter with the application 16777250 (STa, SWa) to port 5658 of the
   NSWOF, with TLS from the first octet.
2. It has a certificate of the operator's CA with its Diameter identity (Origin-Host) as a name.
3. Put this identity in `wlan_peers` (operator screens, network function NSWOF). Any other peer gets `DIAMETER_UNKNOWN_PEER` (3010).
4. It sends logins with the realm `5gc-nswo.mnc<MNC>.mcc<MCC>.3gppnetwork.org` here.

Access points that only speak RADIUS need a proxy that translates.

`swa_tls: false` switches TLS off. The keys of the phones then cross the network in clear, so do this only inside IPsec.

## Allow it for customers

- `nswoAllowed` in the authentication subscription at the UDR, for one customer.
- `nswo_allowed` under `authentication` in the settings of `provisioning`, for all new customers. As shipped it is off.

A phone has to be told to use 5G NSWO, on the SIM or by the operator.

## What the results mean

`nswof_eap_answers_total` (port 9537) counts the answers by Result-Code:

| Code | Meaning |
|---|---|
| 1001 | A challenge went to the phone |
| 2001 | The phone is in |
| 4001 | Wrong answer, unknown subscriber, no NSWO in the subscription, or an identity that is not for this network |
| 5002 | The answer came too late (`login_seconds`), or after a restart of the NSWOF. The phone tries again |
| 5012 | The AUSF or the UDM did not answer |
| 3004 | Too many logins at the same time (`max_logins`) |
