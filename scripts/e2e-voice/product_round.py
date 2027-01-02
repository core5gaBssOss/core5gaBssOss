#!/usr/bin/env python3
"""The product round of a load run (ADR-0967, ADR-0968): every product, case by case, for many customers at once.

  product_round.py shared-balances --first-imsi N         SQL for the balances that families and departments share
  product_round.py run    --first-imsi N --first-msisdn N --out expected.json [--each 100]
  product_round.py check  --expected expected.json --cdrs cdrs.tsv --balances balances.tsv
  product_round.py shared-bills --expected expected.json --period-start S --period-end S [--bills 100]
  product_round.py bills  --first-imsi N --count N --cdrs bills.tsv --period-start S --period-end S [--bills 100]

Each case of CASES is charged for --each consumers and --each enterprise customers. An enterprise pays half of the
consumer price, so a customer who gets the price of the other segment is found. `run` makes the offerings in the product
catalogue, orders the customers and charges them at the CHF, as the SMF, a P-GW, an IMS node, the SMSF, the MMSC, the EES,
the 5G DDNMF or the NEF does; no phone and no other NF takes part. In real use edge services, nearby discovery and API
calls charge an account of a business partner; here a customer stands in for it.

Half of the customers of each case are prepaid and half are postpaid, of both segments (--each of at least 2), except in
the shared cases and those with a limit: there all pay from a balance. In the shared cases customer k of each case is a
member of family k or department k, and all members pay from one balance.

Run the SQL of `shared-balances` on the charging database first. Take IMSIs and numbers that no customer has: the round
uses 2 x --each for each case, from the first ones up. No NF needs new settings or a restart: the CHF reads the catalogue
again after `catalog_snapshot_refresh_interval_seconds` (--wait). It stops at
the first wrong answer and names the customer; what was charged until then stays, so a second attempt needs other IMSIs.

`check` compares each charge with the one written in CASES. cdrs.tsv, from Doris (mysql -N):
  SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation
  FROM cdr WHERE operation IN ('Release', 'Event') AND subscriber_identifier BETWEEN (the range `run` prints)
balances.tsv, from PostgreSQL, is the one of check_charges.py.

`shared-bills` makes the bills of the first --bills families and departments (the CHF finds the people by the shared
balance) and one for a company with all those departments.

`bills` makes the bill of the first --bills enterprise customers of the main run that have a charge, and compares its amount
and its lines with their CDRs. bills.tsv, from Doris, for the same period:
  SELECT subscriber_identifier, COUNT(*), SUM(CAST(reserved_cost AS DECIMAL(27,9))) FROM cdr
  WHERE operation IN ('Release', 'Event') AND reserved_cost IS NOT NULL
  AND invocation_time_stamp >= S AND invocation_time_stamp < S GROUP BY subscriber_identifier

Exits with 1 when something differs. CERT_DIR, NRF_BASE, CHF_BASE, CATALOG_BASE and PROVISIONING_BASE as in the
other scripts here; CHF_DIAMETER (default 127.0.0.1:3868); CHF_CAP (default 127.0.0.1:2905, SCTP).
"""
import argparse
import collections
import datetime
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

import roaming_sessions as rs
import seed_bundles as sb

START = 1000.0  # EUR on each prepaid or shared balance
TOLERANCE = 1e-5  # EUR
BATCH = 1000
CONSUMER, ENTERPRISE = "CONSUMER", "ENTERPRISE"
SEGMENTS = (CONSUMER, ENTERPRISE)
FACTOR = {CONSUMER: 1.0, ENTERPRISE: 0.5}
UPF_A, UPF_B, UPF_C = ("00000000-0000-4000-8000-00000000%s" % n for n in ("a0a0", "b0b0", "c0c0"))
DATA, SMS, MMS, EDGE, NEARBY, API, VONR, VOLTE = 1, 5, 6, 7, 8, 9, 12, 13  # the operator's own rating groups
CALL_2G, CALL_3G = 20, 21  # the CAMEL service keys
# APIs with a price of their own (`rating_groups` in `exposure_charging` of config/nef.json, ADR-0981; the last two of
# config/uae.json, ADR-0996, and config/vae.json, ADR-0997). 20 and 21 are those of CAP.
TAGS, DRONES, VEHICLES, ANALYTICS, PARTNERS, DRONE_TRAFFIC, CONNECTED, GROUPS, PLACES, QUALITY, WATCH, KEYS, GROUP_IDS, BROADCASTS, ON_AIR, STREAM, PLANNED, CARDS, MESSAGES, LIVE_APPS, PRIVATE_SMS, MACHINES, APP_CALLS = 14, 15, 16, 17, 18, 19, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38
API_NAMES = {API: "3gpp-as-session-with-qos", TAGS: "3gpp-aiot", DRONES: "3gpp-uav-fa",
             VEHICLES: "3gpp-service-parameter", ANALYTICS: "3gpp-analyticsexposure",
             PARTNERS: "3gpp-monitoring-event", DRONE_TRAFFIC: "uae-ntz", CONNECTED: "vae-message-delivery",
             GROUPS: "ss-gm", PLACES: "ss-lr", QUALITY: "ss-nra",  # config/seal.json, ADR-1088, 1090, 1091
             WATCH: "ss-nrm", KEYS: "ss-kir",  # config/seal.json, ADR-1091, 1092
             GROUP_IDS: "3gpp-mbs-tmgi", BROADCASTS: "3gpp-mbs-session",  # ADR-1094, 1095
             PLANNED: "nmbsf-mbs-ud-ingest",  # config/mbsf.json, ADR-1099
             CARDS: "3gpp-ims-pp", MESSAGES: "3gpp-mbs-group-msg",  # ADR-1102, 1103
             LIVE_APPS: "3gpp-ims-sm",  # ADR-1105
             MACHINES: "msgs-msgdelivery",  # config/msgin5g.json, ADR-1107
             APP_CALLS: "mmtel-dcappcall",  # config/mmtel.json, ADR-1108
             ON_AIR: "3gpp-mbs-session"}  # its notifications, "3gpp-mbs-session:NOTIFICATION" (ADR-1096)
MB, GB, MINUTE, HOUR = 1000000, 1000000000, 60, 3600
# The largest data grant of the CHF (`max_volume_grant_megabytes`, ADR-0970; 0: no limit). A session reports at each.
GRANT = int(os.environ.get("CHF_MAX_VOLUME_GRANT_MEGABYTES", "512")) * MB or 10 ** 18
# S-NSSAIs. The slice types 1 to 5 are eMBB, URLLC, MIoT, V2X and HMTC (TS 23.501 table 5.15.2.2-1); the differentiators
# are the operator's.
S1, S2, S3 = ({"sst": 1, "sd": "00000%d" % n} for n in (1, 2, 3))
URLLC, IOT, V2X, HMTC, OWN = ({"sst": n} for n in (2, 3, 4, 5, 128))
WIFI = ["WLAN", "TRUSTED_WLAN"]
PARTNER, OTHER = rs.VISITED, {"mcc": "001", "mnc": "02"}


CHANGES = sb.ORDERS.replace("customerOrder", "customerChange")
# Bought for a time next to the customer's own product, for one price: {offering: (days, EUR)} (ADR-0986).
PASSES = {"day pass, one price": (1, 3.0), "7-day pass, one price": (7, 10.0), "30-day pass, one price": (30, 30.0),
          "drone day pass, one price": (1, 8.0), "event pass, one price": (1, 6.0), "travel pass, one price": (7, 15.0)}
OWN_PRODUCT = "Data 10 GB"


# ADR-0987. The most that a company, its department and the employee may spend here, in EUR for a consumer (a family, its
# children and the child). A session holds a grant of 512 MB more than it used, so 500 MB need EUR 0.712 for a while.
LIMITED = "company limits"
LEVELS = ("company", "department", "employee")
FITS, TOO_LITTLE = 1.0, 0.1


# What the phone may have once this many EUR are spent in the month: `policy_counters` of config/chf.json with
# `policy_counter_actions` of config/pcf.json. The offering names the network profile with that counter (ADR-0988).
SPEED = "speed steps"
SPEED_STEPS = ((10, "100 Mbps"), (20, "10 Mbps"), (30, "1 Mbps"))
PROFILES = {SPEED: "rfs-5g-data-speed-limit"}
PCF = os.environ.get("PCF_URL", "https://127.0.0.1:7783") + "/npcf-smpolicycontrol/v1/sm-policies"


def p(name, rating_group, amount, unit, eur, scope=None, pooling=None, at_once=1, share=None):
    """at_once: how many of these units the CHF grants together (`unitsPerGrant`, ADR-0989). share: percent for the person whom
    a request is about (`personSharePercent`, ADR-1001)."""
    return {"name": name, "rating_group": rating_group, "per": [amount, unit], "eur": eur, "pooling": pooling, "at_once": at_once, "share": share,
            **({"scope": scope} if scope else {})}


def gb(name, eur, scope=None):
    return p(name, DATA, 1, "GB", eur, scope)


