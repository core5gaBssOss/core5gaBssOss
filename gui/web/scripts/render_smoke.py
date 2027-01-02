#!/usr/bin/env python3
"""Render smoke test for the built GUI (ADR-0420): loads gui/web/dist in headless Chromium with the
BFF's real CSP header and canned /api responses (no network, no ports -- every request is served
by Playwright's router), opens each screen, and fails on any page error, console error, CSP
violation or JSON Forms "No applicable renderer/cell". It proves the bundle renders the derived
schemas under the production CSP; it does not exercise the BFF (the gtest security suite does).

Every page of every network function is opened with the settings that it is shipped with (ADR-1066).

Usage: render_smoke.py <dist_dir> [folder for pictures]   (needs the `playwright` Python package + its Chromium)
"""

from __future__ import annotations

import json
import mimetypes
import sys
import urllib.parse
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

from playwright.sync_api import sync_playwright

CSP = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
       "connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; "
       "frame-ancestors 'none'")
ME = {"userId": "u1", "username": "agent.a", "displayName": "Agent A", "orgUnit": "shop-a",
      "terminal": "terminal-shop-a",
      "permissions": ["customer_order:create", "customer_order:read", "product_offering:read",
                      "product_offering:create", "product_offering_price:read",
                      "product_offering_price:create", "nf_config:read", "nf_config:change", "company_limit:manage", "customer_consent:manage", "subscriber_data:read",
                      "node_status:read", "nf_restart:request", "li_config:read", "purse:manage", "charging_fact:read", "charging_fact:set", "charge:read", "function_table:read", "function_table:change"]}
NOW = int(time.time() * 1000)


def node(name, title, group, version=0, instances=()):
    return {"node": name, "title": title, "group": group, "version": version, "restartAsked": False, "instances": [
        {"instance": f"{name}-{i}", "host": f"{name}-{i}", "running": running, "started": NOW - 7_200_000,
         "seen": NOW - (0 if running else 600_000), "version": v, "fromEnvironment": [],
         "waiting": ["udr_storage_backend"] if running and v < version else [],
         "answers": {"good": 812_345, "clientErrors": 12, "serverErrors": 0},
         "databases": [{"setting": "database_url", "answers": db, "ms": 0.8}]}
        for i, (running, v, db) in enumerate(instances, 1)]}


REPO = Path(__file__).parents[3]
SCHEMAS = {p.name.removesuffix(".schema.json"): json.loads(p.read_text())
           for p in sorted((REPO / "gui/web/src/schemas/nf-config").glob("*.schema.json"))}
# Two need a person, one is down, one has never started, and all of the others run.
SPECIAL = {"udr": (3, [(True, 2, True)]), "smf": (0, [(True, 0, False)]), "chf": (1, [(True, 1, True), (False, 1, True)]),
           "smsc": (0, [(False, 0, True)]), "gmlc": (None, []), "amf": (0, [(True, 0, True), (True, 0, True)])}
NODES = {"central": True, "answers": True, "nodes": [
    node(name, schema.get("description", ""), schema.get("x-group", "Other"), *SPECIAL.get(name, (0, [(True, 0, True)])))
    for name, schema in SCHEMAS.items()]}


REPORTS = [0]


def next_report():
    """Ten seconds later: each function has answered more requests, not always as many."""
    REPORTS[0] += 1
    for i, one in enumerate(NODES["nodes"]):
        for instance in one["instances"]:
            if instance["running"]:
                instance["seen"] += 10_000
                instance["answers"]["good"] += (30 + 11 * (REPORTS[0] % 3)) * (len(SCHEMAS) - i)


def shipped(name):
    """The settings that a function is shipped with, as the server shows them."""
    file = REPO / "config" / f"{'nwdaf' if name == 'nwdaf-mtlf' else name}.json"
    content = {k: v for k, v in json.loads(file.read_text()).items() if not k.startswith("//")}
    if name == "amf":
        content["told_parameters"] = {"rules": [{}]}  # ADR-1051: one that is not filled in yet
    return {"nf": name, "editable": True, "started": True, "apply": "restart", "content": content, "versions": [
        {"version": 1, "createdBy": "anna", "createdAt": "2026-12-30", "appliedAt": "2026-12-30", "comment": "first"}]}


