# specs/tmforum/

TM Forum Open API definitions this repository generates code from or implements by hand (ADR-0558,
ADR-0568, ADR-0611). Each file is copied byte-for-byte from the TM Forum repository named below,
at the commit named, from the file of the same name at that repository's root. They are licensed
under the Apache License 2.0 (`LICENSE`, copied from the TMF640 repository; the `LICENSE` file of
each other repository below is byte-identical to it, SHA-256
`65ac57b1de61ae34baed5b654568d6799f8e5300ab75cf363d4a977b146fa4df`, checked 2026-11-21).

| File | Repository | Commit (date) | SHA-256 |
|---|---|---|---|
| `TMF640-ServiceActivation-v4.0.0.swagger.json` | https://github.com/tmforum-apis/TMF640_ActivationConfiguration | `44d0e9e81f3d27239fa31e4c86b568dd22eeacf1` (2026-08-07) | `9ed4d93bad94fde358aa646e04f0c412e3fcdc8f56e22dc2bf5b7f9a4e39c930` |
| `TMF620-ProductCatalog-v4.1.0.swagger.json` | https://github.com/tmforum-apis/TMF620_ProductCatalog | `24e69f3026f2b514baa27d7206540fc7b55bcb45` (2026-08-07) | `10db69222fcdbeb7e99b423af3e83953bcacc832278af944016cdc05a5ed60cc` |
| `TMF632-Party-v4.0.0.swagger.json` | https://github.com/tmforum-apis/TMF632_PartyManagement | `11c6a0ecf2b9a7007f43e86601b37e45d9f39b1e` (2025-11-07) | `866d72c02e3dc1e4baffb8db733b99fd2554ddc822bee6a020287037c33240af` |
| `TMF651-Agreement-v4.0.0.swagger.json` | https://github.com/tmforum-apis/TMF651_AgreementManagement | `008dae3a3f929c97a34f767d051981aadb285b6c` (2026-08-07) | `b55f1514d566c7dee1b08b2a81a3b6e2292f9da079041bc3a3ca12eb2a0fb88a` |
| `TMF654-PrepayBalance-v4.0.0.swagger.json` | https://github.com/tmforum-apis/TMF654_PrepayBalanceManagement | `562e655d14d796b8380b4e244a5b601f69d60b64` (2026-08-07) | `f397aea173cffeedb0bad4d7dd89ea3e469b881ed6e350828325c3ffa2751920` |

The TMF640 repository also holds `TMF640_Service_Activation_Management_API_v4.0.0_swagger.json`. Its
paths and definitions are identical to the file above (compared 2026-11-07, docs/PROVISIONING_MAPPING.md),
so it is not vendored.

The TMF620, TMF632, TMF651 and TMF654 files were fetched on 2026-11-21 from
`raw.githubusercontent.com` at the commit in their row, which was the head of `main` that day; the
date in brackets is that commit's date. The file itself last changed in an earlier commit
(TMF620 `4a76d6bc`, 2021-05-18; TMF632 `e4642b97`, 2020-10-09; TMF651 `17167ad9`, 2019-12-10;
TMF654 `5be484f9`, 2020-10-09). The git blob SHA-1 of each copy equals the one the GitHub contents
API reports for that path at that commit. These four are used by hand-written handlers in
`bss/` and `libs/bss-sid` today, not by `tmf_generated` (ADR-0611).

Each of those repositories also holds a `TMFnnn_<Name>_API_v4.x.x_swagger.json` copy
(`TMF620_Product_Catalog_Management_API_v4.1.0_swagger.json`,
`TMF632_Party_Management_API_v4.0.0_swagger.json`,
`TMF651_Agreement_Management_API_v4.0.0_swagger.json`,
`TMF654_Prepay_Balance_Management_API_v4.0.0_swagger.json`). At the same commits their `paths` and
`definitions` are identical to the file vendored here (compared 2026-11-21, ADR-0611), so they are
not vendored.

