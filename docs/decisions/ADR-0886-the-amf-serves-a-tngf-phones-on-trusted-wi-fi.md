## ADR-0886: The AMF serves a TNGF: phones on trusted Wi-Fi

**Date:** 2026-12-24. **Status:** Accepted. Part of gap NWA-02 of ADR-0860, which stays open until a phone has registered over
simulated Wi-Fi (see "Not done").

**Context.** With ADR-0884 the AMF takes an N3IWF, for Wi-Fi that the operator does not trust. On its own or a partner's Wi-Fi
the phone comes through a TNGF (TS 23.501 4.2.8.2): the 5G keys also protect the Wi-Fi link. To the AMF the two are alike.

**Decision.**

- **The AMF takes a TNGF as RAN node**, by the GlobalTNGF-ID in its NG Setup (TS 38.413 9.3.1.161). Everything of ADR-0884
  applies: access type non-3GPP, its own NAS connection number, the key alone in the context setup, no paging, no handover.
- **RAT type `TRUSTED_N3GA`** for its sessions, `WLAN` as before for an N3IWF. TS 29.571 has `TRUSTED_WLAN` too, but the
  AMF cannot see from N2 that the access is a WLAN.
- **Lawful interception and the session get the location**: the phone's address at the TNGF and the access point. TS 38.413
  leaves the contents of the TNAP ID open: one of six octets is taken for the BSSID, another one is left out.

**Rejected alternatives.**

- `TRUSTED_WLAN` for every TNGF: wrong for one that serves another kind of access.

**Not done (disclosed).**

- `scripts/test/tngf-in-containers.sh` (free5GC's phone, `hostapd`, the kernel's simulated radio) is written and was **not
  run**: it needs the module `mac80211_hwsim`, which only the administrator of the machine can load.
- TWIF (Wi-Fi devices without NAS) and W-AGF (fixed lines) are not served.
- One access at a time, as in ADR-0884.

**Verified.** `tests/conformance/test_li_amf_location.cpp`: location out of a UserLocationInformationTNGF, with and without a
BSSID. The conformance tests pass. The NG Setup and the RAT type of a TNGF have no test before the one above has run.