API = {
    "/api/me": ME,
    "/api/version": {"version": "9.8.7", "state": "in development", "installedAt": "2027-01-01T08:00:00Z"},
    "/api/nodes": NODES,
    "/api/nodes/udr/databases": {"node": "udr", "editable": True, "databases": [
        {"setting": "database_url", "kind": "PostgreSQL", "host": "postgres-udr", "port": 5432, "name": "udr",
         "user": "udr"}]},
    "/api/nodes/udm/databases": {"node": "udm", "editable": True, "databases": [  # ADR-1110
        {"setting": "settings", "kind": "PostgreSQL", "host": "postgres-chf", "port": 5432, "name": "settings", "user": "node_config"}]},
    "/api/nodes/udr/databases/database_url": {  # ADR-1068
        "kind": "PostgreSQL",
        "server": {"version": "18.1", "leads": True, "started": "2026-12-30T08:00:00+00:00", "bytes": 52428800, "connections": 41,
                   "connectionsMost": 200, "committed": 10, "rolledBack": 1, "deadlocks": 0, "temporaryBytes": 0, "fromMemoryPercent": 99.5,
                   "standbys": [{"name": "postgres-chf-2", "state": "streaming", "sync": "sync", "behindMs": 3}]},
        "tables": [{"schema": "udr", "name": "am_data", "about": "Access data", "partitions": 0, "rows": 100000, "bytes": 41943040,
                    "indexBytes": 1048576, "columns": 3, "deadRows": 12, "fullScans": 1, "indexScans": 900, "inserted": 5, "updated": 6,
                    "deleted": 7, "vacuumed": None, "analyzed": None, "rights": ["SELECT", "INSERT"]},
                   {"schema": "other", "name": "not_mine", "about": None, "partitions": 0, "rows": 1, "bytes": 1, "indexBytes": 1,
                    "columns": 1, "deadRows": 0, "rights": []}],
        "settings": [{"name": "max_connections", "value": "200", "unit": None, "default": "100", "category": "Connections",
                      "about": "Sets the most connections.", "from": "configuration file", "takesEffect": "restart",
                      "waitsForRestart": False},
                     {"name": "work_mem", "value": "4096", "unit": "kB", "default": "4096", "category": "Memory", "about": "Memory of a sort.",
                      "from": "default", "takesEffect": "at once", "waitsForRestart": False}],
        "sessions": [{"login": "udr", "program": "udr-1", "from": "172.30.0.9", "state": "idle", "since": "2026-12-30T08:00:00+00:00",
                      "transactionSince": None, "waitsFor": "Client", "blockedBy": 0}]},
    "/api/databases": {"databases": [  # ADR-1069
        {"node": "udr", "setting": "database_url", "kind": "PostgreSQL", "host": "postgres-udr", "port": 5432, "name": "udr", "user": "udr",
         "usedBy": ["udr"]},
        {"node": "chf", "setting": "cdr_event_bus_brokers", "kind": "Kafka", "host": "kafka-1:29092", "port": 0, "name": "chf.cdr", "user": "",
         "usedBy": ["chf"]}]},
    "/api/nodes/udr/databases/database_url/load": {
        "kind": "PostgreSQL", "waits": [], "indexes": {},
        "blocked": [{"login": "udr", "program": "udr-1", "seconds": 4.2, "by": "udr-2"}],
        "tables": [{"name": "udr.am_data", "bytes": 41943040, "rows": 100000, "fullReads": 2, "rowsReadInFull": 200000, "readByIndex": 900,
                    "written": 18, "changed": 6, "changedInPlace": 3, "deadRows": 12, "fromMemoryPercent": 99.1}],
        "statements": {"on": True, "list": [
            {"text": "SELECT * FROM udr.am_data WHERE ue_id = $1", "login": "udr", "calls": 900, "totalMs": 450, "meanMs": 0.5, "mostMs": 3,
             "rows": 900, "fromMemoryPercent": 99, "temporaryBytes": 0, "sharePercent": 90}]},
        "improvements": [{"level": "medium", "what": "Table udr.am_data has many dead rows", "why": "They take space.", "how": "Clean it up.",
                          "statement": "VACUUM (ANALYZE) udr.am_data;"}]},
    "/api/nodes/udr/databases/database_url/tables/udr.am_data": {
        "about": "Access data", "columns": [{"name": "ue_id", "type": "text", "required": True, "default": None, "about": "The SUPI", "key": True}],
        "indexes": [{"name": "am_data_pkey", "definition": "CREATE UNIQUE INDEX ...", "unique": True, "valid": True, "bytes": 1048576, "used": 900}],
        "rules": [{"name": "am_data_pkey", "kind": "primary key", "definition": "PRIMARY KEY (ue_id)"}], "partitions": []},
    "/api/nodes/udr/history": {"history": [
        {"version": 1, "at": 1767170000000, "by": "anna", "reason": "operator", "changes": [
            {"path": ["max_tps"], "old": {"value": 0}, "new": {"value": 77}},
            {"path": ["database_url"], "old": {"secret": True}, "new": {"secret": True}}]},
        {"version": 0, "at": 1767160000000, "by": "", "reason": "program", "changes": []}]},
    "/api/products": [{"id": "77", "product": {
        "name": "Old plan", "sellable": True, "currency": "EUR",
        "prices": [{"name": "data", "services": [1], "amount": 1, "unit": "GB", "price": 3}]}}],
    "/api/provisioning/purse/trip": {"purse": "trip", "state": "open", "remaining": 12, "members": ["imsi-1"],
                                     "confirmBy": ["imsi-2"], "confirmed": []},
    "/api/charging/facts/slice-1": {"slice-load": 42},
    "/api/charging/charges/abc": {"chargingDataRef": "abc", "decisions": []},
    "/api/tmf620/productOffering": [{"id": "1", "name": "Gold 5G", "lifecycleStatus": "Active"}],
    "/api/tmf620/productOfferingPrice": [],
    "/api/approvals": [],
    "/api/provisioning/included/imsi-999700000000001": [
        {"product": "Family Circle", "productOfferingId": "p", "name": "data", "unit": "octets", "left": 12.5e9,
         "held": 512e6, "until": "2027-01-29T12:00:00Z", "leftForThisMember": 2e9}],
}