# Consumer prices. A scoped price stands before the general one of the same offering: the first that fits is taken.
OFFERINGS = {
    LIMITED: [gb("1 GB", 1.0), p("drone request", DRONE_TRAFFIC, 100, "unit", 10.0),
              p("vehicle message", CONNECTED, 100, "unit", 5.0), p("tag request", TAGS, 100, "unit", 2.0),
              p("SMS", SMS, 100, "unit", 5.0), p("MMS", MMS, 100, "unit", 10.0), p("edge request", EDGE, 100, "unit", 2.0),
              p("nearby match", NEARBY, 100, "unit", 4.0), p("API call", API, 100, "unit", 1.0)],
    SPEED: [gb("1 GB", 10.0)],
    "24-hour pass": [p("24 hours", DATA, 1, "DAY", 2.4)],
    "1-hour pass": [p("1 hour", DATA, 1, "HOUR", 0.6)],
    "7-day pass": [p("7 days", DATA, 7, "DAY", 14.0)],
    "Data 10 GB": [p("10 GB", DATA, 10, "GB", 10.0)],
    "Data 100 MB": [p("100 MB", DATA, 100, "MB", 1.0)],
    "price per data network": [gb("internet", 2.0, {"dnnId": "internet"}), gb("voice network", 1.0, {"dnnId": "ims"}),
                               gb("company networks", 0.4, {"dnnId": ["office", "factory"]}), gb("other networks", 4.0)],
    "price per UPF": [gb("UPF A", 1.0, {"uPFID": UPF_A}), gb("UPF B", 2.0, {"uPFID": UPF_B}), gb("other UPFs", 6.0)],
    "price per slice": [gb("broadband", 2.0, {"sNSSAI": S1}), gb("premium broadband", 3.0, {"sNSSAI": S2}),
                        gb("low latency", 10.0, {"sNSSAI": URLLC}), gb("IoT", 0.4, {"sNSSAI": IOT}),
                        gb("vehicles", 6.0, {"sNSSAI": V2X}), gb("machines", 8.0, {"sNSSAI": HMTC}),
                        gb("operator's own", 5.0, {"sNSSAI": OWN}), gb("other slices", 4.0)],
    "two slices, one price": [gb("company slices", 1.2, {"sNSSAI": [S1, S2]}), gb("other slices", 3.0)],
    "slice and data network": [gb("company network", 0.8, {"sNSSAI": S1, "dnnId": "office"}), gb("elsewhere", 2.4)],
    "calls on a slice": [p("voice slice", VONR, 100, "MIN", 1.0, {"sNSSAI": S2}), p("other slices", VONR, 100, "MIN", 3.0)],
    "price per access": [gb("Wi-Fi", 0.4, {"ratType": "WLAN"}), gb("trusted Wi-Fi", 0.6, {"ratType": "TRUSTED_WLAN"}),
                         gb("4G", 1.2, {"ratType": "EUTRA"}), gb("RedCap", 0.8, {"ratType": "NR_REDCAP"}),
                         gb("fixed line", 0.2, {"ratType": "WIRELINE"}), gb("satellite", 20.0, {"ratType": ["NR_LEO", "NR_GEO"]}),
                         gb("5G", 2.0)],
    "roaming": [gb("partner, on Wi-Fi", 3.0, {"servingCNPlmnId": PARTNER, "ratType": WIFI}),
                gb("partner network", 5.0, {"servingCNPlmnId": PARTNER}), gb("abroad", 20.0, {"roaming": True}),
                gb("home", 1.0, {"roaming": False})],
    "calls": [p("VoNR", VONR, 1, "MIN", 0.06, {"protocol": "Ro"}, at_once=5),
              p("VoLTE", VOLTE, 1, "MIN", 0.03, {"protocol": "Ro"}, at_once=5)],
    "2G and 3G calls": [p("2G", CALL_2G, 1, "MIN", 0.08, at_once=5), p("3G", CALL_3G, 1, "MIN", 0.05, at_once=5)],
    "data, minutes and SMS as one": [p("5 GB", [DATA, VONR, SMS], 5, "GB", 10.0,
                                       pooling={"octetsPerSecond": 100000, "octetsPerServiceUnit": 1000000})],
    "SMS 100": [p("SMS", SMS, 100, "unit", 4.0)],
    "MMS 100": [p("MMS", MMS, 100, "unit", 6.0)],
    "edge services": [p("request", EDGE, 1000, "unit", 20.0)],
    "nearby discovery": [p("match", NEARBY, 100, "unit", 2.0)],
    "API calls": [p("call", API, 1000, "unit", 4.0)],
    "4G data": [gb("company access point", 1.0, {"protocol": "Gy", "Gy.Called-Station-Id": "office"}),
                gb("4G", 3.0, {"protocol": "Gy"}), gb("5G", 9.0)],
    "tracking of goods": [p("request", TAGS, 100, "unit", 5.0)],
    "drone services": [p("request", DRONES, 100, "unit", 10.0), gb("data of a drone", 4.0, {"sNSSAI": URLLC}), gb("other data", 2.0)],
    "vehicle services": [p("request", VEHICLES, 100, "unit", 8.0), gb("data of a vehicle", 3.0, {"sNSSAI": V2X}),
                         gb("other data", 2.0)],
    "analytics": [p("request", ANALYTICS, 1000, "unit", 50.0)],
    "partner applications": [p("call", PARTNERS, 500, "unit", 15.0)],
    "drone traffic management": [p("request", DRONE_TRAFFIC, 200, "unit", 24.0)],
    "connected vehicle services": [p("request", CONNECTED, 500, "unit", 20.0)],
    "team groups": [p("request", GROUPS, 200, "unit", 6.0)],
    "fleet places": [p("report", PLACES, 500, "unit", 10.0)],
    "team video and night data": [p("request", QUALITY, 50, "unit", 15.0)],
    "speed watch": [p("report", WATCH, 300, "unit", 6.0)],
    "team keys": [p("request", KEYS, 100, "unit", 4.0)],
    "broadcast group": [p("request", GROUP_IDS, 100, "unit", 10.0)],
    "broadcast session": [p("request", BROADCASTS, 100, "unit", 50.0)],
    "broadcast on the air": [p("report", ON_AIR, 50, "unit", 50.0)],
    "broadcast data": [p("data to all", STREAM, 1, "GB", 20.0)],
    "planned broadcast": [p("broadcast", PLANNED, 20, "unit", 100.0)],
    "company card": [p("card", CARDS, 20, "unit", 200.0)],
    "group message": [p("message", MESSAGES, 50, "unit", 100.0)],
    "live app": [p("live app", LIVE_APPS, 100, "unit", 50.0)],
    "private SMS": [p("private SMS", PRIVATE_SMS, 100, "unit", 1.0)],
    "machine message": [p("machine message", MACHINES, 100, "unit", 2.0)],
    "app call": [p("app call", APP_CALLS, 100, "unit", 20.0)],
    "day pass, one price": [gb("data", 0.0)],
    "7-day pass, one price": [gb("data", 0.0)],
    "30-day pass, one price": [gb("data", 0.0)],
    # Only the drone's slice and its requests are in the pass; other data has the price of the customer's own product.
    "drone day pass, one price": [p("request", DRONE_TRAFFIC, 100, "unit", 0.0), gb("control link", 0.0, {"sNSSAI": URLLC})],
    "event pass, one price": [gb("premium slice", 0.0, {"sNSSAI": S2}), p("nearby match", NEARBY, 100, "unit", 0.0),
                              p("edge request", EDGE, 100, "unit", 0.0)],
    "travel pass, one price": [gb("data abroad", 0.0, {"roaming": True})],
    # One balance for the people and the things of a company.
    "smart company": [gb("Wi-Fi data", 0.2, {"ratType": WIFI}), gb("data", 0.8), p("calls", VONR, 100, "MIN", 2.0),
                      p("drone request", DRONE_TRAFFIC, 100, "unit", 9.0), p("vehicle message", CONNECTED, 1000, "unit", 25.0),
                      p("tag request", TAGS, 1000, "unit", 20.0), p("API call", API, 100, "unit", 1.0)],
    "drone delivery": [p("control link by the hour", DATA, 1, "HOUR", 6.0, {"sNSSAI": URLLC}),
                       p("flight path request", DRONE_TRAFFIC, 100, "unit", 15.0), p("parcel tag", TAGS, 100, "unit", 2.0)],
    "remote driving": [p("driving by the minute", DATA, 60, "MIN", 12.0, {"sNSSAI": V2X}),
                       p("session request", CONNECTED, 100, "unit", 20.0), p("quality request", API, 100, "unit", 10.0)],
    "rescue team": [gb("satellite", 8.0, {"ratType": ["NR_LEO", "NR_GEO"]}), gb("low latency", 5.0, {"sNSSAI": URLLC}),
                    p("drone request", DRONE_TRAFFIC, 100, "unit", 5.0), p("vehicle message", CONNECTED, 1000, "unit", 10.0)],
    "drone operator package": [p("flight information", DRONES, 100, "unit", 8.0), p("traffic management", DRONE_TRAFFIC, 100, "unit", 10.0),
                               p("network forecast", ANALYTICS, 100, "unit", 4.0), gb("control link", 6.0, {"sNSSAI": URLLC}),
                               gb("video", 1.5)],
    "vehicle fleet package": [p("setting", VEHICLES, 100, "unit", 5.0), p("message", CONNECTED, 1000, "unit", 30.0),
                              gb("vehicle data abroad", 10.0, {"sNSSAI": V2X, "roaming": True}),
                              gb("vehicle data", 4.0, {"sNSSAI": V2X}), gb("internet for passengers", 1.0),
                              p("calls from the car", VONR, 100, "MIN", 5.0)],
    "warehouse package": [p("tag request", TAGS, 1000, "unit", 30.0), gb("scanners", 1.0, {"ratType": "NR_REDCAP"}),
                          gb("Wi-Fi", 0.3, {"ratType": WIFI}), gb("factory network", 0.5, {"dnnId": "factory"}),
                          gb("other data", 2.0)],
    "partner package, a price for each API": [
        p("quality", API, 100, "unit", 3.0), p("location", PARTNERS, 100, "unit", 5.0), p("analytics", ANALYTICS, 100, "unit", 2.0),
        p("tags", TAGS, 100, "unit", 4.0), p("vehicle settings", VEHICLES, 100, "unit", 6.0)],
    "all services": [gb("Wi-Fi data", 0.2, {"ratType": WIFI}), gb("4G data", 0.6, {"protocol": "Gy"}), gb("Data", 0.8),
                     p("VoNR", VONR, 100, "MIN", 2.0), p("VoLTE", VOLTE, 100, "MIN", 1.0), p("SMS", SMS, 100, "unit", 3.0),
                     p("MMS", MMS, 100, "unit", 8.0), p("Edge services", EDGE, 100, "unit", 2.0),
                     p("Nearby discovery", NEARBY, 100, "unit", 4.0), p("API calls", API, 100, "unit", 1.0)],
}


def n40(rating_group=DATA, dnn="internet", upf=None, rat=None, slice_=None, serving=None, **used):
    """A PDU session: Create, Updates, Release. used: one unit (totalVolume, time) with its amount at the end. One Update
    reports 40 percent of it; more data than the CHF grants at once (ADR-0970) is reported grant by grant, as the SMF does."""
    (unit, amount), = used.items()

    def reports(more):
        if unit == "totalVolume" and amount > GRANT:
            out = list(range(GRANT, amount, GRANT)) + [amount]
        else:
            out = [amount * 2 // 5, amount]
        for _ in range(more):  # halves the first report
            out.insert(0, out[0] // 2)
        return out

    def body(supi, sequence, more=0):
        used_then = reports(more)
        usage = {"ratingGroup": rating_group, **({"uPFID": upf} if upf else {})}
        if sequence <= len(used_then):
            usage["requestedUnit"] = {}
        if sequence > 1:
            usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, unit: used_then[sequence - 2]}]
        session = {"pduSessionID": 5, "dnnId": dnn, "hPlmnId": rs.HOME, "servingCNPlmnId": serving or rs.HOME,
                   "networkSlicingInfo": {"sNSSAI": slice_ or S1}, **({"ratType": rat} if rat else {})}
        return {"nfConsumerIdentification": {"nodeFunctionality": "SMF"}, "invocationTimeStamp": now(),
                "invocationSequenceNumber": sequence, "subscriberIdentifier": supi, "multipleUnitUsage": [usage],
                "pDUSessionChargingInformation": {"pduSessionInformation": session}}
    return ("session", rating_group, body, len(reports(0)) + 1)


def refused(rating_group=DATA):
    """A PDU session that gets no data, because a limit is reached. charge() ends the run if it is granted some."""
    kind, group, body, last = n40(rating_group, totalVolume=0)
    return (kind, group, body, last, "refused")


