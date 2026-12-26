# Applications that know the customer by the SIM

The GBA BSF (`nfs/gba-bsf`, ADR-0911, TS 33.220) lets an application of the operator recognise a customer without a password. The phone
proves its SIM to the BSF once, over any network, also Wi-Fi. From this both sides get a key, and each application gets one of its own.
AKMA (`nfs/aanf`, ADR-0906) does the same after a 5G registration; GBA also works for a phone that is not registered in 5G.

## The way of a key

1. The phone sends a request to the BSF, port 7838 (Ub), and answers the challenge with its SIM.
2. The BSF takes the vector for it from the HSS (N65), or from the UDM (N68) when the HSS does not know the subscriber.
3. The phone goes to the application and gives the transaction identifier (B-TID) as its user name and the key as its password.
4. The application asks the BSF for the key (N66).

Port 7838 is plain HTTP, as TS 24.109 has it. No key crosses it. The names in `bsf_names` have to lead there, in the DNS of the operator.

## Let an application in

Operator screens, network function GBA-BSF, `nafs`. One entry for each application:

| Setting | Meaning |
|---|---|
| `certificate_name` | Common name, or a DNS name, in the certificate it connects with |
| `fqdns` | The names it may ask keys for. A key is for one name |
| `gs_ids` | The services whose user security settings (GUSS) it may see |
| `required_gs_ids` | A subscriber without settings for these gets no key there (403) |
| `private_identity` | It may learn the private identity, with the IMSI in it |
| `push` | It may push keys (N67) |

An application that is not in the list gets 403.

## Subscribers

A subscriber at the UDM needs nothing more. One at the HSS needs `gba` in its entry of `subscribers`: `impi`, `msisdn` for pushes, and
`guss` with the user security settings (`Guss` in `TS29562_Nhss_gbaSDM.yaml`), where a key lifetime of its own can be, too.

## Push a key

An application can also begin (TS 33.223). For the self-care site a messaging system in `push_callers` of `akma-af` asks:

```sh
curl --http2 --cacert certs/ca/ca.crt --cert certs/<system>/cert.pem --key certs/<system>/key.pem \
  -H 'content-type: application/json' https://127.0.0.1:7839/gba-push/v1/keys -d '{"msisdn": "9997000000101"}'
```

The answer has `gbaPushInfo`, in hexadecimal, and `expires`. The messaging system brings `gbaPushInfo` to the phone, which derives the key
from it and signs in with the P-TID in it as its user name. This request is our own; 3GPP does not define one. We do not send the message
ourselves: TS 24.109 annex J sends it by WAP Push, and its code for the content type is still "to be added".

## When something fails

- After a restart of the BSF all phones bootstrap again; they do this by themselves when an application answers 401.
- `gba_bsf_ub_requests_total` and `gba_bsf_naf_requests_total` (port 9536) show the results.
- HSS or UDM do not answer: the phone gets 503, nothing is remembered.
- A SIM whose sequence number is out of step corrects it in the same exchange.