PULSES = [0]


def pulse(path):
    """Counters that grow by 100 in each five seconds, as the server tells them (ADR-1069)."""
    PULSES[0] += 1
    n = PULSES[0]
    at = 1798780000000 + 5000 * n
    if "event_bus" in path:
        return {"kind": "Kafka", "at": at, "counters": {"written": 100 * n, "read": 50 * n}, "now": {"behind": 50 * n, "answerMs": 4.0},
                "brokers": [{"id": 1, "name": "kafka-1:29092", "controls": True, "leads": 6}],
                "topics": [{"name": "chf.cdr", "own": True, "partitions": 6, "copies": 3, "withoutLeader": 0, "copiesMissing": 2,
                            "written": 100 * n, "held": 100 * n, "settings": {"retention.ms": "604800000", "min.insync.replicas": "2"}}],
                "groups": [{"name": "analytics", "state": "Stable", "readers": 2, "behind": 4321, "partitions": 6,
                            "topics": [{"name": "chf.cdr", "behind": 4321}], "members": [{"program": "reader-1", "from": "/172.30.0.7"}]}],
                "improvements": [{"level": "high", "what": "Topic chf.cdr: 2 of 6 partitions miss a copy", "why": "w", "how": "h"}]}
    return {"at": at, "counters": {k: 100 * n for k in (
                "transactions", "rolledBack", "rowsRead", "rowsAdded", "rowsChanged", "rowsDeleted", "blocksFromMemory", "blocksFromDisk",
                "temporaryBytes", "deadlocks", "busyMs", "logBytes")},
            "now": {"connections": 41, "connectionsMost": 200, "active": 2, "waiting": 1, "idleInTransaction": 0,
                    "longestStatementSeconds": 4.2, "longestTransactionSeconds": 5}}


TEMPLATES = json.loads((Path(__file__).parents[1] / "src/schemas/product-templates.json").read_text())["templates"]


def go(page, *names):
    """Through the menu, as a person does."""
    for name in names:
        page.locator(".sidebar nav").get_by_role("link", name=name, exact=True).click()


def name_people(page):
    """An operator replaces each "@name" of a template by a balance."""
    for one in page.locator("input").all():
        if one.input_value().startswith("@"):
            one.fill(one.input_value()[1:])


def named(template):
    return json.loads(json.dumps(template).replace('"@', '"'))