def before_served(act):
    """The same event, asked before it is served (IEC): without credit it is refused."""
    kind, group, paid = act

    def body(supi, visit):
        asked = paid(supi, visit)
        units = asked["multipleUnitUsage"][0]["usedUnitContainer"][0]["serviceSpecificUnits"]
        asked["oneTimeEventType"] = "IEC"
        asked["multipleUnitUsage"] = [{"ratingGroup": group, "requestedUnit": {"serviceSpecificUnits": units}}]
        return asked
    return (kind, group, body)


def refused_event(act):
    """An event that a limit does not cover: it gets 403 and costs nothing."""
    return (*before_served(act), "refused")


def event(node, rating_group, units, information):
    """Paid at once, as the SMSF (TS 32.274), the MMSC (TS 32.270), the EES (TS 32.257), the 5G DDNMF (TS 32.277) and the
    NEF (TS 32.254) do."""
    def body(supi, _):
        return {"nfConsumerIdentification": {"nodeFunctionality": node}, "invocationTimeStamp": now(),
                "invocationSequenceNumber": 1, "subscriberIdentifier": supi, "oneTimeEvent": True, "oneTimeEventType": "PEC",
                **information, "multipleUnitUsage": [{"ratingGroup": rating_group, "usedUnitContainer": [
                    {"localSequenceNumber": 1, "serviceSpecificUnits": units}]}]}
    return ("event", rating_group, body)


def sms(units):
    return event("SMSF", SMS, units, {"sMSChargingInformation": {}})


def private_sms(units):
    return event("SMSF", PRIVATE_SMS, units, {"sMSChargingInformation": {"sMMessageType": "DELIVERY"}})  # ADR-1106


def mms(recipients):
    return event("MMS_Node", MMS, recipients, {"mMSChargingInformation": {"messageType": "submission"}})


def edge(units):
    return event("EES", EDGE, units, {"directEdgeEnablingServiceChargingInformation": {
        "aPIName": "eees-easdiscovery", "aPIDirection": "INVOCATION"}})


def nearby(units):
    return event("5G_DDNMF", NEARBY, units, {"proSeChargingInformation": {
        "proseFunctionality": "DIRECT_DISCOVERY", "directDiscoveryModel": "MODEL_A", "proseEventType": "MATCH_REPORT",
        "announcingUeHplmnIdentifier": rs.HOME}})


def broadcast(octets):
    """The data of a broadcast that an MB-SMF reports (TS 32.279), grant by grant. The provider pays, as the tenant."""
    parts = [min(GRANT, octets - at) for at in range(0, octets, GRANT)]
    if len(parts) == 1:
        parts = [octets * 2 // 5, octets - octets * 2 // 5]

    def body(supi, sequence, more=0):
        used = [parts[0] // (more + 1)] * more
        used += [parts[0] - sum(used), *parts[1:]]
        usage = {"ratingGroup": STREAM}
        if sequence <= len(used):
            usage["requestedUnit"] = {}
        if sequence > 1:
            usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, "downlinkVolume": used[sequence - 2]}]
        return {"nfConsumerIdentification": {"nodeFunctionality": "MB_SMF"}, "invocationTimeStamp": now(),
                "invocationSequenceNumber": sequence, "tenantIdentifier": supi, "multipleUnitUsage": [usage],
                "mBSSessionChargingInformation": {"mBSServiceType": "BROADCAST", "mBSSessionID": {
                    "tmgi": {"mbsServiceId": "00000A", "plmnId": rs.HOME}}}}
    return ("session", STREAM, body, len(parts) + 1)


def api_call(units, rating_group=API):
    return event("NEF", rating_group, units, {"nEFChargingInformation": {
        "aPIName": API_NAMES[rating_group], "aPIDirection": "NOTIFICATION" if rating_group in (ON_AIR, PLANNED) else "INVOCATION"}})


def gy(octets, report=GB, apn="internet"):
    """A P-GW's session for 4G data (RFC 8506). It reports after `report` octets, or when the grant is used."""
    return ("diameter", DATA, ("32251@3gpp.org", 421, "!Q", octets, report, avp(30, apn)))


def call(rating_group, seconds):
    """A call that an IMS node charges over Diameter Ro (TS 32.260). It asks again whenever the granted time is used."""
    return ("diameter", rating_group, ("32260@3gpp.org", 420, "!I", seconds, seconds, b""))


def old_call(rating_group, seconds):
    """A 2G or 3G call that an MSC charges over CAP (TS 29.078). It reports whenever the granted time is used."""
    return ("cap", rating_group, seconds)


def avp(code, data):
    if isinstance(data, int):
        data = struct.pack("!I", data)
    elif isinstance(data, str):
        data = data.encode()
    return struct.pack("!IB", code, 0x40) + (8 + len(data)).to_bytes(3, "big") + data + b"\0" * (-len(data) % 4)


def avps(data):
    out, at = {}, 0
    while at + 8 <= len(data):
        code, flags = struct.unpack_from("!IB", data, at)
        size, head = int.from_bytes(data[at + 5:at + 8], "big"), 12 if flags & 0x80 else 8
        if size < head:
            raise SystemExit("the CHF sent a broken AVP")
        out.setdefault(code, data[at + head:at + size])
        at += size + (-size % 4)
    return out


def volume(megabytes, **where):
    return n40(totalVolume=megabytes * MB, **where)


# (case, offering, what the customer does, EUR of a consumer). The amounts are worked out by hand; an enterprise pays half.
CASES = [
    ("1 minute", "24-hour pass", n40(time=MINUTE), 2.4 / 1440),
    ("1 hour", "24-hour pass", n40(time=HOUR), 0.1),
    ("12 hours", "24-hour pass", n40(time=12 * HOUR), 1.2),
    ("24 hours", "24-hour pass", n40(time=24 * HOUR), 2.4),
    ("15 minutes", "1-hour pass", n40(time=15 * MINUTE), 0.15),
    ("60 minutes", "1-hour pass", n40(time=HOUR), 0.6),
    ("1 day", "7-day pass", n40(time=24 * HOUR), 2.0),
    ("7 days", "7-day pass", n40(time=168 * HOUR), 14.0),
    ("1 MB", "Data 10 GB", volume(1), 0.001),
    ("500 MB", "Data 10 GB", volume(500), 0.5),
    ("5 GB", "Data 10 GB", volume(5000), 5.0),
    ("all 10 GB", "Data 10 GB", volume(10000), 10.0),
    ("1 MB", "Data 100 MB", volume(1), 0.01),
    ("50 MB", "Data 100 MB", volume(50), 0.5),
    ("all 100 MB", "Data 100 MB", volume(100), 1.0),
    ("internet, 500 MB", "price per data network", volume(500), 1.0),
    ("voice network, 500 MB", "price per data network", volume(500, dnn="ims"), 0.5),
    ("office, 500 MB", "price per data network", volume(500, dnn="office"), 0.2),
    ("factory, 500 MB", "price per data network", volume(500, dnn="factory"), 0.2),
    ("another network, 500 MB", "price per data network", volume(500, dnn="guest"), 2.0),
    ("UPF A, 500 MB", "price per UPF", volume(500, upf=UPF_A), 0.5),
    ("UPF B, 500 MB", "price per UPF", volume(500, upf=UPF_B), 1.0),
    ("another UPF, 500 MB", "price per UPF", volume(500, upf=UPF_C), 3.0),
    ("broadband 1-000001, 500 MB", "price per slice", volume(500, slice_=S1), 1.0),
    ("premium broadband 1-000002, 500 MB", "price per slice", volume(500, slice_=S2), 1.5),
    ("low latency 2, 500 MB", "price per slice", volume(500, slice_=URLLC), 5.0),
    ("IoT 3, 500 MB", "price per slice", volume(500, slice_=IOT), 0.2),
    ("vehicles 4, 500 MB", "price per slice", volume(500, slice_=V2X), 3.0),
    ("machines 5, 500 MB", "price per slice", volume(500, slice_=HMTC), 4.0),
    ("operator's own 128, 500 MB", "price per slice", volume(500, slice_=OWN), 2.5),
    ("another slice 1-000003, 500 MB", "price per slice", volume(500, slice_=S3), 2.0),
    ("first slice 1-000001, 500 MB", "two slices, one price", volume(500, slice_=S1), 0.6),
    ("second slice 1-000002, 500 MB", "two slices, one price", volume(500, slice_=S2), 0.6),
    ("outside both, 500 MB", "two slices, one price", volume(500, slice_=S3), 1.5),
    ("company slice and office, 500 MB", "slice and data network", volume(500, slice_=S1, dnn="office"), 0.4),
    ("company slice, internet, 500 MB", "slice and data network", volume(500, slice_=S1), 1.2),
    ("another slice, office, 500 MB", "slice and data network", volume(500, slice_=S2, dnn="office"), 1.2),
    ("another slice, internet, 500 MB", "slice and data network", volume(500, slice_=S2), 1.2),
    ("voice slice, 10 minutes", "calls on a slice", n40(VONR, dnn="ims", slice_=S2, time=600), 0.1),
    ("another slice, 10 minutes", "calls on a slice", n40(VONR, dnn="ims", slice_=S1, time=600), 0.3),
    ("Wi-Fi, 500 MB", "price per access", volume(500, rat="WLAN"), 0.2),
    ("trusted Wi-Fi, 500 MB", "price per access", volume(500, rat="TRUSTED_WLAN"), 0.3),
    ("4G radio, 500 MB", "price per access", volume(500, rat="EUTRA"), 0.6),
    ("RedCap device, 500 MB", "price per access", volume(500, rat="NR_REDCAP"), 0.4),
    ("fixed line, 500 MB", "price per access", volume(500, rat="WIRELINE"), 0.1),
    ("satellite, low orbit, 50 MB", "price per access", volume(50, rat="NR_LEO"), 1.0),
    ("satellite, high orbit, 50 MB", "price per access", volume(50, rat="NR_GEO"), 1.0),
    ("5G radio, 500 MB", "price per access", volume(500, rat="NR"), 1.0),
    ("at home, 500 MB", "roaming", volume(500), 0.5),
    ("partner network, 500 MB", "roaming", volume(500, serving=PARTNER), 2.5),
    ("partner network on Wi-Fi, 500 MB", "roaming", volume(500, serving=PARTNER, rat="WLAN"), 1.5),
    ("another network abroad, 50 MB", "roaming", volume(50, serving=OTHER), 1.0),
    ("another network abroad on Wi-Fi, 50 MB", "roaming", volume(50, serving=OTHER, rat="WLAN"), 1.0),
    ("VoNR, 10 seconds", "calls", call(VONR, 10), 0.01),
    ("VoNR, 1 minute", "calls", call(VONR, 60), 0.06),
    ("VoNR, 10 minutes", "calls", call(VONR, 600), 0.6),
    ("VoNR, 1 hour", "calls", call(VONR, HOUR), 3.6),
    ("VoLTE, 10 seconds", "calls", call(VOLTE, 10), 0.005),
    ("VoLTE, 1 minute", "calls", call(VOLTE, 60), 0.03),
    ("VoLTE, 10 minutes", "calls", call(VOLTE, 600), 0.3),
    ("VoLTE, 1 hour", "calls", call(VOLTE, HOUR), 1.8),
    ("1 GB of data", "data, minutes and SMS as one", volume(1000), 2.0),
    # 600 s at 100,000 octets a second are 60 MB of the 5 GB; an SMS takes 1 MB.
    ("10 minutes", "data, minutes and SMS as one", n40(VONR, dnn="ims", time=600), 0.12),
    ("100 minutes", "data, minutes and SMS as one", n40(VONR, dnn="ims", time=6000), 1.2),
    ("50 SMS", "data, minutes and SMS as one", n40(SMS, serviceSpecificUnits=50), 0.1),
    ("1 SMS", "SMS 100", sms(1), 0.04),
    ("3 SMS", "SMS 100", sms(3), 0.12),
    ("10 SMS", "SMS 100", sms(10), 0.4),
    ("all 100 SMS", "SMS 100", sms(100), 4.0),
    ("1 phone", "MMS 100", mms(1), 0.06),
    ("3 phones", "MMS 100", mms(3), 0.18),
    ("20 phones", "MMS 100", mms(20), 1.2),
    ("all 100", "MMS 100", mms(100), 6.0),
    ("1 request", "edge services", edge(1), 0.02),
    ("10 requests", "edge services", edge(10), 0.2),
    ("all 1,000 requests", "edge services", edge(1000), 20.0),
    ("1 match", "nearby discovery", nearby(1), 0.02),
    ("10 matches", "nearby discovery", nearby(10), 0.2),
    ("all 100 matches", "nearby discovery", nearby(100), 2.0),
    ("1 call", "API calls", api_call(1), 0.004),
    ("100 calls", "API calls", api_call(100), 0.4),
    ("all 1,000 calls", "API calls", api_call(1000), 4.0),
    ("4G, 1 MB", "4G data", gy(1 * MB), 0.003),
    ("4G, 500 MB in two reports", "4G data", gy(500 * MB, report=300 * MB), 1.5),
    ("4G, 1 GB in four reports", "4G data", gy(GB, report=250 * MB), 3.0),
    ("4G, company access point, 500 MB", "4G data", gy(500 * MB, apn="office"), 0.5),
    ("the same offering on 5G, 500 MB", "4G data", volume(500), 4.5),
]
EVERY_SERVICE = [
    ("5G data, 500 MB", volume(500), 0.4), ("Wi-Fi data, 500 MB", volume(500, rat="WLAN"), 0.1),
    ("4G data, 500 MB", gy(500 * MB, report=300 * MB), 0.3), ("VoNR, 10 minutes", call(VONR, 600), 0.2),
    ("VoLTE, 10 minutes", call(VOLTE, 600), 0.1), ("2 SMS", sms(2), 0.06), ("1 MMS", mms(1), 0.08),
    ("1 edge request", edge(1), 0.02), ("1 nearby match", nearby(1), 0.04), ("1 API call", api_call(1), 0.01),
]
CASES += [(case, "all services", act, eur) for case, act, eur in EVERY_SERVICE]
# These pay from the balance of a family or a department.
SHARED_CASES = {n: "" for n in range(len(CASES), len(CASES) + len(EVERY_SERVICE))}  # {case: which kind of group}
CASES += [("shared: " + case, "all services", act, eur) for case, act, eur in EVERY_SERVICE]
# New in v0.5.0. New cases go to the end, so a case keeps its number.
CASES += [
    ("1 request", "tracking of goods", api_call(1, TAGS), 0.05),
    ("10 requests", "tracking of goods", api_call(10, TAGS), 0.5),
    ("all 100 requests", "tracking of goods", api_call(100, TAGS), 5.0),
    ("1 request", "drone services", api_call(1, DRONES), 0.1),
    ("all 100 requests", "drone services", api_call(100, DRONES), 10.0),
    ("data of a drone, 500 MB", "drone services", volume(500, slice_=URLLC), 2.0),
    ("1 request", "vehicle services", api_call(1, VEHICLES), 0.08),
    ("all 100 requests", "vehicle services", api_call(100, VEHICLES), 8.0),
    ("data of a vehicle, 500 MB", "vehicle services", volume(500, slice_=V2X), 1.5),
    ("1 request", "analytics", api_call(1, ANALYTICS), 0.05),
    ("20 requests", "analytics", api_call(20, ANALYTICS), 1.0),
    ("all 1,000 requests", "analytics", api_call(1000, ANALYTICS), 50.0),
    ("2G, 1 minute", "2G and 3G calls", old_call(CALL_2G, 60), 0.08),
    ("2G, 10 minutes", "2G and 3G calls", old_call(CALL_2G, 600), 0.8),
    ("3G, 1 minute", "2G and 3G calls", old_call(CALL_3G, 60), 0.05),
    ("3G, 10 minutes", "2G and 3G calls", old_call(CALL_3G, 600), 0.5),
    ("1 MB", "day pass, one price", volume(1), 0.0),
    ("10 GB", "day pass, one price", volume(10000), 0.0),
]
# One case below and one above the limit of each level; the other two levels have enough.
LIMIT_CASES = {}
for level in LEVELS:
    for case, act, eur, limit in (("within the limit of the " + level, volume(500), 0.5, FITS),
                                  ("over the limit of the " + level, refused(), 0.0, TOO_LITTLE)):
        LIMIT_CASES[len(CASES)] = {**dict.fromkeys(LEVELS, 5 * FITS), level: limit}
        CASES.append((case, LIMITED, act, eur))

