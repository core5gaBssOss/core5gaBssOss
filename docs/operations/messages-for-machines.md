# Messages for machines

An application sends to one address (`nfs/msgin5g`, ADR-1107) and names the recipient. The gateway (`nfs/msggw`) brings the message there.

| Recipient | `addrType` | `addr` | It arrives as |
|---|---|---|---|
| A phone | `UE` | `<number>@<sms_domain>` | an SMS from the number of the application |
| Another device | `UE` | `<anything>@<domain of its platform>` | a request to that platform |
| An application | `AS` | its service ID | a request to the `targetUri` it registered |
| A group | `GROUP` | `valGroupId` at the SEAL server | each member gets it in its own way |
| Who wants a topic | `TOPIC` | the topic | the same |
| Everyone in an area | `BC` | the `area_id` | a public warning on all phones there |

## What the operator sets

On the screen **MSGin5G Server**:

1. `applications`: the service ID, who it is (the NF instance ID in its token or a name in its certificate), and to whom it may send.
2. `networks`: one entry for the phones (`L3G`, the gateway's `sms_domain`) and one for each platform (`N3G`). The address is that of the
   gateway, the caller is `msggw`.
3. `broadcast_gateway`: the address of the gateway, if there are messages to areas.
4. `exposure_charging`: on, for the price. The price is an offering with rating group 37.

On the screen **Message Gateway**: the number of each application, the platforms, and the areas. On the screen of the **SMS centre**, the same
numbers in `application_numbers`, each with the address `https://<gateway>:7870/msggw/v1/sms`; this one needs a restart.

For groups, the users of the SEAL server need their service ID as `val_ue_id` or `val_user_id`, and the SEAL server has to know the message
server as one of the `servers` of a service. Its NF instance ID is on the NRF's screen
and stays the same after a restart. For areas, `cbe_names` of the CBCF has to have `msggw`. Everybody in the area then gets a warning with
the sound that phones have for it: set an area only for an application that may warn.

## For an application

With a token of the NRF for `msgs-asregistration` and `msgs-msgdelivery` (target type `AF`):

```sh
curl ... https://msgin5g:7869/msgs-asregistration/v1/registrations -d '{"asSvcId": "water", "targetUri": "https://water.example/in"}'
curl ... https://msgin5g:7869/msgs-msgdelivery/v1/deliver-as-message -d '{
  "oriAddr": {"addrType": "AS", "addr": "water"}, "destAddr": {"addrType": "UE", "addr": "pump-7@meters.example"},
  "msgId": "5f2c", "payload": "close", "delivStReqInd": true, "stoAndFwInd": true}'
```

The answer has no `status` when the gateway has taken the message or it is on its way to a group, `DELY_STORED` when it is kept, and
`DELY_FAILED` with the reason. With `delivStReqInd` a report comes to `targetUri` for each recipient. For an SMS, that is when the phone has it.

## For the platform of devices

3GPP leaves this interface open, so it is our own. Both sides know each other by their certificates.

- It gets `POST <its url>` with `to`, `from`, `from_type`, `id`, `payload`, `report`, and `segment` if the message is a part of one. Any 2xx
  takes it. A 4xx refuses it for good, anything else means later.
- It sends `POST https://msggw:7870/msggw/v1/messages` with `from`, `to`, `id`, `payload`, and if wanted `to_type` (`AS` as when absent),
  `report` and `keep`.
- If `reports` is set for it, it sends `POST https://msggw:7870/msggw/v1/reports` with `from`, `to`, `id`, `delivered` and `why` when a device
  has a message. If it is not set, taking the message counts as delivery.

## When something fails

Messages and reports that wait are in Valkey and outlive a restart. A message waits until its `exprTime`, at most `max_store_seconds`; then
the sender hears that it failed. `msgin5g_deliveries_total` and `msggw_messages_total` count what was delivered, kept and lost.
