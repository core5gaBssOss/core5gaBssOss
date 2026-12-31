#!/usr/bin/env python3
"""Render smoke test for the built GUI (ADR-0420): loads gui/web/dist in headless Chromium with the
BFF's real CSP header and canned /api responses (no network, no ports -- every request is served
by Playwright's router), opens each screen, and fails on any page error, console error, CSP
violation or JSON Forms "No applicable renderer/cell". It proves the bundle renders the derived
schemas under the production CSP; it does not exercise the BFF (the gtest security suite does).

Usage: render_smoke.py <dist_dir> [screenshot of the included amounts] [and of the nodes] [and of the products]   (needs the `playwright` Python package + its Chromium)
"""

from __future__ import annotations

import json
import mimetypes
import sys
import time
from pathlib import Path

from playwright.sync_api import sync_playwright

CSP = ("default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
       "connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; "
       "frame-ancestors 'none'")
ME = {"userId": "u1", "username": "agent.a", "displayName": "Agent A", "orgUnit": "shop-a",
      "terminal": "terminal-shop-a",
      "permissions": ["customer_order:create", "customer_order:read", "product_offering:read",
                      "product_offering:create", "product_offering_price:read",
                      "product_offering_price:create", "nf_config:read", "nf_config:change", "company_limit:manage", "customer_consent:manage",
                      "node_status:read", "nf_restart:request", "purse:manage", "charging_fact:read", "charging_fact:set", "charge:read"]}
NOW = int(time.time() * 1000)


def node(name, title, group, version=0, instances=()):
    return {"node": name, "title": title, "group": group, "version": version, "restartAsked": False, "instances": [
        {"instance": f"{name}-{i}", "host": f"{name}-{i}", "running": running, "started": NOW - 7_200_000,
         "seen": NOW - (0 if running else 600_000), "version": v, "fromEnvironment": [],
         "waiting": ["udr_storage_backend"] if running and v < version else [],
         "answers": {"good": 812_345, "clientErrors": 12, "serverErrors": 0},
         "databases": [{"setting": "database_url", "answers": db, "ms": 0.8}]}
        for i, (running, v, db) in enumerate(instances, 1)]}


NODES = {"central": True, "answers": True, "nodes": [
    node("amf", "Access and mobility", "Core network", 0, [(True, 0, True), (True, 0, True)]),
    node("udr", "Subscriber data store", "Core network", 3, [(True, 2, True)]),
    node("smf", "Session management", "Core network", 0, [(True, 0, False)]),
    node("chf", "Charging", "Charging and business", 1, [(True, 1, True), (False, 1, True)]),
    node("smsc", "SMS centre", "Voice and messages", 0, [(False, 0, True)]),
    node("gmlc", "Location gateway", "Core network", None)]}
API = {
    "/api/me": ME,
    "/api/nodes": NODES,
    "/api/nodes/udr/databases": {"node": "udr", "editable": True, "databases": [
        {"setting": "database_url", "kind": "PostgreSQL", "host": "postgres-udr", "port": 5432, "name": "udr",
         "user": "udr"}]},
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
    "/api/config/product-catalog": {
        "nf": "product-catalog", "editable": True, "apply": "restart",
        "content": {"port": 7785, "db_pool_size": 16, "advertised_ipv4": "127.0.0.1",
                    "metrics_bind_address": "0.0.0.0:9473", "database_url": "********"},
        "versions": [{"version": 1, "createdBy": "(imported from file)", "createdAt": "x",
                      "appliedAt": "x", "comment": "imported from file"}]},
    "/api/config/amf": {
        "nf": "amf", "editable": True, "apply": "restart", "versions": [],
        "content": {"told_parameters": {"rules": [{}]}}},
}


TEMPLATES = json.loads((Path(__file__).parents[1] / "src/schemas/product-templates.json").read_text())["templates"]


def name_people(page):
    """An operator replaces each "@name" of a template by a balance."""
    for one in page.locator("input").all():
        if one.input_value().startswith("@"):
            one.fill(one.input_value()[1:])