def products(page, posted: list, problems: list[str]) -> None:
    """ADR-1043: each ready product goes through the form unchanged, and one is made by hand."""
    go(page, "Products")
    page.wait_for_selector("td:has-text('Old plan')")
    page.get_by_role("button", name="Show", exact=True).click()
    page.wait_for_selector("td:has-text('3 EUR for 1 GB')")
    go(page, "Ready products")
    page.get_by_label("Find a ready product").fill("Family")
    page.get_by_role("button", name="Use it").first.click()
    page.get_by_role("heading", name="New product").wait_for()
    page.get_by_label("Change reason *").fill("test")
    propose = page.get_by_role("button", name="Propose product")
    offered = [t for t in TEMPLATES if "product" in t]
    for i, template in enumerate(offered):
        page.get_by_label("Product template").select_option(str(i))
        if '"@' in json.dumps(template["product"]):
            propose.click()
            page.locator(".errors li", has_text="share.to").first.wait_for()  # not as it is
            name_people(page)
        posted.clear()
        propose.click()
        for _ in range(100):
            if posted:
                break
            page.wait_for_timeout(5)
        if not posted or posted[0][1] != named(template["product"]):
            said = page.locator(".errors li").all_inner_texts()
            problems.append(f"template {template['name']}: {said or posted}")
    page.get_by_role("button", name="Empty form").click()
    page.get_by_label("Product Name").fill("By hand")
    page.get_by_label("Price 1 Name").fill("town data")
    page.get_by_label("Price 1 Price").fill("2.5")
    page.get_by_label("Data", exact=True).check()
    rules = page.get_by_label("Price 1 add a rule")
    rules.select_option("when")
    page.get_by_label("Price 1 condition 1 Parameter").fill("snssai sst")
    page.locator(".picker li button").first.wait_for()
    page.get_by_label("Price 1 condition 1 Parameter").fill("sNSSAI")
    page.locator(".picker li button", has=page.get_by_text("sNSSAI", exact=True)).first.click()
    page.get_by_label("Price 1 condition 1 Value sst").fill("4")
    rules.select_option("chargedIf")
    page.get_by_label("Price 1 Charged If Fact").fill("arrived")
    page.get_by_label("Price 1 Charged If Test").select_option("is")
    value = page.get_by_label("Price 1 Charged If Value")
    value.select_option("true") if value.evaluate("e => e.tagName") == "SELECT" else value.fill("true")
    posted.clear()
    propose.click()
    page.wait_for_selector("text=Proposed. A second person decides")
    want = {"name": "By hand", "prices": [{
        "name": "town data", "services": [1], "amount": 1, "unit": "GB", "price": 2.5,
        "when": [{"parameter": "sNSSAI", "test": "is", "value": {"sst": 4}}],
        "chargedIf": {"fact": "arrived", "test": "is", "value": True}}]}
    if posted[0][1] != want:
        problems.append(f"the product made by hand: {posted}")
    go(page, "Products")
    page.get_by_role("button", name="Take out of sale").click()
    page.wait_for_timeout(100)
    if posted[-1] != ("/api/products/77/sale", {"sellable": False}):
        problems.append(f"out of sale: {posted[-1]}")

    go(page, "Purses")
    page.get_by_label("Name of the purse").fill("trip")
    page.get_by_role("button", name="Show purse").click()
    page.get_by_role("button", name="imsi-2 confirmed").wait_for()
    purses = [t["purse"] for t in TEMPLATES if "purse" in t]
    page.get_by_label("Purse template").select_option("0")
    page.wait_for_timeout(100)
    name_people(page)
    page.locator(".schema-form input[type=text]").first.fill("mine")
    page.get_by_role("button", name="Open purse").click()
    page.wait_for_timeout(200)
    if posted[-1] != ("/api/provisioning/purse", {**named(purses[0]), "purse": "mine"}):
        problems.append(f"purse: {posted[-1]} {page.locator('.errors li').all_inner_texts()}")

    go(page, "What prices depend on")
    page.get_by_label("Subject").fill("slice-1")
    page.get_by_role("button", name="Show facts").click()
    page.wait_for_selector("td:has-text('Load of the slice in percent')")
    page.get_by_label("Fact", exact=True).fill("slice-load")
    page.get_by_label("Value", exact=True).fill("7")
    page.get_by_label("Reason *").fill("measured")
    page.get_by_role("button", name="Set", exact=True).click()
    page.wait_for_timeout(100)
    if posted[-1] != ("/api/charging/facts/slice-1/slice-load", {"value": 7}):
        problems.append(f"fact: {posted[-1]}")
    page.get_by_label("Reference of the charge").fill("abc")
    page.get_by_role("button", name="Explain").click()
    page.wait_for_selector("pre:has-text('decisions')")


def told(page) -> None:
    """ADR-1051: a rule offers what the function has, one level after the other."""
    page.goto("https://oam.test/#/nf/amf/parameters")
    page.locator("fieldset, .array-table-layout, .control").first.wait_for()
    field = lambda name: page.locator(f"input[id*='{name}'][list]").first
    offers = lambda name, text: page.wait_for_function(
        "([id, text]) => [...document.getElementById(id).list.options].some((o) => o.value === text)",
        arg=[field(name).get_attribute("id"), text])
    field("operation").wait_for()
    offers("operation", "NAS REGISTRATION-REQUEST")
    offers("operation", "POST /namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages")
    field("operation").fill("NAS REGISTRATION-REQUEST")
    offers("parameter", "message:/Requested-NSSAI/")
    field("parameter").fill("message:/Requested-NSSAI/")
    offers("parameter", "message:/Requested-NSSAI/sst")
    offers("subject", "ue")


PARTS = 4  # browsers that share the functions
WANTED = [*SCHEMAS, "nwdaf-mtlf"]