# The enterprise customer pays half, so each step is reached by one of the two.
CASES += [("%d GB" % n, SPEED, volume(1000 * n), 10.0 * n) for n in (1, 2, 4, 6)]
CASES += [(name, "partner applications", api_call(n, PARTNERS), 0.03 * n)
          for name, n in (("1 call", 1), ("50 calls", 50), ("all 500 calls", 500))]
CASES += [(name, "drone traffic management", api_call(n, DRONE_TRAFFIC), 0.12 * n)
          for name, n in (("1 request", 1), ("20 requests", 20), ("all 200 requests", 200))]
CASES += [(name, "connected vehicle services", api_call(n, CONNECTED), 0.04 * n)
          for name, n in (("1 request", 1), ("50 requests", 50), ("all 500 requests", 500))]
# Packages of several services for one line of business. Each service is charged alone, then for a group with one balance.
PACKAGES = {
    "drone operator package": [
        ("10 flight information requests", api_call(10, DRONES), 0.8), ("10 traffic requests", api_call(10, DRONE_TRAFFIC), 1.0),
        ("5 network forecasts", api_call(5, ANALYTICS), 0.2), ("control link, 100 MB", volume(100, slice_=URLLC), 0.6),
        ("video, 2 GB", volume(2000), 3.0)],
    "vehicle fleet package": [
        ("10 settings", api_call(10, VEHICLES), 0.5), ("100 messages", api_call(100, CONNECTED), 3.0),
        ("vehicle data, 500 MB", volume(500, slice_=V2X), 2.0),
        ("vehicle data abroad, 50 MB", volume(50, slice_=V2X, serving=OTHER), 0.5),
        ("internet for passengers, 2 GB", volume(2000), 2.0), ("call from the car, 10 minutes", call(VONR, 600), 0.5)],
    "warehouse package": [
        ("100 tag requests", api_call(100, TAGS), 3.0), ("scanner, 100 MB", volume(100, rat="NR_REDCAP"), 0.1),
        ("Wi-Fi, 1 GB", volume(1000, rat="WLAN"), 0.3), ("factory network, 500 MB", volume(500, dnn="factory"), 0.25),
        ("other data, 100 MB", volume(100), 0.2)],
}
MORE_PACKAGES = {
    "smart company": [
        ("employee, data, 500 MB", volume(500), 0.4), ("employee, Wi-Fi, 1 GB", volume(1000, rat="WLAN"), 0.2),
        ("employee, call, 10 minutes", call(VONR, 600), 0.2), ("drone, 10 requests", api_call(10, DRONE_TRAFFIC), 0.9),
        ("vehicle, 20 messages", api_call(20, CONNECTED), 0.5), ("tags, 50 requests", api_call(50, TAGS), 1.0),
        ("application, 20 calls", api_call(20), 0.2)],
    "drone delivery": [
        ("control link, 30 minutes", n40(slice_=URLLC, time=30 * MINUTE), 3.0),
        ("4 flight path requests", api_call(4, DRONE_TRAFFIC), 0.6), ("10 parcel tags", api_call(10, TAGS), 0.2)],
    "remote driving": [
        ("driving, 10 minutes", n40(slice_=V2X, time=10 * MINUTE), 2.0), ("2 session requests", api_call(2, CONNECTED), 0.4),
        ("1 quality request", api_call(1), 0.1)],
    "rescue team": [
        ("satellite, 100 MB", volume(100, rat="NR_LEO"), 0.8), ("drone video, low latency, 200 MB", volume(200, slice_=URLLC), 1.0),
        ("10 drone requests", api_call(10, DRONE_TRAFFIC), 0.5), ("50 vehicle messages", api_call(50, CONNECTED), 0.5)],
}


def add_packages(packages):
    for name, uses in packages.items():
        CASES.extend((case, name, act, eur) for case, act, eur in uses)
        SHARED_CASES.update({n: name.replace(" ", "-") for n in range(len(CASES), len(CASES) + len(uses))})
        CASES.extend(("shared: " + case, name, act, eur) for case, act, eur in uses)


add_packages(PACKAGES)
CASES += [("10 calls, " + name, "partner package, a price for each API", api_call(10, group), eur) for name, group, eur in (
    ("quality", API, 0.3), ("location", PARTNERS, 0.5), ("analytics", ANALYTICS, 0.2), ("tags", TAGS, 0.4),
    ("vehicle settings", VEHICLES, 0.6))]
CASES += [
    ("1 MB", "7-day pass, one price", volume(1), 0.0),
    ("5 GB", "7-day pass, one price", volume(5000), 0.0),
    ("1 MB", "30-day pass, one price", volume(1), 0.0),
    ("5 GB", "30-day pass, one price", volume(5000), 0.0),
    ("20 requests", "drone day pass, one price", api_call(20, DRONE_TRAFFIC), 0.0),
    ("control link, 1 GB", "drone day pass, one price", volume(1000, slice_=URLLC), 0.0),
    ("not in the pass: other data, 500 MB", "drone day pass, one price", volume(500), 0.5),  # EUR 1 for 1 GB of "Data 10 GB"
    ("10 requests", "drone services", api_call(10, DRONES), 1.0),
    ("10 requests", "vehicle services", api_call(10, VEHICLES), 0.8),
    ("100 requests", "analytics", api_call(100, ANALYTICS), 5.0),
    ("10 calls", "partner applications", api_call(10, PARTNERS), 0.3),
    ("2G, 10 seconds", "2G and 3G calls", old_call(CALL_2G, 10), 0.08 / 6),
    ("3G, 1 hour", "2G and 3G calls", old_call(CALL_3G, 3600), 3.0),
]