def named(template):
    return json.loads(json.dumps(template).replace('"@', '"'))


def products(page, posted: list, problems: list[str]) -> None:
    """ADR-1043: each ready product goes through the form unchanged, and one is made by hand."""
    page.get_by_role("button", name="Products", exact=True).click()
    page.wait_for_selector("td:has-text('Old plan')")
    page.get_by_role("button", name="Show").click()
    page.wait_for_selector("td:has-text('3 EUR for 1 GB')")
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
    if len(sys.argv) > 4:
        page.get_by_label("Product template").select_option(
            str(next(i for i, t in enumerate(offered) if t["product"]["prices"][0].get("chargedIf"))))
        page.screenshot(path=sys.argv[4], full_page=True)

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
    page.get_by_role("button", name="Take out of sale").click()
    page.wait_for_timeout(100)
    if posted[-1] != ("/api/products/77/sale", {"sellable": False}):
        problems.append(f"out of sale: {posted[-1]}")

    page.get_by_role("button", name="Purses", exact=True).click()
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

    page.get_by_role("button", name="Charging", exact=True).click()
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
    page.get_by_role("button", name="NF configuration").click()
    page.locator("select").first.select_option("amf")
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


def main(dist: Path) -> int:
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
            path = route.request.url.split("oam.test", 1)[1].split("?", 1)[0]
            if path.startswith("/api/"):
                if route.request.method == "POST":
                    posted.append((path, route.request.post_data_json))
                    return route.fulfill(status=202, content_type="application/json", body="{}")
                body = API.get(path)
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
        # ADR-1022: two run, two need attention, one is down, one has never started.
        page.wait_for_selector("text=Database connections answer")
        for state, count in (("Running", 2), ("Needs attention", 2), ("Down", 1), ("Not started", 1)):
            page.wait_for_selector(f"button.tile:has-text('{count} {state}')")
        page.get_by_role("button", name="udr").click()
        page.wait_for_selector("text=These changed settings take effect with a restart: udr_storage_backend.")
        page.wait_for_selector("td:has-text('postgres-udr:5432')")
        page.wait_for_selector("td:has-text('Answers in 0.8 ms')")
        page.get_by_role("button", name="Change", exact=True).click()
        page.wait_for_selector("text=New password (empty: it stays)")
        if len(sys.argv) > 3:
            page.screenshot(path=sys.argv[3], full_page=True)
        page.get_by_role("button", name="Onboarding").click()
        page.wait_for_selector("text=Customer onboarding")
        for label in ("Company limits", "Catalog", "NF configuration", "Onboarding"):
            page.get_by_role("button", name=label).click()
            page.wait_for_timeout(300)
        told(page)
        products(page, posted, problems)
        page.get_by_role("button", name="Catalog").click()
        page.wait_for_selector("text=Propose a new productOffering")
        html = page.content()
        page.get_by_role("button", name="Onboarding").click()
        page.wait_for_selector("text=Submit order")
        html += page.content()
        page.get_by_label("SUPI", exact=True).last.fill("imsi-999700000000001")
        page.get_by_role("button", name="Show").click()  # ADR-1006
        for text in ("Family Circle", "12.50 GB", "0.51 GB", "2.00 GB"):
            page.wait_for_selector(f"td:has-text('{text}')")
        if len(sys.argv) > 2:
            page.locator("table").last.screenshot(path=sys.argv[2])
        browser.close()
    for needle in ("No applicable renderer", "No applicable cell"):
        if needle in html:
            problems.append(needle)
    if 'type="password"' in html:
        problems.append("a password-type input exists (browsers would offer to save SIM keys)")
    if 'class="secret"' not in html:
        problems.append("the SIM key inputs are not rendered with the secret cell")
    if problems:
        print("\n".join(problems), file=sys.stderr)
        return 1
    print("render smoke OK: all screens rendered under the production CSP, no errors")
    return 0


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1])))