def open_menu(page):
    page.locator(".sidebar .group").first.wait_for()  # a slow computer has not drawn the menu yet
    for group in page.locator(".sidebar .group[aria-expanded=false]").all_inner_texts():
        page.locator(".sidebar .group", has_text=group.split("\n")[0]).click()
    page.locator(".sidebar .group[aria-expanded=false]").first.wait_for(state="detached")


def menu(page, problems: list[str]) -> None:
    """ADR-1066: each function is in the menu, and the menu can be searched."""
    page.get_by_label("Search the menu").fill("no such thing")
    page.locator(".sidebar a.nf").first.wait_for(state="detached")
    page.get_by_label("Search the menu").fill("")
    open_menu(page)
    links = page.locator(".sidebar a.nf").evaluate_all("all => all.map((a) => a.getAttribute('href'))")
    if sorted(links) != sorted(f"#/nf/{name}" for name in WANTED):
        problems.append(f"functions in the menu: {set(links) ^ {f'#/nf/{n}' for n in WANTED}}")


def functions(page, names: list[str], problems: list[str]) -> int:
    """Each entry of the menu of each function shows something."""
    pages = 0
    open_menu(page)
    for name in names:
        page.locator(f".sidebar a.nf[href='#/nf/{name}']").click()
        page.locator(f".submenu a[href='#/nf/{name}/status'].active").wait_for()
        entries = page.locator(".submenu a").evaluate_all("all => all.map((a) => a.getAttribute('href'))")
        seen = set()
        for entry in entries:
            page.locator(f".submenu a[href='{entry}']").click()
            page.locator(f".submenu a[href='{entry}'].active").wait_for()
            pages += 1
            if "/settings/" in entry:
                page.locator(".schema-form .control, .schema-form fieldset").first.wait_for()
                seen |= set(page.locator(".schema-form [id^='#/properties/']").evaluate_all(
                    "all => all.map((e) => e.id.split('/')[2])"))
            page.locator(".page .panel h3").first.wait_for()
            text = page.locator(".page").inner_text()
            for bad in ("Loading...", "No applicable", "undefined", "[object Object]", "not available"):
                if bad in text and not (bad == "Loading..." and page.locator(".page", has_text=bad).count() == 0):
                    problems.append(f"{entry}: {bad}")
        if page.locator("aside.changes").count():
            problems.append(f"{name}: opening its pages changed {page.locator('aside.changes').inner_text()[:200]}")
    return pages


def change(page, posted: list, problems: list[str]) -> None:
    # One setting is changed, kept while I look elsewhere, and sent with a reason.
    page.goto("https://oam.test/#/nf/amf/find/amf_set_id")
    field = page.locator("input[id*='amf_set_id']")
    field.fill("5")
    page.wait_for_selector("text=1 changed setting of AMF, not sent")
    go(page, "Reference points")
    page.wait_for_selector("td:has-text('N4')")
    page.goto("https://oam.test/#/nf/amf")
    page.wait_for_selector("text=1 changed setting of AMF, not sent")
    page.get_by_label("Change reason *").fill("a second set")
    posted.clear()
    page.get_by_role("button", name="Submit change for approval").click()
    page.wait_for_selector("text=Sent. A second person decides under Approvals.")
    if posted != [("/api/config/amf", {"content": {**shipped("amf")["content"], "amf_set_id": 5}, "reason": "a second set"})]:
        problems.append(f"changed setting: {str(posted)[:300]}")
    # The browser drops its requests when the computer's network changes: a list is read again, and
    # nobody is told that a change was not made when it may have been.
    lost: list = []

    def lose(route):
        lost.append(route.request.method)
        return route.abort("connectionreset") if lost.count(route.request.method) == 1 else route.fallback()

    page.route("**/api/products", lose)
    page.goto("https://oam.test/#/products")
    page.wait_for_selector("td:has-text('Old plan')")
    page.unroute("**/api/products", lose)
    if len(lost) < 2:
        problems.append("the list of products was not read again")
    page.route("**/api/config/amf", lambda r: r.abort("connectionreset") if r.request.method == "POST" else r.fallback())
    page.goto("https://oam.test/#/nf/amf/find/amf_set_id")
    page.locator("input[id*='amf_set_id']").fill("6")
    page.get_by_label("Change reason *").fill("lost")
    page.get_by_role("button", name="Submit change for approval").click()
    page.locator("strong", has_text="it may have been carried out").wait_for()
    page.unroute("**/api/config/amf")
    page.get_by_role("button", name="Discard").click()
    for _ in range(2):  # the two losses that this test makes
        problems.remove("console.error: Failed to load resource: net::ERR_CONNECTION_RESET")
    # From a function to a new product for its service.
    page.goto("https://oam.test/#/nf/uae/products")
    page.locator(".chip", has_text="Drone traffic").get_by_role("button", name="New product").click()
    page.get_by_role("heading", name="New product").wait_for()
    page.wait_for_selector("summary:has-text('Drone traffic')")