def limited(level, few, act, many, refused_act, eur):
    """Two cases: within the limit of the level, and over it. The other levels have enough."""
    for case, what, cost, limit in (("%s within the limit of the %s" % (few, level), act, eur, FITS),
                                    ("%s over the limit of the %s" % (many, level), refused_act, 0.0, TOO_LITTLE)):
        LIMIT_CASES[len(CASES)] = {**dict.fromkeys(LEVELS, 5 * FITS), level: limit}
        CASES.append((case, LIMITED, what, cost))


# The limits hold for the new services too: a request within the limit, and one that gets nothing.
for level, name, group, few, many, eur in (("company", "drone requests", DRONE_TRAFFIC, 5, 20, 0.5),
                                           ("department", "vehicle messages", CONNECTED, 10, 40, 0.5),
                                           ("employee", "tag requests", TAGS, 25, 100, 0.5)):
    limited(level, "%d %s" % (few, name), api_call(few, group), "%d %s" % (many, name), refused_event(api_call(many, group)), eur)

add_packages(MORE_PACKAGES)
CASES += [
    ("premium slice, 5 GB", "event pass, one price", volume(5000, slice_=S2), 0.0),
    ("10 nearby matches", "event pass, one price", nearby(10), 0.0),
    ("20 edge requests", "event pass, one price", edge(20), 0.0),
    ("abroad, 2 GB", "travel pass, one price", volume(2000, serving=PARTNER), 0.0),
    ("another network abroad, 500 MB", "travel pass, one price", volume(500, serving=OTHER), 0.0),
    ("not in the pass: at home, 500 MB", "travel pass, one price", volume(500), 0.5),
]
# Pocket money: a parent limits a child (a company its employee) for messages and apps too.
for name, few, many, use in (("SMS", 10, 50, sms), ("MMS", 5, 20, mms), ("edge requests", 25, 100, edge),
                             ("nearby matches", 10, 50, nearby), ("API calls", 50, 200, api_call)):
    limited("employee", "%d %s" % (few, name), use(few), "%d %s" % (many, name), refused_event(use(many)), 0.5 if name != "nearby matches" else 0.4)

# From v0.6.0. New cases are added here, at the end: the numbers of the others stay.
CASES += [(name, "team groups", api_call(n, GROUPS), 0.03 * n)
          for name, n in (("1 request", 1), ("20 requests", 20), ("all 200 requests", 200))]
CASES += [(name, "fleet places", api_call(n, PLACES), 0.02 * n)
          for name, n in (("1 report", 1), ("50 reports", 50), ("all 500 reports", 500))]
CASES += [(name, "team video and night data", api_call(n, QUALITY), 0.3 * n)
          for name, n in (("1 request", 1), ("10 requests", 10), ("all 50 requests", 50))]
CASES += [(name, "speed watch", api_call(n, WATCH), 0.02 * n)
          for name, n in (("1 report", 1), ("30 reports", 30), ("all 300 reports", 300))]
CASES += [(name, "team keys", api_call(n, KEYS), 0.04 * n)
          for name, n in (("1 request", 1), ("10 requests", 10), ("all 100 requests", 100))]
CASES += [(name, "broadcast group", api_call(n, GROUP_IDS), 0.1 * n)
          for name, n in (("1 request", 1), ("10 requests", 10), ("all 100 requests", 100))]
CASES += [(name, "broadcast session", api_call(n, BROADCASTS), 0.5 * n)
          for name, n in (("1 request", 1), ("10 requests", 10), ("all 100 requests", 100))]
CASES += [(name, "broadcast on the air", api_call(n, ON_AIR), 1.0 * n)
          for name, n in (("1 report", 1), ("10 reports", 10), ("all 50 reports", 50))]
CASES += [(name, "broadcast data", broadcast(n * MB), 0.02 * n)
          for name, n in (("50 MB", 50), ("500 MB", 500), ("2 GB", 2000))]
CASES += [(name, "planned broadcast", api_call(n, PLANNED), 5.0 * n)
          for name, n in (("1 broadcast", 1), ("5 broadcasts", 5), ("all 20 broadcasts", 20))]
CASES += [(name, "company card", api_call(n, CARDS), 10.0 * n)
          for name, n in (("1 card", 1), ("5 cards", 5), ("all 20 cards", 20))]
CASES += [(name, "group message", api_call(n, MESSAGES), 2.0 * n)
          for name, n in (("1 message", 1), ("10 messages", 10), ("all 50 messages", 50))]
CASES += [(name, "live app", api_call(n, LIVE_APPS), 0.5 * n)
          for name, n in (("1 app in a call", 1), ("20 apps in calls", 20), ("all 100 apps in calls", 100))]
CASES += [(name, "private SMS", private_sms(n), 0.01 * n)
          for name, n in (("1 private SMS", 1), ("20 private SMS", 20), ("all 100 private SMS", 100))]
CASES += [(name, "machine message", api_call(n, MACHINES), 0.02 * n)
          for name, n in (("1 message", 1), ("20 messages", 20), ("all 100 messages", 100))]
CASES += [(name, "app call", api_call(n, APP_CALLS), 0.2 * n)
          for name, n in (("1 call", 1), ("10 calls", 10), ("all 100 calls", 100))]

# Every row of the README's product table, with the offerings above (round:), the bundles of the main run (bundle:), the
# command or, for what has no price or no phone in the round, the test program (test:, in tests/integration) that test it. test_product_round.py fails in CI when a row has none.
README_PRODUCTS = {
    "Slice- / UPF- / DNN-scoped bundle": ["bundle:business-slice", "round:price per slice", "round:price per UPF",
                                          "round:price per data network"],
    "Data bundle": ["bundle:data-10gb", "round:Data 10 GB", "round:Data 100 MB"],
    "Service-unit bundle": ["bundle:sms-1000", "round:SMS 100"],
    "Prepaid / real-time balance": ["bundle:data-10gb", "bundle:combo", "round:all services"],
    "Tiered / fair-use throttling": ["bundle:speed-steps", "round:speed steps"],
    "Voice + data bundle": ["bundle:combo", "bundle:business-combo", "round:data, minutes and SMS as one", "round:calls"],
    "Roaming bundle": ["bundle:business-roaming", "round:roaming"],
    "Time-based bundle": ["bundle:minutes-100", "round:24-hour pass", "round:1-hour pass", "round:7-day pass",
                          "round:day pass, one price", "round:7-day pass, one price", "round:30-day pass, one price",
                          "round:drone day pass, one price", "round:event pass, one price", "round:travel pass, one price"],
    "Shared / family / group bundle": ["bundle:family", "round:all services", "round:company limits", "command:shared-bills"],
    "Postpaid billing / invoicing": ["bundle:business-combo", "command:bills"],
    "Slice prices (S-NSSAI)": ["bundle:business-slice", "round:price per slice", "round:two slices, one price",
                               "round:slice and data network", "round:calls on a slice"],
    "Enterprise shared bundle": ["bundle:business-shared", "round:all services", "round:company limits", "command:shared-bills"],
    "4G data": ["round:4G data"],
    "Wi-Fi data": ["round:price per access"],
    "MMS": ["round:MMS 100"],
    "Edge services": ["round:edge services"],
    "Nearby discovery": ["round:nearby discovery"],
    "API calls": ["round:API calls"],
    "Tracking of goods": ["round:tracking of goods"],
    "Drone services": ["round:drone services"],
    "Drone traffic management": ["round:drone traffic management"],
    "Connected vehicle services": ["round:connected vehicle services"],
    "Vehicle services": ["round:vehicle services"],
    "Analytics": ["round:analytics"],
    "Partner applications (CAPIF)": ["round:partner applications"],
    "2G and 3G calls": ["round:2G and 3G calls"],
    "Drone operator package": ["round:drone operator package", "round:drone day pass, one price", "round:company limits",
                               "command:shared-bills"],
    "Vehicle fleet package": ["round:vehicle fleet package", "round:company limits", "command:shared-bills"],
    "Warehouse package": ["round:warehouse package", "round:company limits", "command:shared-bills"],
    "Partner package": ["round:partner package, a price for each API"],
    "Smart company": ["round:smart company", "round:company limits", "command:shared-bills"],
    "Drone delivery": ["round:drone delivery", "command:shared-bills"],
    "Remote driving": ["round:remote driving", "command:shared-bills"],
    "Rescue team": ["round:rescue team", "command:shared-bills"],
    "Event pass": ["round:event pass, one price", "command:shared-bills"],
    "Travel pass": ["round:travel pass, one price", "command:shared-bills"],
    "Pocket money": ["round:company limits"],
    "Edge near you": ["round:edge services", "test:Ees.AClientRegistersBeforeItMayLookForServers",
                      "test:Ecs.APhoneIsToldTheServerWhereItIs"],
    "Edge abroad": ["round:edge services", "test:Ecs.APartnerIsAskedWhenNoServerHereServesThePhone"],
    "Team play": ["round:edge services", "test:Ees.AGroupPlaysTogetherAlthoughItsPhonesAreAtTwoSites"],
    "Always the best server": ["test:Ecs.ASubscriberIsToldWhenItMovesAndWhenServersChange"],
    "Play on while you travel": ["test:Ees.AnApplicationMovesToAnotherSiteWhileItIsUsed"],
    "Edge that does not overload": ["test:Adaes.ApplicationsLeaveASiteThatHasTooMany"],
    "Figures for application providers": ["test:Adaes.AnApplicationServerHearsHowFastItsPhonesAre",
                                          "test:Adaes.AnApplicationServerHearsHowItsSliceIsUsed"],
    "Who travels together": ["test:Adaes.AnApplicationServerHearsWhoTravelsTogether"],
    "Follow my customer": ["round:edge services", "test:Ees.AnApplicationServerLearnsWhereAPhoneIs"],
    "Game boost from the game itself": ["round:edge services", "test:Ees.AnApplicationServerOrdersTheQualityOfAConnection"],
    "Know your players": ["round:edge services", "test:Ees.AnApplicationServerLearnsWhichPhonesHaveAClientForIt"],
    "The short way to the server": ["test:Ees.AnApplicationServerHasPhonesLedToIt"],
    "Pay by how you call": ["test:PcscfToldMessages.ThePriceKnowsTheCellAndTheKindOfACall"],
    "Team groups": ["round:team groups", "test:Seal.EachRequestIsCharged", "test:Seal.AFiveGLanGroupIsInTheSubscriberData"],
    "Fleet places": ["round:fleet places", "test:Seal.TheDispatcherKnowsWhereTheBusesAre",
                     "test:SealPlaces.WhoLeavesAnAreaAndWhoComes", "test:SealPlaces.ThePlacesOfThePast"],
    "Team video and night data": ["round:team video and night data", "test:Seal.AGroupGetsItsQualityAndItsNight",
                                  "test:SealQuality.WhoJoinsAGroupGetsItsQuality", "test:SealBackground.TheBestOffer"],
    "Speed watch": ["round:speed watch", "test:SealMeasures.WhenItIsReported", "test:Seal.AGroupGetsItsQualityAndItsNight"],
    "Team keys": ["round:team keys", "test:Seal.ACompanyBringsItsUsersAndTheirKeys", "test:SealKeys.AreStoredEncrypted"],
    "Broadcast group": ["round:broadcast group", "test:Mbsmf.AnApplicationGetsGroupIdentitiesForATime", "test:MbsmfTmgis.EndByThemselvesUnlessTheyGetANewLifetime"],
    "Broadcast session": ["round:broadcast session", "test:Mbsmf.AnApplicationHasASessionWithAQuality", "test:MbsPolicy.GivesWhatTheOperatorOffers"],
    "Broadcast on the air": ["round:broadcast on the air", "test:Broadcast.StartsChangesAndEndsAtTheStationsOfItsArea",
                             "test:Broadcast.IsTriedAgainUntilAStationTakesIt"],
    "Broadcast data": ["round:broadcast data", "test:Broadcast.TheProviderPaysForWhatWasSent", "test:Broadcast.TheDataGoesToEachStation"],
    "Live app inside a call": ["round:live app", "test:PcscfCall.ACompanyBringsItsApplicationIntoACall", "test:NefImsSessions.AChangeGoesToTheServerThatHasTheCall"],
    "Private SMS routing": ["round:private SMS", "test:SmscEndToEnd.APrivateCustomerGetsSmsThroughTheRouter", "test:SmsWay.TheRouterGetsTheSmsfAndTheAskerOnlyTheRouter"],
    "Messages for machines": ["round:machine message", "test:MessagesEndToEnd.AnApplicationReachesPhonesMetersAGroupAndAnArea", "test:Messages.WhatWaitsOutlivesARestartAndGoesWhenTheApplicationIsBack"],
    "Calls from your app": ["round:app call", "test:PcscfCall.AnApplicationCallsAPhoneThroughTheEnablerServer", "test:Calls.ACallHasTheListOfApplicationsOrOneOfThem"],
    "Message to a group": ["round:group message", "test:Broadcast.AMessageReachesAGroup", "test:GroupMessage.IsSentWhenAStationHasTheBroadcast"],
    "Company card on calls": ["round:company card", "test:PcscfCall.TheCalledPhoneSeesTheCardOfTheCompany", "test:CompanyCard.GoesOnTheCallsItsUserStarts"],
    "Planned broadcast": ["round:planned broadcast", "test:Broadcast.AProviderPlansIt", "test:Broadcast.ACompanyOutsidePlansIt", "test:Broadcast.AFileGoesToEachStation",
                          "test:Mbsf.EachPeriodHasItsOwnResourcesAndOneIdentity"],
}


