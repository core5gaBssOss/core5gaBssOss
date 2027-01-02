#!/usr/bin/env python3
"""The packages of docs/PRODUCT_PACKAGES.md: one price for 30 days, with amounts of several services in it (ADR-1006).

  packages.py run   --first-imsi N --first-msisdn N --state state.json [--month-over FILE]
  packages.py check --state state.json --cdrs cdrs.tsv --balances balances.tsv
  packages.py table > docs/PRODUCT_PACKAGES.md

Every included amount is used inside, to its last unit, and beyond it. The buyer and the members of a shared package take turns. With
--month-over the script writes that file, waits until it is gone (the caller has ended the 30 days in the database), and checks that
each package was paid and filled again. Drones, vehicles, tags, robots and phones are simulated: the requests are those of an SMF or NEF.
"""
import argparse
import json
import os
import sys
import time

import idea_products as ip
import product_round as pr
import roaming_sessions as rs
import seed_bundles as sb

CHANGES = sb.ORDERS.replace("customerOrder", "customerChange")
INCLUDED = sb.ORDERS.replace("customerOrder", "included/")
START = 2000.0
ip.START = START
UNITS = {"GB": 10 ** 9, "MB": 10 ** 6, "HOUR": 3600, "MIN": 60, "unit": 1}
C, E = pr.CONSUMER, pr.ENTERPRISE


def link(text, groups, unit="GB", scope=None, **where):
    return {"text": text, "groups": groups, "unit": unit, "scope": scope, "where": where}


# What can be in a package. A data service with a scope has its own price, so it stands before "data".
SERVICES = {
    "data": link("data", [pr.DATA]),
    "wifi": link("Wi-Fi data", [pr.DATA], scope={"ratType": pr.WIFI}, rat="WLAN"),
    "abroad": link("data abroad", [pr.DATA], scope={"roaming": True}, serving=pr.PARTNER),
    "satellite": link("satellite data", [pr.DATA], scope={"ratType": ["NR_LEO", "NR_GEO"]}, rat="NR_LEO"),
    "sensors": link("data of watches and sensors (RedCap)", [pr.DATA], scope={"ratType": "NR_REDCAP"}, rat="NR_REDCAP"),
    "private": link("data in the private network", [pr.DATA], scope={"dnnId": "factory"}, dnn="factory"),
    "premium": link("data on the premium slice", [pr.DATA], scope={"sNSSAI": pr.S2}, slice_=pr.S2),
    "low-latency": link("low-latency data (URLLC slice)", [pr.DATA], scope={"sNSSAI": pr.URLLC}, slice_=pr.URLLC),
    "urllc-hours": link("low-latency link (URLLC slice)", [pr.DATA], "HOUR", {"sNSSAI": pr.URLLC, "dnnId": "control"}, slice_=pr.URLLC,
                        dnn="control"),
    "vehicle-data": link("vehicle data (V2X slice)", [pr.DATA], scope={"sNSSAI": pr.V2X}, slice_=pr.V2X),
    "v2x-hours": link("remote driving link (V2X slice)", [pr.DATA], "HOUR", {"sNSSAI": pr.V2X, "dnnId": "control"}, slice_=pr.V2X,
                      dnn="control"),
    "iot-data": link("data on the IoT slice", [pr.DATA], scope={"sNSSAI": pr.IOT}, slice_=pr.IOT),
    "machine-data": link("machine data (HMTC slice)", [pr.DATA], scope={"sNSSAI": pr.HMTC}, slice_=pr.HMTC),
    "calls": link("calls (VoNR and VoLTE)", [pr.VONR, pr.VOLTE], "MIN"),
    "sms": link("SMS", [pr.SMS], "unit"),
    "edge": link("edge requests", [pr.EDGE], "unit"),
    "nearby": link("nearby matches", [pr.NEARBY], "unit"),
    "quality": link("quality-on-demand requests", [pr.API], "unit"),
    "location": link("location requests", [pr.PARTNERS], "unit"),
    "analytics": link("network analytics requests", [pr.ANALYTICS], "unit"),
    "tags": link("tag requests (Ambient IoT)", [pr.TAGS], "unit"),
    "flight-info": link("flight information requests", [pr.DRONES], "unit"),
    "flight-control": link("drone traffic requests", [pr.DRONE_TRAFFIC], "unit"),
    "vehicle-setup": link("vehicle settings", [pr.VEHICLES], "unit"),
    "vehicle-messages": link("vehicle messages", [pr.CONNECTED], "unit"),
}
# EUR for 1 GB, 1 hour, 100 minutes or 100 requests beyond the amount.
BEYOND = {"data": 1.0, "wifi": 0.2, "abroad": 4.0, "satellite": 8.0, "sensors": 1.0, "private": 0.5, "premium": 2.0, "low-latency": 5.0,
          "urllc-hours": 12.0, "vehicle-data": 3.0, "v2x-hours": 10.0, "iot-data": 0.4, "machine-data": 4.0, "calls": 2.0, "sms": 4.0,
          "edge": 2.0, "nearby": 3.0, "quality": 2.0, "location": 5.0, "analytics": 5.0, "tags": 2.0, "flight-info": 8.0,
          "flight-control": 10.0, "vehicle-setup": 5.0, "vehicle-messages": 3.0}