TABLES = [dict(t, function=f["function"]) for p in sorted((Path(__file__).parents[3] / "bss/node-config/src/function_tables").glob("*.json"))
          for f in [json.loads(p.read_text())] for t in f["tables"]]
API["/api/tables"] = {"tables": TABLES}


def sample(column: dict, i: int):
    """A value that the column could have."""
    if column["type"] == "choice":
        return list(column["values"])[i % len(column["values"])]
    example = {"subscriber": ["", "imsi-999700000000017", ""], "note": ["", "Report 2027-114", "Test phone"],
               "name": ["One-time codes", "Advertising", "Premium numbers"], "number_begins": ["15550100", "15550200", "1900"]}
    if column["name"] in example:
        return example[column["name"]][i % 3]
    return {"text": f"4370816112345{i}", "integer": i, "number": i + 0.5, "boolean": i % 2 == 0,
            "time": f"2027-02-0{i}T12:00:00+00:00"}[column["type"]]


def table_rows(path: str) -> dict:
    table = next(t for t in TABLES if path == f"/api/tables/{t['function']}/{t['name']}/rows")
    return {"more": False, "rows": [{c["name"]: sample(c, i) for c in table["columns"]}
                                    | {"revision": 1, "changed_by": "cfg.engineer", "changed_at": "2027-01-02T12:00:00+00:00"} for i in (1, 2, 3)]}


def business_tables(page, posted: list, problems: list[str]) -> None:
    """ADR-1112: each table has its screen, and a device can be added, changed and read from a file."""
    for t in TABLES:
        API[f"/api/tables/{t['function']}/{t['name']}/history"] = {"changes": [
            {"id": 1, "row_key": {"digits": "43708161"}, "row_before": None, "row_after": None, "changed_by": "a", "reason": "first",
             "changed_at": "2027-01-02T12:00:00+00:00"}]}
        page.goto("https://oam.test/#/")
        page.locator("nav").get_by_role("link", name=t["title"], exact=True).click()
        page.get_by_role("heading", name=t["title"], exact=True).wait_for()
        page.locator("tbody tr").nth(2).wait_for()
        page.get_by_text("Who changed what").click()
        page.get_by_role("cell", name="first").wait_for()
    sent = lambda: [b for path, b in posted if path == "/api/tables/eir/equipment"]
    page.goto("https://oam.test/#/data/eir/equipment")
    page.get_by_role("button", name="Add", exact=True).click()
    page.get_by_label("IMEI, or its first digits").fill("1234")
    page.get_by_label("May be used").select_option("BLACKLISTED")
    page.get_by_role("button", name="Save", exact=True).click()
    page.locator("[role=alert]", has_text="does not have the right form").wait_for()
    page.get_by_label("IMEI, or its first digits").fill("35209900123456")
    page.get_by_role("button", name="Save", exact=True).click()
    page.locator("[role=alert]", has_text="A reason is required").wait_for()
    page.get_by_label("Reason *").fill("stolen, report 12")
    page.get_by_role("button", name="Save", exact=True).click()
    page.get_by_text("The function has it after about two seconds.").wait_for()
    if not sent() or sent()[-1]["rows"][0] | {"digits": "35209900123456", "status": "BLACKLISTED", "revision": 0} != sent()[-1]["rows"][0]:
        problems.append(f"the new device was not sent as entered: {sent()}")
    page.get_by_role("button", name="Change", exact=True).first.click()
    if page.get_by_label("IMEI, or its first digits").is_enabled():
        problems.append("the key of a row can be changed")
    page.get_by_role("button", name="Cancel").click()
    page.locator("input[type=file]").set_input_files({"name": "devices.csv", "mimeType": "text/csv", "buffer":
        b'digits;status;note\n35209901;Prohibited;"two; words"\n35209902;GREYLISTED;\n'})
    page.get_by_label("Reason *").fill("list of the police")
    page.get_by_role("button", name="Save all").click()
    page.get_by_text("2 rows are saved.").wait_for()
    if [(r["status"], r["note"]) for r in sent()[-1]["rows"]] != [("BLACKLISTED", "two; words"), ("GREYLISTED", None)]:
        problems.append(f"the file was not read as it is: {sent()[-1]}")
    page.locator("input[type=file]").set_input_files({"name": "bad.csv", "mimeType": "text/csv", "buffer": b"digits,status\n12,Prohibited\n"})
    page.locator("[role=alert]", has_text="Line 2").wait_for()