def amount(eur):
    """As the README writes it."""
    return ("%.6f" % eur).rstrip("0").rstrip(".")


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def token(scope, producer="CHF"):
    return json.loads(rs.curl(*rs.tls(), "-d", "grant_type=client_credentials&nfInstanceId=%s&targetNfType=%s&scope=%s"
                              % (rs.AF, producer, scope), rs.NRF + "/oauth2/token"))["access_token"]


def post_many(requests, want, tls, scope=None, keep_body=False, failed=None):
    """{key: (url, body)} -> {key: Location, or the answer with keep_body, or "both"}. A new token for each batch. Ends at a wrong status.
    With `failed`, a list: a key without an answer, or with a 5xx, is added there and is not in the result."""
    done, items = {}, list(requests.items())
    kept = tempfile.TemporaryDirectory()  # the answers, to show the one that is wrong

    def answer_of(n):
        try:
            with open("%s/%d" % (kept.name, n), errors="replace") as f:
                return f.read()
        except OSError:
            return ""
    for start in range(0, len(items), BATCH):
        part = items[start:start + BATCH]
        bearer, blocks = token(scope, "PCF" if scope and scope.startswith("npcf") else "CHF") if scope else None, []
        for n, (_, (url, body)) in enumerate(part):
            lines = ["url = " + sb.quoted(url), 'header = "content-type: application/json"',
                     "data-binary = " + sb.quoted(json.dumps(body)),
                     'write-out = "\\n%d %%{http_code} %%header{location}\\n"' % n]
            lines += [] if keep_body else ["output = " + sb.quoted("%s/%d" % (kept.name, n))]
            lines += ["header = " + sb.quoted("authorization: Bearer " + bearer)] if bearer else []
            blocks.append("\n".join(lines + ["%s = %s" % (tls[k][2:], sb.quoted(tls[k + 1])) for k in (0, 2, 4)]))
        parallel = [] if keep_body else ["--parallel", "--parallel-max", "16"]
        out = subprocess.run(["curl", "-sS", *parallel, "--max-time", "60", "-K", "-"], input="\nnext\n".join(blocks),
                             capture_output=True, text=True)
        body, answers = "", {}
        for line in out.stdout.split("\n"):
            fields = line.split()
            if len(fields) in (2, 3) and fields[0].isdigit() and fields[1].isdigit():
                location = "".join(fields[2:])
                answers[int(fields[0])] = (fields[1], (location, body) if keep_body == "both" else body if keep_body else location)
                body = ""
            else:
                body += line
        for n, (key, (url, _)) in enumerate(part):
            status, value = answers.get(n, ("none", ""))
            if failed is not None and (status in ("none", "000") or status[0] == "5"):
                failed.append(key)
                continue
            if status != want:
                raise SystemExit("%s: HTTP %s from %s, expected %s %s" % (key, status, url, want, (out.stderr or answer_of(n))[:600]))
            done[key] = value
    return done


def exchange(sock, command, application, body):
    sock.sendall(b"\x01" + (20 + len(body)).to_bytes(3, "big") + b"\x80" + command.to_bytes(3, "big")
                 + struct.pack("!III", application, 1, 1) + body)
    head = sock.recv(20, socket.MSG_WAITALL)
    if len(head) < 20:
        raise SystemExit("the CHF closed the Diameter connection")
    answer = avps(sock.recv(int.from_bytes(head[1:4], "big") - 20, socket.MSG_WAITALL))
    result = struct.unpack("!I", answer[268])[0]
    if result != 2001:
        raise SystemExit("Diameter: the CHF answers %d" % result)
    return answer


def set_aside(failed, supi, why):
    """As after a 5xx over HTTP: with `failed`, a list, the customer sends nothing more. Without it the run ends."""
    if failed is None:
        raise SystemExit("%s: %s" % (supi, why))
    print("%s SET ASIDE %s: %s" % (now(), supi, why), flush=True)
    failed.append(supi)


def diameter(customers, failed=None):
    """[(supi, rating group, (context, unit AVP, its format, amount, report, extra), visit, more)]: one session each, in
    turn. The first `more` reports are of one unit only.
    No session uses more than the CHF granted."""
    host, port = os.environ.get("CHF_DIAMETER", "127.0.0.1:3868").rsplit(":", 1)
    peer = avp(264, "peer.product-round.example") + avp(296, "product-round.example")
    requests = 0
    with socket.create_connection((host, int(port)), timeout=20) as sock:
        exchange(sock, 257, 0, peer)
        for supi, rating_group, (context, unit, form, left, report, extra), visit, more in customers:
            number = used = 0
            while True:
                left -= used
                kind = 1 if number == 0 else 2 if left else 3
                asked = avp(unit, struct.pack(form, left)) if unit == 420 else b""
                units = avp(432, rating_group) + (avp(437, asked) if kind < 3 else b"")
                if number:
                    units += avp(446, avp(unit, struct.pack(form, used)))
                answer = exchange(sock, 272, 4, avp(263, "product-round;%s;%s" % (supi, visit)) + peer + avp(283, "5gc-r19.local")
                                  + avp(258, 4) + avp(461, context) + avp(416, kind) + avp(415, number)
                                  + avp(443, avp(450, 1) + avp(444, supi.removeprefix("imsi-"))) + extra + avp(456, units))
                number += 1
                if kind == 3:
                    break
                granted = avps(avps(answer.get(456, b"")).get(431, b"")).get(unit)
                used = min(left, 1 if number <= more else report, struct.unpack(form, granted)[0]) if granted else 0
                if not used:
                    set_aside(failed, supi, "no units granted over Diameter")
                    break
            requests += number
    return requests