PER = {"GB": (1, "GB"), "HOUR": (1, "HOUR"), "MIN": (100, "MIN"), "unit": (100, "unit")}


def pack(area, name, segment, eur, amounts, idea, members=0, stop=(), limit=None):
    """`members` who share it with the buyer; `stop`: services that end with their amount, the others go on at a price; `limit`:
    (service, amount) of each member."""
    return {"area": area, "name": name, "segment": segment, "eur": eur, "amounts": amounts, "idea": idea, "members": members,
            "stop": set(stop), "limit": limit}


PEOPLE, DRONE, CAR, THINGS, MEDICAL, FACTORY, COMPANY = (
    "People and families", "Drones", "Vehicles (V2X)", "IoT and Ambient IoT", "Medical (URLLC)", "Industry and private networks",
    "Companies and partners")
PACKAGES = [
    pack(PEOPLE, "Campus", C, 12, {"data": 30, "wifi": 20, "calls": 200, "sms": 100}, "Students: campus Wi-Fi has its own amount."),
    pack(PEOPLE, "Family Circle", C, 45, {"data": 60, "calls": 2000, "sms": 500}, "One package for the family, with a limit for each child.",
         members=3, limit=("data", 5)),
    pack(PEOPLE, "First Phone", C, 6, {"data": 3, "calls": 100, "sms": 50}, "Children: it stops when it is used up, never an extra cost.",
         stop=("data", "calls", "sms")),
    pack(PEOPLE, "Stay Close", C, 10, {"data": 5, "calls": 1000, "sms": 200, "location": 60},
         "Seniors: the family can ask where a grandparent is.", members=1),
    pack(PEOPLE, "Game On", C, 25, {"data": 30, "low-latency": 20, "edge": 5000}, "Gamers: low latency and servers at the edge."),
    pack(PEOPLE, "Go Live", C, 35, {"premium": 50, "data": 20, "quality": 100}, "Creators: live video on the premium slice."),
    pack(PEOPLE, "Globetrotter", C, 30, {"data": 20, "abroad": 10, "satellite": 1, "calls": 300}, "Travellers: at home, abroad and by satellite."),
    pack(PEOPLE, "Festival Crew", C, 15, {"premium": 10, "nearby": 200, "sms": 100}, "Friends find each other in the crowd.", members=3),
    pack(PEOPLE, "Mountain Safe", C, 14, {"data": 5, "satellite": 2, "location": 100, "sms": 100}, "Hikers: help also without a mast."),
    pack(PEOPLE, "Sports Tracker", C, 9, {"sensors": 5, "data": 5, "nearby": 100}, "A watch, a phone and partners to run with."),
    pack(PEOPLE, "Home Office", C, 28, {"data": 40, "wifi": 40, "calls": 1000, "quality": 200}, "Meetings that stay clear."),
    pack(DRONE, "Weekend Pilot", C, 15, {"data": 10, "flight-info": 100, "flight-control": 100, "low-latency": 5},
         "Hobby pilots: a safe flight is included."),
    pack(DRONE, "Drone School", E, 60, {"low-latency": 20, "flight-info": 500, "flight-control": 500, "data": 20},
         "Pupils share one package, each with a limit.", members=3, limit=("flight-control", 100)),
    pack(DRONE, "Sky Delivery", E, 180, {"urllc-hours": 40, "flight-control": 2000, "tags": 1000, "location": 1000},
         "Drones and parcel tags in one package.", members=3),
    pack(DRONE, "Farm Wings", E, 70, {"low-latency": 20, "iot-data": 20, "flight-control": 500, "analytics": 200},
         "Drones over the fields, sensors in them.", members=2),
    pack(DRONE, "Bridge Inspector", E, 95, {"premium": 40, "low-latency": 10, "flight-info": 300, "quality": 200},
         "Sharp video of bridges and power lines.", members=2),
    pack(DRONE, "Rescue From Above", E, 120, {"urllc-hours": 30, "flight-control": 1000, "satellite": 3, "calls": 500, "location": 500},
         "Search and rescue, also without a mast.", members=3),
    pack(DRONE, "Swarm Show", E, 150, {"low-latency": 30, "flight-control": 5000, "edge": 5000}, "Light shows with many drones.", members=3),
    pack(DRONE, "Site Watch", E, 80, {"premium": 30, "flight-control": 600, "tags": 1000}, "Drones watch a building site and count its tools.",
         members=2),
    pack(DRONE, "Drone Taxi Trial", E, 250, {"urllc-hours": 60, "flight-control": 3000, "flight-info": 1000, "analytics": 500, "premium": 20},
         "Control link, corridor and forecast together.", members=2),
    pack(CAR, "Connected Car", C, 20, {"vehicle-data": 10, "data": 20, "calls": 200, "vehicle-messages": 1000},
         "The car and its passengers.", members=1),
    pack(CAR, "Camper Van", C, 24, {"vehicle-data": 5, "data": 20, "abroad": 10, "satellite": 1}, "On the road in many countries."),
    pack(CAR, "Truck Convoy", E, 160, {"vehicle-messages": 20000, "vehicle-data": 30, "abroad": 20, "calls": 1000},
         "Trucks that drive close together share it.", members=3),
    pack(CAR, "Remote Driver", E, 300, {"v2x-hours": 80, "quality": 1000, "vehicle-setup": 500}, "A person drives from far away.", members=2),
    pack(CAR, "Robotaxi Fleet", E, 400, {"vehicle-data": 60, "v2x-hours": 40, "vehicle-messages": 30000, "edge": 20000, "data": 40},
         "Cars without a driver, with help from a person.", members=3),
    pack(CAR, "City Bus", E, 130, {"vehicle-data": 20, "wifi": 60, "vehicle-messages": 10000, "location": 1000},
         "Priority at lights, Wi-Fi for passengers.", members=3),
    pack(CAR, "Blue Light Priority", E, 220, {"vehicle-messages": 5000, "v2x-hours": 20, "calls": 2000, "quality": 1000},
         "Other cars hear that an ambulance comes.", members=3),
    pack(CAR, "Smart Crossing", E, 90, {"vehicle-messages": 20000, "edge": 10000, "analytics": 300}, "Traffic lights that talk to cars.",
         members=2),
    pack(CAR, "Car Share", E, 110, {"vehicle-data": 20, "vehicle-setup": 1000, "location": 1000, "data": 20},
         "Each car has a limit, the fleet one package.", members=3, limit=("vehicle-data", 4)),
    pack(THINGS, "My Things", C, 9, {"sensors": 10, "tags": 500, "iot-data": 2}, "One package for the watch, the pet and the keys.", members=2),
    pack(THINGS, "Smart Home", C, 11, {"iot-data": 10, "wifi": 20, "tags": 200}, "Heating, doors and meters."),
    pack(THINGS, "Pet Finder", C, 5, {"sensors": 1, "location": 100, "sms": 20}, "It stops when it is used up.",
         stop=("sensors", "location", "sms")),
    pack(THINGS, "Smart Meter 1000", E, 50, {"iot-data": 20, "tags": 5000, "sms": 1000}, "Many meters, one package.", members=3),
    pack(THINGS, "Cold Chain", E, 85, {"tags": 10000, "sensors": 10, "location": 1000}, "Is the vaccine still cold, and where is it?",
         members=3),
    pack(THINGS, "Green Field", E, 45, {"iot-data": 10, "satellite": 2, "tags": 2000}, "Fields far from a mast.", members=2),
    pack(THINGS, "Shelf Count", E, 65, {"tags": 20000, "wifi": 30, "edge": 5000}, "A shop that counts itself.", members=2),
    pack(THINGS, "City Sensors", E, 100, {"iot-data": 40, "analytics": 500, "machine-data": 5}, "Air, noise, parking and light.", members=3),
    pack(MEDICAL, "Remote Surgery Link", E, 900, {"urllc-hours": 60, "premium": 60, "quality": 500},
         "Theatre and surgeon on a low-latency link. It never stops: beyond the amount a price holds.", members=2),
    pack(MEDICAL, "Ambulance Live", E, 260, {"low-latency": 30, "vehicle-messages": 3000, "calls": 1000, "location": 500},
         "The hospital sees the patient before arrival.", members=3),
    pack(MEDICAL, "Hospital Campus", E, 500, {"private": 60, "low-latency": 40, "tags": 20000, "calls": 5000, "edge": 10000},
         "Beds, pumps, calls and pictures in one package.", members=3),
    pack(MEDICAL, "Care at Home", E, 120, {"sensors": 20, "calls": 1000, "sms": 1000, "location": 300}, "Wearables tell the nurse in time.",
         members=3, limit=("sensors", 3)),
    pack(MEDICAL, "Medical Courier Drone", E, 280, {"urllc-hours": 30, "flight-control": 1500, "tags": 1000, "sensors": 5},
         "Blood and samples by air, with a tag that watches the cold.", members=2),
    pack(MEDICAL, "Tele Intensive Care", E, 650, {"low-latency": 60, "machine-data": 20, "analytics": 500, "calls": 2000},
         "One specialist helps many wards.", members=3),
    pack(MEDICAL, "Mobile Clinic", E, 210, {"premium": 40, "satellite": 4, "calls": 1000, "vehicle-data": 10}, "A clinic on wheels, also far away.",
         members=2),
    pack(MEDICAL, "Rehab Robot", E, 320, {"urllc-hours": 40, "sensors": 10, "edge": 10000}, "A robot trains with the patient at home.", members=2),
    pack(FACTORY, "Robot Line", E, 450, {"machine-data": 50, "private": 60, "edge": 50000, "analytics": 500}, "Robots on the HMTC slice.",
         members=3),
    pack(FACTORY, "Smart Port", E, 380, {"private": 60, "urllc-hours": 40, "tags": 30000, "vehicle-data": 20}, "Cranes, containers and trucks.",
         members=3),
    pack(FACTORY, "Mine Remote", E, 420, {"urllc-hours": 80, "private": 40, "satellite": 4, "location": 2000}, "Machines work, people stay outside.",
         members=3),
    pack(FACTORY, "Warehouse One", E, 190, {"private": 40, "tags": 50000, "sensors": 10, "wifi": 40}, "Scanners, tags and Wi-Fi.", members=3),
    pack(FACTORY, "Energy Grid", E, 270, {"low-latency": 20, "iot-data": 40, "analytics": 1000, "satellite": 2}, "The grid reacts at once.",
         members=2),
    pack(COMPANY, "Smart Office", E, 140, {"data": 60, "wifi": 60, "calls": 5000, "sms": 1000, "quality": 500},
         "One package for a team, with a limit for each.", members=4, limit=("data", 10)),
    pack(COMPANY, "Event Broadcaster", E, 340, {"premium": 100, "edge": 10000, "quality": 1000, "flight-control": 300},
         "Cameras on the ground and in the air.", members=3),
    pack(COMPANY, "App Builder", E, 75, {"quality": 1000, "location": 1000, "analytics": 500, "nearby": 1000, "edge": 5000},
         "Five network APIs for one price; it stops, so a fault in an app costs nothing.", members=2,
         stop=("quality", "location", "analytics", "nearby", "edge")),
    pack(COMPANY, "Field Service", E, 115, {"data": 40, "calls": 3000, "tags": 2000, "location": 1000, "satellite": 1},
         "Technicians and their tools.", members=4),
    pack(COMPANY, "Everything Shared", E, 990, {
        "data": 40, "wifi": 20, "abroad": 5, "satellite": 1, "sensors": 5, "private": 20, "premium": 20, "low-latency": 10, "v2x-hours": 10,
        "iot-data": 10, "machine-data": 5, "calls": 3000, "sms": 1000, "edge": 5000, "nearby": 500, "quality": 500, "location": 500,
        "analytics": 500, "tags": 5000, "flight-info": 200, "flight-control": 500, "vehicle-setup": 200, "vehicle-messages": 2000},
         "People, drones, cars, robots and things of one company in one package.", members=4),
]