Added on 2026-12-31 for the data model (`tools/nrm/config_model.py`, ADR-1047); no code is generated from them
and no server of ours answers these APIs because of them. Each is the newest `*swagger.json` at the root
of its repository, fetched from the head of its default branch, whose licence GitHub reports as Apache-2.0.
Among the 97 repositories of `tmforum-apis` there is none for TMF723 and TMF727 (looked at that day). TMF727
v4.0 is in the directory on www.tmforum.org, which refuses automated downloads (403): its file has to be
downloaded in a browser. Nothing is modelled from those two yet.

| File | Repository | Commit (date) | SHA-256 |
|---|---|---|---|
| `TMF622_Product_Ordering_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF622_ProductOrder | `a3825f95248eb04fb1c7e2321305bc99631168a4` (2026-08-07) | `c4272dcf9ee9e405e1049f2a0b69a0a3149e7328fb172b7f69b77f7f197950ef` |
| `TMF629_Customer_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF629_CustomerManagement | `f60fa840989b88d27fdd0a397c7923f19c9d8168` (2026-08-07) | `108415e583c89be2668a1259ceafcdf42009c88fb07c1203581d1ec0397d3b8c` |
| `TMF633_Service_Catalog_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF633_ServiceCatalog | `59fd9d082059df75652ca4be408d6a702487a571` (2026-08-07) | `b3cfdcb277b3adfa08b4a00f8ca3050a7e7529a54fe2ce2f062b945e5a5484f3` |
| `TMF635_Usage_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF635_UsageManagement | `82ea3c6415351b1725b4fd94bcd80ca08425425f` (2026-08-07) | `e0d607c44b51078311de70cbc6b96429af21016cd6ff09ace4549e4f2d3ce14c` |
| `TMF637_Product_Inventory_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF637_ProductInventory | `f598b4a02186071f2794b8f9b4f6904ef0a8aa52` (2026-08-07) | `ab24403bf2b9fa6f122acad55042bb3cde0112ca2c84c614d74c6133708feded` |
| `TMF638_Service_Inventory_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF638_ServiceInventory | `50fc82942e423c81896362d1ab9847f7c918cf7f` (2026-08-07) | `eab9a3bbcbe1d0f25905563a2298d899811d318006a1c5942693db206620223f` |
| `TMF639_Resource_Inventory_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF639_ResourceInventory | `2693a854940de3c6e15b1aade24f981d94b75d3a` (2026-08-07) | `ec000fbcd157aa650d7816f87eab8e42343f3385301d9a64241f73ef08d47d32` |
| `TMF641_Service_Ordering_Management_API_v4.1.0_swagger.json` | https://github.com/tmforum-apis/TMF641_ServiceOrder | `b366ee4ffcdcb57cda6b184a8a8d0eac18bd5704` (2026-08-15) | `4509e2416cc6f27c011fdf9492e14be16a8c1cfc887c3686331401c3251aa507` |
| `TMF652_Resource_Order_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF652_ResourceOrderManagement | `bad673d1b9c7903d607de4fbf00cbe0531d2f861` (2026-08-07) | `61b8c7894209515436f7b1b63d377fb86add18bdc57ac7e566bb14c605a1df44` |
| `TMF666_Account_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF666_AccountManagement | `8b9c4f62cbf8c41f5b71f5836f48486a3fd856b8` (2026-08-07) | `36ea91d1a267a63ad4d15afb96304d64135b13ffae6ba9b0189ad0bb777e8fa4` |
| `TMF676_Payment_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF676_PaymentManagement | `1de83fd2dc6d09e250c9d1ca7abf3b1b93688d9f` (2026-08-07) | `a7d048d200716e3b91ae8badd3d895d12d9f74a6cec5493e1c1deea565eda0d5` |
| `TMF678_Customer_Bill_Management_API_v4.0.0_swagger.json` | https://github.com/tmforum-apis/TMF678_CustomerBill | `6d1628e7ac15f077083216f9bccd469e9f1af74f` (2026-08-07) | `c1cb4d44c0fd5939a5696f6de5d4358a7b6a054771fea7fe8468029f3b19c364` |
| `TMF688-Event-v4.0.0.swagger.json` | https://github.com/tmforum-apis/TMF688-Event | `a88d5266404d6b1f38504a9bdc149d636ccf4ab2` (2020-10-09) | `802dc890a003cc3fcb334b9ac8d43419c3346a17989544e4c600604053ab96a9` |