def tlv(tag, *parts):
    """BER (X.690). tag: its octets as a number."""
    value = b"".join(parts)
    size = len(value)
    length = bytes([size]) if size < 128 else bytes([0x81, size])  # nothing here is longer than 255
    return tag.to_bytes((tag.bit_length() + 7) // 8, "big") + length + value


def number_octets(n):
    return n.to_bytes(n.bit_length() // 8 + 1, "big")


def tlvs(data):
    """[(first octet of the tag, value)]. The CHF sends no tag number above 30."""
    out, at = [], 0
    while at + 2 <= len(data):
        size, head = data[at + 1], 2
        if size & 0x80:
            head += size & 0x7F
            size = int.from_bytes(data[at + 2:at + head], "big")
        out.append((data[at], data[at + head:at + head + size]))
        at += head + size
    return out


def inside(data, *path):
    """The value at the end of a path of tags, else None."""
    for tag in path:
        data = next((value for t, value in tlvs(data) if t == tag), None)
        if data is None:
            return None
    return data


def m3ua(kind, body=b""):
    return b"\x01\0" + kind + struct.pack("!I", 8 + len(body)) + body


def tcap(message):
    """In an SCCP unitdata message from the MSC (SSN 8) to the CHF (SSN 6), in M3UA (RFC 4666)."""
    unit = struct.pack("!IIBBBB", 1, 2, 3, 2, 0, 0) + bytes([9, 0, 3, 5, 7, 2, 0x42, 6, 2, 0x42, 8, len(message)]) + message
    return m3ua(b"\x01\x01", struct.pack("!HH", 0x0210, 4 + len(unit)) + unit + b"\0" * (-len(unit) % 4))


def initial_dp(service_key, imsi):
    digits = imsi + "f" * (len(imsi) % 2)
    tbcd = bytes.fromhex("".join(digits[i + 1] + digits[i] for i in range(0, len(digits), 2)))
    # serviceKey, calledPartyNumber, callingPartyNumber, eventTypeBCSM collectedInfo, iMSI
    argument = tlv(0x30, tlv(0x80, number_octets(service_key)), tlv(0x82, b"\0\x11\x22"), tlv(0x83, b"\0\x33\x44"),
                   tlv(0x9C, b"\x0c"), tlv(0x9F32, tbcd))
    # The dialogue request with capssf-scfGenericAC, 0.4.0.0.1.23.3.4, in the structured dialogue of Q.773, 0.0.17.773.1.1.1.
    context = tlv(0x60, tlv(0xA1, tlv(0x06, bytes([4, 0, 0, 1, 23, 3, 4]))))
    dialogue = tlv(0x6B, tlv(0x28, tlv(0x06, bytes([0, 17, 0x86, 5, 1, 1, 1])), tlv(0xA0, context)))
    return tcap(tlv(0x62, tlv(0x48, b"\0\0\x04\x02"), dialogue,
                    tlv(0x6C, tlv(0xA1, tlv(0x02, b"\x01"), tlv(0x02, b"\0"), argument))))


def charging_report(seconds, active, call=b"\0\0\0\x01"):
    """call: the transaction ID that the CHF gave it."""
    # timeDurationChargingResult: the party, timeIfNoTariffSwitch in 100 ms, legActive when it is not
    result = tlv(0xA0, tlv(0xA0, tlv(0x81, b"\x01")), tlv(0xA1, tlv(0x80, number_octets(seconds * 10))),
                 b"" if active else tlv(0x82, b"\0"))
    return tcap(tlv(0x65, tlv(0x48, b"\0\0\x04\x02"), tlv(0x49, call),
                    tlv(0x6C, tlv(0xA1, tlv(0x02, b"\x01"), tlv(0x02, b"\x24"), tlv(0x04, result)))))


def cap_answer(data):
    """(what, the CHF's transaction ID). what: the seconds that an ApplyCharging (operation 35) grants, or "end"."""
    if data[2:4] != b"\x01\x01":
        raise SystemExit("CAP: not an M3UA data message")
    unit = data[8 + 4 + 12:]  # M3UA header, parameter header, Protocol Data header
    message = unit[4 + unit[4] + 1:][:unit[4 + unit[4]]]
    (tag, body), = tlvs(message)
    if tag == 0x64:
        return "end", None
    for _, invoke in tlvs(inside(body, 0x6C) or b""):
        fields = tlvs(invoke)
        if (0x02, b"\x23") in fields[1:]:
            # The billing characteristics are an octet string that holds timeDurationCharging [0], maxCallPeriodDuration [0].
            period = inside(fields[-1][1], 0x80, 0xA0, 0x80)
            return int.from_bytes(period, "big") // 10 if period else None, inside(body, 0x48)
    return None, inside(body, 0x48)


def cap(customers, failed=None):
    """[(supi, rating group, seconds, visit, more)]: one call each, in turn."""
    host, port = os.environ.get("CHF_CAP", "127.0.0.1:2905").rsplit(":", 1)
    messages = 0
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM, socket.IPPROTO_SCTP) as sock:
        sock.settimeout(20)
        sock.connect((host, int(port)))
        for start in (m3ua(b"\x03\x01"), m3ua(b"\x04\x01", struct.pack("!HHI", 0x000B, 8, 1))):  # ASP Up, ASP Active
            sock.sendall(start)
            sock.recv(4096)
        for supi, service_key, seconds, _, more in customers:
            used, reports, message = 0, 0, initial_dp(service_key, supi.removeprefix("imsi-"))
            while True:
                sock.sendall(message)
                granted, call = cap_answer(sock.recv(4096))
                messages += 1
                if used == seconds:
                    if granted != "end":
                        raise SystemExit("%s: the CHF does not end the call" % supi)
                    break
                if not granted or granted == "end":
                    set_aside(failed, supi, "no time granted over CAP")
                    break
                reports += 1
                used = min(seconds, used + (1 if reports <= more else granted))
                message = charging_report(used, used < seconds, call)
    return messages


def limits_of(case, segment, visits=1):
    """{level: EUR}. One that is reached stays so, however often the customer comes."""
    return {level: eur * FACTOR[segment] * (1 if eur == TOO_LITTLE else visits) for level, eur in LIMIT_CASES[case].items()}


def limits_sql(c, visits=1):
    """The shared balance of a customer with company limits, and the limits, for `visits` sessions: SQL."""
    limits = limits_of(c["case"], c["segment"], visits)
    row = ("INSERT INTO balance_mgmt.spending_limit(bucket_id,party_id,parent_id,amount,period) "
           "VALUES('%s','%s',%s,%.6f,'none') ON CONFLICT (bucket_id,party_id) DO NOTHING;")
    return [balance_sql(c["bucket"], limits["company"]), sb.PARTY_SQL % {"bucket": c["bucket"], "supi": c["supi"], "n": 0},
            row % (c["bucket"], "sales", "NULL", limits["department"]),
            row % (c["bucket"], c["supi"], "'sales'", limits["employee"])]


def balance_sql(bucket, eur):
    return ("INSERT INTO balance_mgmt.bucket(id,usage_type,remaining_value_unit,remaining_value_amount,status,is_shared) "
            "VALUES('%s','monetary','EUR',%.4f,'active',true) ON CONFLICT (id) DO NOTHING;" % (bucket, eur))


def in_parallel(protocol, customers, connections, failed=None):
    results, failures = [], []

    def work(part):
        try:
            results.append(protocol(part, failed))
        except (SystemExit, OSError) as e:
            failures.append(str(e))
    threads = [threading.Thread(target=work, args=(customers[n::connections],)) for n in range(connections)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    if failures:
        raise SystemExit(failures[0])
    return sum(results)


def customers_of(first_imsi, each):
    """One dictionary for each customer of the round, in the order of their IMSIs."""
    out = []
    for number, (case, offering, act, eur) in enumerate(CASES):
        for segment in SEGMENTS:
            for k in range(each):
                supi = "imsi-%015d" % (first_imsi + len(out))
                shared = number in SHARED_CASES
                name = "family" if segment == CONSUMER else "department"
                limited = LIMIT_CASES.get(number)
                out.append({"supi": supi, "case": number, "segment": segment, "rg": act[1], "eur": eur * FACTOR[segment],
                            "bucket": ("limited-" + supi if limited else
                                       "round-%s-%015d-%d" % (name + SHARED_CASES[number], first_imsi, k) if shared else supi),
                            "shared": shared,
                            **({"holds": limits_of(number, segment)["company"]} if limited else {}),
                            "once": PASSES.get(offering, (0, 0.0))[1] * FACTOR[segment],  # the price of a pass
                            "prepaid": shared or bool(limited) or k % 2 == 0})
    return out


def totals(customers):
    out = {}
    for c in customers:
        n, eur = out.get((c["rg"], c["segment"]), (0, 0.0))
        out[c["rg"], c["segment"]] = (n + 1, eur + c["eur"])
    return out


def cmd_shared(args):
    print("BEGIN;")
    members = collections.defaultdict(list)
    for c in customers_of(args.first_imsi, args.each):
        if c["shared"]:
            members[c["bucket"]].append(c["supi"])
        if "holds" in c:
            print("\n".join(limits_sql(c)))
    for bucket, supis in members.items():
        print(balance_sql(bucket, START))
        for n, supi in enumerate(supis):
            print(sb.PARTY_SQL % {"bucket": bucket, "supi": supi, "n": n})
    print("COMMIT;")
    return 0


def make_offerings(offerings=None):
    ids = {}
    for name, prices in (offerings or OFFERINGS).items():
        for segment in SEGMENTS:
            made = []
            for item in prices:
                body = sb.price_body("LAB product round", {**item, "eur": item["eur"] * FACTOR[segment]})
                for what, value in (("unitPooling", item["pooling"]), ("unitsPerGrant", item["at_once"]),
                                    ("personSharePercent", item["share"])):
                    if value not in (None, 1):
                        body["prodSpecCharValueUse"].append({"id": what, "name": what,
                                                             "productSpecCharacteristicValue": [{"value": value}]})
                made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", body)["id"]})
            term = {}
            if name in PASSES:
                days, eur = PASSES[name]
                once = {"name": "LAB product round: once", "priceType": "oneTime", "lifecycleStatus": "Active",
                        "price": {"unit": "EUR", "value": eur * FACTOR[segment]}}
                made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", once)["id"]})
                term = {"productOfferingTerm": [{"name": "duration", "duration": {"amount": days, "units": "day"}}]}
            if name in PROFILES:
                term["serviceCandidate"] = {"id": PROFILES[name]}
            ids[name, segment] = sb.post(sb.CATALOG + "/productOffering", {
                **term, "name": "LAB product round: %s, %s" % (name, segment.lower()), "lifecycleStatus": "Active",
                "isSellable": True, "productOfferingPrice": made})["id"]
    return ids


def buy(customers, ids):
    """Those with a pass buy it, next to the product they ordered."""
    post_many({c["supi"]: (CHANGES, {"idempotencyKey": "pass-" + c["supi"], "supi": c["supi"], "action": "buy",
                                     "productOfferingId": ids[CASES[c["case"]][1], c["segment"]]})
               for c in customers if c["once"]}, "200", sb.curl_tls())


def step(sequence, last):
    """What a session with `last` requests does with this one; None: it has ended."""
    return "create" if sequence == 1 else "update" if sequence < last else "release" if sequence == last else None


def order(customers, ids, first_msisdn):
    # These customers never register, so their SIM has no real key.
    post_many({c["supi"]: (sb.ORDERS, {
        "idempotencyKey": "round-" + c["supi"], "supi": c["supi"], "msisdn": str(first_msisdn + i),
        "segment": c["segment"], "chargingMode": "PREPAID" if c["prepaid"] else "POSTPAID",
        "productOfferingId": ids[OWN_PRODUCT if c["once"] else CASES[c["case"]][1], c["segment"]],
        "individual": {"givenName": "Round", "familyName": "Customer %d" % i},
        "initialBalance": {"usageType": "monetary", "unit": "EUR", "amount": c.get("start", START) if c["prepaid"] else 0},
        "sim": {"k": "0" * 32, "opc": "1" * 32}}) for i, c in enumerate(customers)}, "201", sb.curl_tls())


def charge(uses, visit, say=print, failed=None):
    """[(supi, act, how many times more it reports)], one for each customer. Returns the requests, each of them one CDR.
    With `failed`, a list: who gets no answer over HTTP, or no units over Diameter or CAP, is added there, and sends nothing more in this visit."""
    of = collections.defaultdict(list)
    for supi, act, more in uses:
        of[act[0]].append((supi, act, more))
    done = 0
    for want, text, events in (("201", "event create", [e for e in of["event"] if e[1][-1] != "refused"]),
                               ("403", "event refused, a limit is reached", [e for e in of["event"] if e[1][-1] == "refused"])):
        if events:
            post_many({supi: (rs.SESSIONS, act[2](supi, 1)) for supi, act, _ in events}, want, rs.tls(), "nchf-convergedcharging",
                      failed=failed)
            done += len(events)
            say("%6d %s" % (len(events), text))
    refs, sessions = {}, [(supi, act[2], act[3] + more, more) for supi, act, more in of["session"]]
    nothing = {supi for supi, act, _ in of["session"] if act[-1] == "refused"}
    for sequence in range(1, max((last for _, _, last, _ in sessions), default=0) + 1):
        for action, want in (("create", "201"), ("update", "200"), ("release", "204")):
            requests = {}
            for supi, body, last, more in sessions:
                if action == step(sequence, last) and supi not in (failed or ()):
                    url = refs.get(supi, rs.SESSIONS)
                    requests[supi] = ((url if url.startswith("http") else rs.CHF + url)
                                      + ("" if action == "create" else "/" + action), body(supi, sequence, more))
            if nothing and sequence == 1 and action == "create":
                without = {supi: requests.pop(supi) for supi in nothing}
                for supi, (location, text) in post_many(without, want, rs.tls(), "nchf-convergedcharging", "both", failed).items():
                    information = json.loads(text)["multipleUnitInformation"][0]
                    if "grantedUnit" in information or information.get("resultCode") != "QUOTA_LIMIT_REACHED":
                        raise SystemExit("%s: its limit is reached, but the CHF answered %s" % (supi, information))
                    refs[supi] = location
                done += len(without)
                say("%6d session create refused, a limit is reached" % len(without))
            if requests:
                answers = post_many(requests, want, rs.tls(), "nchf-convergedcharging", failed=failed)
                refs.update(answers if action == "create" else {})
                done += len(requests)
                say("%6d session %s, request %d" % (len(answers), action, sequence))
    for kind, protocol in (("diameter", diameter), ("cap", cap)):
        if of[kind]:
            requests = in_parallel(protocol, [(supi, act[1], act[2], visit, more) for supi, act, more in of[kind]], 8, failed)
            say("%6d sessions over %s, %d requests" % (len(of[kind]), protocol.__name__, requests))
            done += requests
    return done


def check_speeds(spent):
    """[(supi, EUR spent in this month)]: the PCF gives a new session of each the speed of its step, or no limit."""
    asked = {supi: (PCF, {"supi": supi, "pduSessionId": 6, "pduSessionType": "IPV4", "dnn": "internet", "sliceInfo": S1,
                          "notificationUri": "https://127.0.0.1:9/none", "servingNetwork": rs.HOME})
             for supi, _ in spent}
    answers = post_many(asked, "201", rs.tls(), "npcf-smpolicycontrol", "both")
    post_many({supi: (PCF + location[location.rindex("/"):] + "/delete", {}) for supi, (location, _) in answers.items()},
              "204", rs.tls(), "npcf-smpolicycontrol")
    for supi, eur in spent:
        want = [speed for limit, speed in SPEED_STEPS if eur >= limit][-1:]
        rules = json.loads(answers[supi][1]).get("sessRules", {}).values()
        got = {r["authSessAmbr"]["downlink"] for r in rules if "authSessAmbr" in r} & {speed for _, speed in SPEED_STEPS}
        if got != set(want):
            raise SystemExit("WRONG %s: spent EUR %.2f, speed %s, expected %s" % (supi, eur, sorted(got), want or "no limit"))
    print("%6d customers have the speed of their step" % len(spent))


def cmd_run(args):
    began, ids, customers = time.time(), make_offerings(), customers_of(args.first_imsi, args.each)
    order(customers, ids, args.first_msisdn)
    buy(customers, ids)
    with open(args.out, "w") as f:
        json.dump(customers, f)
    print("%d offerings, %d customers %s to %s in %d s; %d s for the CHF to read the catalogue"
          % (len(ids), len(customers), customers[0]["supi"], customers[-1]["supi"], time.time() - began, args.wait), flush=True)
    time.sleep(args.wait)
    for (rating_group, segment), (n, eur) in sorted(totals(customers).items()):
        print("%6d charges in rating group %-2d, %-10s EUR %.6f in all" % (n, rating_group, segment.lower(), eur))
    began = time.time()
    rs.token()  # registers this client at the NRF
    requests = charge([(c["supi"], CASES[c["case"]][2], 0) for c in customers], "1")
    print("%d requests; all charged in %d s" % (requests, time.time() - began))
    check_speeds([(c["supi"], c["eur"]) for c in customers if CASES[c["case"]][1] == SPEED])
    return 0


def read_expected(path):
    with open(path) as f:
        return json.load(f)


def cmd_check(args):
    expected, charged, have = read_expected(args.expected), collections.defaultdict(list), {}
    with open(args.cdrs) as f:
        for line in f:
            supi, rating_group, cost, _ = line.rstrip("\n").split("\t")
            charged[supi].append((rating_group, float(cost)))
    with open(args.balances) as f:
        for line in f:
            bucket, remaining, reserved = line.rstrip("\n").split("\t")
            have[bucket] = (float(remaining), float(reserved or 0))
    spent = collections.Counter()
    for c in expected:
        spent[c["bucket"]] += c["eur"] + c.get("once", 0) if c["prepaid"] else 0
    good, total, wrong = collections.Counter(), collections.Counter(), []
    for c in expected:
        got = charged[c["supi"]]
        remaining, reserved = have.get(c["bucket"], (float("nan"), 0.0))
        left = (c.get("holds", START) if c["prepaid"] else 0.0) - spent[c["bucket"]]
        right = (len(got) == 1 and got[0][0] == str(c["rg"]) and abs(got[0][1] - c["eur"]) <= TOLERANCE
                 and abs(remaining - left) <= TOLERANCE and abs(reserved) <= TOLERANCE)
        total[c["case"], c["segment"]] += 1
        good[c["case"], c["segment"]] += right
        if not right:
            wrong.append("WRONG %s: charged %s, expected rating group %s EUR %.6f; balance %.6f and %.6f held, expected %.6f and 0"
                         % (c["supi"], got, c["rg"], c["eur"], remaining, reserved, left))
    for number, (case, offering, _, eur) in enumerate(CASES):
        price = eur + PASSES.get(offering, (0, 0.0))[1]
        parts = ["%d of %d %s at EUR %.6f" % (good[number, s], total[number, s], s.lower(), price * FACTOR[s]) for s in SEGMENTS]
        bad = any(good[number, s] != total[number, s] for s in SEGMENTS)
        print("%s %3d %s | %s: %s" % ("WRONG" if bad else "ok   ", number + 1, offering, case, ", ".join(parts)))
    print("\n".join(wrong[:20]))
    print("%d cases, %d customers, %d wrong" % (len(CASES), len(expected), len(wrong)))
    return 1 if wrong or len(total) != 2 * len(CASES) else 0


def billing_api(args, accounts):
    """{account: members to name, or {}} -> {account: (amount, unit, lines)}"""
    rs.token()
    made = post_many({account: (rs.CHF + "/internal-billing/v1/runs", {
        "billingAccountId": account, "billNo": "round-" + account, "periodStart": args.period_start,
        "periodEnd": args.period_end, **who}) for account, who in accounts.items()}, "201", rs.tls(),
        "internal-billing", keep_body=True)
    out = {}
    for account, text in made.items():
        bill = json.loads(text)
        due = bill["customerBill"].get("taxExcludedAmount", {"value": 0.0, "unit": "EUR"})  # nothing to pay
        out[account] = (due["value"], due["unit"], [i["taxExcludedAmount"]["value"] for i in bill["appliedCustomerBillingRate"]])
    return out


def compare_bills(bills, want):
    """want: {account: (EUR, number of lines)}. Returns how many bills are wrong; names them by their place in `want`."""
    wrong = 0
    for place, (account, (eur, count)) in enumerate(want.items(), 1):
        amount, unit, lines = bills[account]
        faults = [text for bad, text in ((abs(amount - eur) > TOLERANCE, "another amount"), (unit != "EUR", "another currency"),
                                         (len(lines) != count, "another number of lines"),
                                         (abs(sum(lines) - eur) > TOLERANCE, "the lines do not add up")) if bad]
        if faults:
            wrong += 1
            print("WRONG bill %d of %d: %s" % (place, len(want), ", ".join(faults)))
    print("%d bills, EUR %.4f, %d wrong" % (len(want), sum(b[0] for b in bills.values()), wrong))
    return wrong


def cmd_shared_bills(args):
    groups = collections.defaultdict(list)
    for c in read_expected(args.expected):
        if c["shared"]:
            groups[c["segment"], SHARED_CASES[c["case"]], c["bucket"]].append(c)
    accounts, want, company = {}, {}, []
    for segment in SEGMENTS:
        kinds = collections.defaultdict(list)
        for s, kind, bucket in groups:
            kinds[kind].extend([bucket] if s == segment else [])
        for kind, bucket in [(kind, b) for kind, buckets in kinds.items() for b in buckets[:args.bills]]:
            members = groups[segment, kind, bucket]
            accounts[bucket], want[bucket] = {}, (sum(c["eur"] for c in members), len(members))
            company += members if segment == ENTERPRISE else []
    passes = collections.defaultdict(list)
    for c in read_expected(args.expected):
        if c.get("once") and c["segment"] == ENTERPRISE:
            passes[c["case"]].append(c)
    for c in [c for people in passes.values() for c in people[:args.bills]]:
        account = "acc-" + c["supi"]  # a pass is one line, what it covers costs nothing more
        accounts[account], want[account] = {"subscriberIdentifier": c["supi"]}, (c["once"] + c["eur"], 2 if c["eur"] else 1)
    accounts["company"] = {"subscriberIdentifiers": [c["supi"] for c in company]}
    want["company"] = (sum(c["eur"] for c in company), len(company))
    return 1 if compare_bills(billing_api(args, accounts), want) or not company else 0


def cmd_bills(args):
    table = sb.bundle_table(sb.load_bundles(args.bundles))
    charged = {}
    with open(args.cdrs) as f:
        for line in f:
            supi, lines, eur = line.rstrip("\n").split("\t")
            charged[supi] = (float(eur), int(lines))
    business = ["imsi-%015d" % (args.first_imsi + i) for i in range(args.count) if table[i % 100]["segment"] == ENTERPRISE]
    want = {"acc-" + s: charged[s] for s in [s for s in business if s in charged][:args.bills]}
    bills = billing_api(args, {a: {"subscriberIdentifier": a.removeprefix("acc-")} for a in want})
    return 1 if compare_bills(bills, want) or len(want) < args.bills else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)

    def command(name, function, *required):
        c = commands.add_parser(name)
        for option in required:
            c.add_argument(option, required=True, type=int if option in ("--first-imsi", "--first-msisdn", "--count") else str)
        c.set_defaults(run=function)
        return c
    for c in (command("shared-balances", cmd_shared, "--first-imsi"),
              command("run", cmd_run, "--first-imsi", "--first-msisdn", "--out")):
        c.add_argument("--each", type=int, default=100, help="customers of each segment for each case")
    c.add_argument("--wait", type=int, default=35, help="seconds until the CHF has the new offerings")
    command("check", cmd_check, "--expected", "--cdrs", "--balances")
    for c in (command("shared-bills", cmd_shared_bills, "--expected", "--period-start", "--period-end"),
              command("bills", cmd_bills, "--first-imsi", "--count", "--cdrs", "--period-start", "--period-end")):
        c.add_argument("--bills", type=int, default=100)
    c.add_argument("--bundles", default=sb.HERE + "/bundles.json")
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