def amount_of(service, n):
    return int(round(n * UNITS[SERVICES[service]["unit"]]))


def make_offering(package):
    made = []
    order = sorted(package["amounts"], key=lambda s: -len(SERVICES[s]["scope"] or {}))  # the closest first
    for service in order:
        what = SERVICES[service]
        amount, unit = PER[what["unit"]]
        groups = what["groups"]
        body = sb.price_body("LAB package", pr.p(what["text"], groups if len(groups) > 1 else groups[0], amount, unit, BEYOND[service],
                                                 what["scope"]))
        body["prodSpecCharValueUse"].append({"id": "included", "name": "included", "productSpecCharacteristicValue": [{"value": {
            "name": service, "amount": package["amounts"][service], "unit": what["unit"],
            "then": "stop" if service in package["stop"] else "pay"}}]})
        made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", body)["id"]})
    made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", {
        "name": "LAB package: 30 days", "priceType": "oneTime", "lifecycleStatus": "Active",
        "price": {"unit": "EUR", "value": package["eur"]}})["id"]})
    return sb.post(sb.CATALOG + "/productOffering", {
        "name": "LAB package: " + package["name"], "lifecycleStatus": "Active", "isSellable": True, "productOfferingPrice": made,
        "productOfferingTerm": [{"name": "duration", "duration": {"amount": 30, "units": "day"}}]})["id"]