def pictures(page, folder: Path) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    page.set_viewport_size({"width": 1440, "height": 900})
    page.goto("https://oam.test/#/nf/amf")
    page.reload()  # as a person finds it: nothing is changed, and the menu is closed
    page.locator(".submenu").wait_for()
    for theme in ("brand", "contrast"):
        page.get_by_label("Colour theme").select_option(theme)
        for name, where in (("overview", ""), ("functions", "functions"), ("amf-status", "nf/amf"), ("amf-settings", "nf/amf/settings/security"),
                            ("chf-products", "nf/chf/products"), ("uae-products", "nf/uae/products"), ("ready", "products/ready"),
                            ("new-product", "products/new"), ("points", "points"),
                            *((f"table-{t['function']}-{t['name']}", f"data/{t['function']}/{t['name']}") for t in TABLES)):
            page.goto(f"https://oam.test/#/{where}")
            page.wait_for_timeout(150)
            page.locator(".sidebar").evaluate("e => e.scrollTo(0, 0)")
            page.screenshot(path=folder / f"{name}-{theme}.png")
    page.set_viewport_size({"width": 400, "height": 850})
    page.goto("https://oam.test/#/nf/amf")
    page.wait_for_timeout(150)
    page.screenshot(path=folder / "phone.png")


def session(dist: Path, part: int) -> tuple[list[str], int]:
    """One browser. Part 0 walks through the screens, each other part opens its share of the functions."""
    pages = 0
    html = ""
    problems: list[str] = []
    with sync_playwright() as p:
        browser = p.chromium.launch()
        page = browser.new_page()
        page.set_default_timeout(5000)
        page.on("pageerror", lambda e: (problems.append(f"pageerror: {e}"), print(e.stack[:600], file=sys.stderr)))
        page.on("console", lambda m: problems.append(f"console.{m.type}: {m.text}")
                if m.type in ("error", "warning") else None)

        posted: list = []

        def handle(route):
            path = urllib.parse.unquote(route.request.url.split("oam.test", 1)[1].split("?", 1)[0])
            if path.startswith("/api/"):
                if route.request.method == "POST":
                    posted.append((path, route.request.post_data_json))
                    if path.startswith("/api/tables/"):
                        return route.fulfill(status=200, content_type="application/json",
                                             body=json.dumps(table_rows(path) if path.endswith("/rows") else {"changed": 1}))
                    return route.fulfill(status=202, content_type="application/json", body="{}")
                if path == "/api/nodes":
                    next_report()
                if path.endswith("/pulse"):
                    return route.fulfill(status=200, content_type="application/json", body=json.dumps(pulse(path)))
                body = shipped(path.rsplit("/", 1)[1]) if path.startswith("/api/config/") else API.get(path)
                if body is None and path.startswith("/api/nodes/"):  # a function without anything of its own
                    body = {"databases": [], "editable": True, "history": []}
                return route.fulfill(status=200 if body is not None else 404,
                                     content_type="application/json",
                                     body=json.dumps(body if body is not None else {}))
            f = dist / ("index.html" if path in ("/", "") else path.lstrip("/"))
            if not f.is_file():
                return route.fulfill(status=404, body="")
            headers = {"content-security-policy": CSP} if f.name == "index.html" else {}
            return route.fulfill(status=200, body=f.read_bytes(), headers=headers,
                                 content_type=mimetypes.guess_type(f.name)[0] or "text/plain")

        page.route("**/*", handle)
        page.goto("https://oam.test/")
        if part:
            pages = functions(page, WANTED[part - 1::PARTS], problems)
            browser.close()
            return problems, pages
        page.locator(".topbar").get_by_text("Version 9.8.7 (in development)").wait_for()  # ADR-1075
        me = API.pop("/api/me")
        page.reload()
        page.locator(".login").get_by_text("Version 9.8.7 (in development)").wait_for()  # before the sign-in
        API["/api/me"] = me
        problems[:] = [p for p in problems if "404" not in p]  # the sign-in page asked who is there
        page.reload()
        # ADR-1022: what the functions say about themselves.
        page.wait_for_selector("text=connections answer")
        for state, count in (("Running", len(SCHEMAS) - 4), ("Needs attention", 2), ("Down", 1), ("Not started", 1)):
            page.locator("a.tile", has_text=state).get_by_text(str(count), exact=True).wait_for()
        for block in ("Access and sessions", "Policy, 2 of 2 running", "Databases and event bus"):  # the block diagram
            page.locator(f".blocks a[aria-label*='{block}']").first.wait_for()
        page.locator("a.tile", has_text="Down").click()
        page.locator("a.card", has_text="SMSC").wait_for()
        page.goto("https://oam.test/#/nf/udr")
        page.wait_for_selector("text=These changed settings take effect with a restart: udr_storage_backend.")
        page.wait_for_selector(".full-name:has-text('Unified Data Repository')")
        page.wait_for_selector(".full-name:has-text('TS 29.504')")
        page.locator(".blocks a[aria-label*='UDM']").wait_for()
        page.goto("https://oam.test/#/nf/udr/databases")
        page.wait_for_selector("td:has-text('postgres-udr:5432')")
        page.wait_for_selector("td:has-text('Answers in 0.8 ms')")
        page.get_by_role("button", name="Tables and load").click()
        page.locator(".tile", has_text="Connections").get_by_text("41 / 200").wait_for()
        page.locator(".tile", has_text="Transactions").get_by_text("20.0").wait_for(timeout=12_000)  # 100 in five seconds
        page.wait_for_selector("td:has-text('udr-2')")
        page.get_by_role("tab", name="Statements").click()
        page.wait_for_selector("text=WHERE ue_id = $1")
        page.get_by_role("tab", name="Improvements").click()
        page.wait_for_selector("text=VACUUM (ANALYZE) udr.am_data;")
        page.get_by_role("tab", name="Tables").click()
        page.get_by_role("button", name="Open table udr.am_data").click()
        for text in ("The SUPI", "PRIMARY KEY (ue_id)", "40.0 MB", "select, insert"):
            page.wait_for_selector(f"td:has-text('{text}')")
        if page.locator("text=other.not_mine").count():
            problems.append("a table that the function may not read is in its list")
        page.get_by_role("tab", name="Server", exact=True).click()
        page.wait_for_selector("td:has-text('41 of at most 200')")
        page.get_by_role("tab", name="Sessions").click()
        page.wait_for_selector("td:has-text('172.30.0.9')")
        page.get_by_role("tab", name="Server settings").click()
        page.wait_for_selector("td:has-text('after a restart')")
        if page.locator("text=work_mem").count():
            problems.append("a setting that nobody changed is shown at first")
        page.get_by_role("button", name="Change address", exact=True).click()
        page.wait_for_selector("text=New password (empty: it stays)")
        page.goto("https://oam.test/#/nf/udr/history")
        page.wait_for_selector("td:has-text('max_tps')")
        go(page, "Databases and event bus")
        page.get_by_role("row", name="chf.cdr").get_by_role("link", name="Open").click()
        page.locator(".tile", has_text="Missing copies").get_by_text("2", exact=True).wait_for()
        page.get_by_role("tab", name="Topics").click()
        page.wait_for_selector("td:has-text('7.0 days')")
        page.get_by_role("tab", name="Readers").click()
        page.wait_for_selector("td:has-text('chf.cdr: 4,321')")
        page.get_by_role("tab", name="Improvements").click()
        page.wait_for_selector("text=2 of 6 partitions miss a copy")
        page.goto("https://oam.test/#/nf/udr")
        menu(page, problems)
        business_tables(page, posted, problems)
        change(page, posted, problems)
        page.goto("https://oam.test/#/overview")
        page.locator(".chart svg .line").wait_for(timeout=25_000, state="attached")
        told(page)
        products(page, posted, problems)
        go(page, "TM Forum catalog")
        page.wait_for_selector("text=Propose a new productOffering")
        html = page.content()
        go(page, "Company limits", "Customer consent", "Subscriber data", "Approvals", "Onboarding")
        page.wait_for_selector("text=Submit order")
        html += page.content()
        page.get_by_label("SUPI", exact=True).last.fill("imsi-999700000000001")
        page.get_by_role("button", name="Show", exact=True).click()  # ADR-1006
        for text in ("Family Circle", "12.50 GB", "0.51 GB", "2.00 GB"):
            page.wait_for_selector(f"td:has-text('{text}')")
        if len(sys.argv) > 2:
            pictures(page, Path(sys.argv[2]))
        browser.close()
    for needle in ("No applicable renderer", "No applicable cell"):
        if needle in html:
            problems.append(needle)
    if 'type="password"' in html:
        problems.append("a password-type input exists (browsers would offer to save SIM keys)")
    if 'class="secret"' not in html:
        problems.append("the SIM key inputs are not rendered with the secret cell")
    return problems, pages


def main(dist: Path) -> int:
    with ProcessPoolExecutor(PARTS + 1) as pool:
        found = list(pool.map(session, [dist] * (PARTS + 1), range(PARTS + 1)))
    problems = [one for part, _ in found for one in part]
    pages = sum(n for _, n in found)
    if problems:
        print("\n".join(problems), file=sys.stderr)
        return 1
    print(f"render smoke OK: all screens rendered under the production CSP, no errors; "
          f"{pages} pages of {len(SCHEMAS) + 1} network functions")
    return 0


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1])))