class Play(ip.Play):
    """One bought package: `owner` and its members m1, m2, ... Each has an own balance for what goes beyond."""

    def __init__(self, package, first_imsi):
        roles = ["owner"] + ["m%d" % (i + 1) for i in range(package["members"])]
        super().__init__(package["name"], package["segment"], dict.fromkeys(roles, "own"), None, first_imsi)
        self.factor, self.package, self.roles = 1.0, package, roles

    def buy(self):
        limit = self.package["limit"]
        more = {"members": [self.who[r] for r in self.roles[1:]]} if self.package["members"] else {}
        if limit:
            more["memberLimits"] = {limit[0]: {"amount": limit[1], "unit": SERVICES[limit[0]]["unit"]}}
        self.call("POST", CHANGES, {"idempotencyKey": "pack-" + self.who["owner"], "supi": self.who["owner"], "action": "buy",
                                    "productOfferingId": self.offering, "renew": True, **more}, "200")
        self.money["owner"] -= 0 if self.postpaid else self.package["eur"]

    def left(self, service, role="owner"):
        """(what is left of it, when it ends)"""
        for one in json.loads(self.call("GET", INCLUDED + self.who[role], None, "200")[1]):
            if one["name"] == service:
                if one["held"] != 0:
                    raise ip.Wrong("%s of %s is still held" % (one["held"], service))
                return one["left"], one["until"]
        raise ip.Wrong("no %s in the package of %s" % (service, role))

    def expect_left(self, service, units):
        got = self.left(service)[0]
        if got != units:
            raise ip.Wrong("%s of %s left, expected %s" % (got, service, units))

    def session(self, role, service, units, group):
        """As an SMF: it uses what it was granted, reports it and asks again. Returns what was used."""
        what = SERVICES[service]
        unit = "totalVolume" if what["unit"] == "GB" else "time"
        shape = pr.n40(group, **what["where"], **{unit: 1})[2]
        used, sequence, url = 0, 1, rs.SESSIONS

        def body(ask):
            out = shape(self.who[role], 1)
            usage = {"ratingGroup": group}
            if ask:
                usage["requestedUnit"] = {}
            if sequence > 1:
                usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, unit: used}]
            out.update(invocationSequenceNumber=sequence, multipleUnitUsage=[usage])
            return out
        where, text = self.call("POST", url, body(True), "201", chf=True)
        while True:
            self.answer = text
            granted = json.loads(text)["multipleUnitInformation"][0].get("grantedUnit", {}).get(unit, 0)
            used += min(granted, units - used)
            sequence += 1
            if used >= units or not granted:
                break
            _, text = self.call("POST", where + "/update", body(True), "200", chf=True)
        self.call("POST", where + "/release", body(False), "204", chf=True)
        return used

    def take(self, role, service, units, beyond=0, group=None):
        """Uses `units` of the package and then `beyond` more, which are paid."""
        what = SERVICES[service]
        group = group or what["groups"][0]
        amount, unit = PER[what["unit"]]
        eur = BEYOND[service] * beyond / (amount * UNITS[unit])
        if what["unit"] == "unit":
            self.event(role, event_of(group, units + beyond), 0.0)
            self.charges.pop()
        else:
            used = self.session(role, service, units + beyond, group)
            if used != units + beyond:
                raise ip.Wrong("%s of %s were served, expected %s" % (used, service, units + beyond))
        if eur:
            self.paid(role, group, eur)

    def nothing_more(self, role, service):
        what = SERVICES[service]
        group = what["groups"][0]
        if what["unit"] == "unit":
            self.refused(role, event_of(group, 1))
        elif self.session(role, service, 1000, group) != 0:
            raise ip.Wrong("%s went on after its end: %s" % (service, self.answer))

    def month(self):
        """Each amount: 40 percent, then to its last unit, then beyond."""
        for n, (service, amount) in enumerate(self.package["amounts"].items()):
            what, units = SERVICES[service], amount_of(service, amount)
            small = amount_of(service, {"GB": 0.25, "HOUR": 0.25, "MIN": 7, "unit": 3}[what["unit"]])
            stop, limit = service in self.package["stop"], self.package["limit"]
            first, second = self.roles[n % len(self.roles)], self.roles[(n + 1) % len(self.roles)]
            rest = units
            if limit and limit[0] == service:
                own = amount_of(service, limit[1])  # one member takes all it may, and pays from there on
                self.take("m1", service, own, small)
                rest -= own
                self.expect_left(service, rest)
                first = second = "owner"
            part = units * 2 // 5
            self.take(first, service, part)
            rest -= part
            self.expect_left(service, rest)
            if stop:
                self.take(second, service, rest, group=what["groups"][-1])
                self.expect_left(service, 0)
                self.nothing_more(first, service)
            else:
                half = rest // 2
                self.take(second, service, half, group=what["groups"][-1])
                self.take(first, service, rest - half, small)  # one use across the end
                self.expect_left(service, 0)
                self.take(second, service, 0, small)
            self.expect_left(service, 0)

    def next_month(self, before):
        """Paid and filled again, and free again."""
        self.money["owner"] -= 0 if self.postpaid else self.package["eur"]
        end = time.time() + 300  # all packages of a round end at the same moment (ADR-1072)
        while not [x for x in json.loads(self.call("GET", INCLUDED + self.who["owner"], None, "200")[1]) if x["until"] != before]:
            if time.time() > end:  # between the end and the renewal there is no package for some seconds
                raise ip.Wrong("the package was not renewed")
            time.sleep(1)
        for n, (service, amount) in enumerate(self.package["amounts"].items()):
            self.expect_left(service, amount_of(service, amount))
            some = max(1, amount_of(service, amount) // 100)
            self.take(self.roles[n % len(self.roles)], service, some)
            self.expect_left(service, amount_of(service, amount) - some)


def event_of(group, units):
    """The request of the function that charges this service: SMSF, EES, 5G DDNMF or NEF."""
    make = {pr.SMS: pr.sms, pr.EDGE: pr.edge, pr.NEARBY: pr.nearby}.get(group)
    return make(units) if make else pr.api_call(units, group)


def cmd_run(args):
    if args.only:
        PACKAGES[:] = [p for p in PACKAGES if p["name"] in args.only]
    plays, orders, number, imsi = [], {}, args.first_msisdn, args.first_imsi
    offerings = ip.in_threads(make_offering, PACKAGES, args.threads)
    own = {}
    for segment in pr.SEGMENTS:
        play = ip.Play("own product", segment, {"user": "general"}, None, imsi)
        own[segment] = ip.make_offerings(play)["general"]
    for time_ in range(args.times):
        for package, offering in zip(PACKAGES, offerings):
            play = Play(package, imsi)
            play.offering, play.msisdn, play.postpaid = offering, {}, time_ % 2 == 1
            for role, supi in play.who.items():
                play.msisdn[role] = str(number)
                orders[supi] = (sb.ORDERS, {
                    "idempotencyKey": "pack-customer-" + supi, "supi": supi, "msisdn": str(number), "segment": play.segment,
                    "chargingMode": "POSTPAID" if play.postpaid else "PREPAID", "productOfferingId": own[play.segment],
                    "individual": {"givenName": "Package", "familyName": role},
                    "initialBalance": {"usageType": "monetary", "unit": "EUR", "amount": START},
                    "sim": {"k": "0" * 32, "opc": "1" * 32}})
                number, imsi = number + 1, imsi + 1
            plays.append(play)
    pr.post_many(orders, "201", sb.curl_tls())
    print("%d packages, %d bought, %d customers, %d of them postpaid" % (
        len(PACKAGES), len(plays), len(orders), sum(len(x.who) for x in plays if x.postpaid)), flush=True)
    time.sleep(args.wait)
    rs.token()

    def guarded(work):
        def one(play):
            if play.fault:
                return None
            try:
                return work(play)
            except (ip.Wrong, KeyError, ValueError, SystemExit) as e:
                play.fault = True
                faults.append("WRONG %s: %s" % (play.name, str(e)[:400]))
        return one
    faults, began = [], time.time()
    ip.in_threads(guarded(lambda play: (play.buy(), play.month())), plays, args.threads)
    print("the first month took %.0f s" % (time.time() - began), flush=True)
    if args.month_over:
        ends = ip.in_threads(guarded(lambda play: play.left(next(iter(play.package["amounts"])))[1]), plays, args.threads)
        with open(args.month_over, "w") as f:
            f.write("over\n")
        while os.path.exists(args.month_over):
            time.sleep(0.2)
        before = {id(play): end for play, end in zip(plays, ends)}
        ip.in_threads(guarded(lambda play: play.next_month(before[id(play)])), plays, args.threads)
    with open(args.state, "w") as f:
        json.dump([{"name": x.name, "segment": x.segment, "who": x.who, "money": x.money, "slack": x.slack, "charges": x.charges,
                    "purse": x.purse, "fault": x.fault} for x in plays], f)
    print("\n".join(sorted(faults)[:60]))
    print("%d packages bought, %d stopped" % (len(plays), len(faults)))
    return 1 if faults else 0


def cmd_check(args):
    ip.IDEAS = [(p["name"], None, None) for p in PACKAGES]
    return ip.cmd_check(args)


def shown(service, n):
    unit = {"GB": "GB", "HOUR": "h", "MIN": "min", "unit": ""}[SERVICES[service]["unit"]]
    return "%s %s%s" % (format(n, ","), unit + " " if unit else "", SERVICES[service]["text"])


def cmd_table(_):
    print("""# Packages: one price, several services

<!-- Generated by `python3 scripts/e2e-voice/packages.py table`. Do not edit by hand. -->

%d packages for v0.5.0 ([ADR-1006](decisions/ADR-1006-a-product-includes-amounts-that-run-out.md)): %d for consumers and %d for
enterprises. Each has one price for 30 days and includes an amount of several services. %d of them are shared: the buyer and the members
take from the same amounts, and %d also have a limit for each member. MMS is in none of them.

**How a package works**

- It starts again after 30 days with new amounts, as long as the balance covers the price. What is left is not taken along.
- The CHF never grants more than what is left. One use can go across the end: only the part beyond it is paid.
- Beyond an amount the prices of [the last table](#beyond-the-amount) hold. "Stops" means that nothing more is served.
- Prices and amounts are examples. They are in the catalogue and can be changed without new software.

**What is simulated:** drones, vehicles, tags, robots, medical devices and phones. The tests send the charging requests that an SMF or
NEF would send. The medical packages are products for a network, not medical devices, and nobody has certified them for medical use. It was
not checked whether other operators sell similar packages.""" % (
        len(PACKAGES), sum(p["segment"] == C for p in PACKAGES), sum(p["segment"] == E for p in PACKAGES),
        sum(p["members"] > 0 for p in PACKAGES), sum(p["limit"] is not None for p in PACKAGES)))
    number = 0
    for area in dict.fromkeys(p["area"] for p in PACKAGES):
        print("\n## %s\n\n| # | Package | For | EUR | Included in 30 days | Shared | Idea |\n|---|---|---|---|---|---|---|" % area)
        for p in (p for p in PACKAGES if p["area"] == area):
            number += 1
            shared = "yes" if p["members"] else "no"
            if p["limit"]:
                shared += ", each member at most " + shown(*p["limit"])
            print("| %d | **%s** | %s | %s | %s | %s | %s%s |" % (
                number, p["name"], "consumers" if p["segment"] == C else "enterprises", p["eur"],
                ", ".join(shown(s, n) for s, n in p["amounts"].items()), shared, p["idea"],
                " Stops at its end." if p["stop"] and "stops" not in p["idea"] else ""))
    print("\n## Beyond the amount\n\n| Service | EUR | For |\n|---|---|---|")
    for service, eur in BEYOND.items():
        print("| %s | %s | %s |" % (SERVICES[service]["text"], eur, {"GB": "1 GB", "HOUR": "1 hour", "MIN": "100 minutes",
                                                                     "unit": "100"}[SERVICES[service]["unit"]]))
    print("""
## How each package is tested

`scripts/test/packages-in-containers.sh` buys every package on the real CHF, catalogue, provisioning and balances. For each included
service it uses 40 percent, then the rest to the last unit, then more than that, and compares what is left, each charge and each
balance with amounts worked out by hand. In a shared package the buyer and the members take turns, and where there is a limit, one member
reaches it. Then the 30 days are ended in the database, and the test checks that the package was paid once more and is full again.""")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run")
    run.set_defaults(function=cmd_run)
    run.add_argument("--first-imsi", type=int, required=True)
    run.add_argument("--first-msisdn", type=int, required=True)
    run.add_argument("--state", required=True)
    run.add_argument("--wait", type=float, default=35, help="seconds until the CHF has read the catalogue")
    run.add_argument("--times", type=int, default=1, help="how often each package is bought")
    run.add_argument("--threads", type=int, default=12)
    run.add_argument("--only", action="append", help="only this package, for a quick look")
    run.add_argument("--month-over", help="this file tells the caller that the first month is done")
    check = commands.add_parser("check")
    check.set_defaults(function=cmd_check)
    for name in ("--state", "--cdrs", "--balances"):
        check.add_argument(name, required=True)
    commands.add_parser("table").set_defaults(function=cmd_table)
    args = parser.parse_args()
    return args.function(args)


if __name__ == "__main__":
    sys.exit(main())
