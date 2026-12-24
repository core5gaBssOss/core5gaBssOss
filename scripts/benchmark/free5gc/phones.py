#!/usr/bin/env python3
"""The gNB's and the phones' settings for one run, from the project's own, with only the network's identity changed."""
import re
import sys

src, out, ran, amf, sessions, mcc, mnc, sd, supi, key, op_type, op, amf_field = sys.argv[1:]
sd = f"0x{sd}"


def common(text):
    text = re.sub(r"^mcc: '\d+'", f"mcc: '{mcc}'", text, flags=re.M)
    text = re.sub(r"^mnc: '\d+'", f"mnc: '{mnc}'", text, flags=re.M)
    return re.sub(r"^(\s+(?:- )?sd:).*", rf"\1 {sd}", text, flags=re.M)


gnb = common(open(src + "/gnb.yaml").read())
gnb = re.sub(r"^(linkIp|ngapIp|gtpIp): *[0-9.]+", rf"\1: {ran}", gnb, flags=re.M)
gnb = re.sub(r"address: 127\.0\.0\.5", f"address: {amf}", gnb)
open(out + "/gnb.yaml", "w").write(gnb)

ue = common(open(src + "/ue.yaml").read()).replace("  - 127.0.0.1", f"  - {ran}")
for name, value in (("supi", supi), ("key", key), ("op", op), ("opType", op_type), ("amf", amf_field)):
    ue = re.sub(rf"^{name}: '[^']*'", f"{name}: '{value}'", ue, flags=re.M)
wanted = "sessions: []\n\n"
if sessions != "0":
    wanted = f"sessions:\n  - type: 'IPv4'\n    apn: 'internet'\n    slice:\n      sst: 1\n      sd: {sd}\n\n"
ue = re.sub(r"^sessions:.*?(?=^configured-nssai)", wanted, ue, flags=re.M | re.S)
if not re.search(r"^imei:", ue, flags=re.M):
    ue = ue.replace("\nkey:", "\nimei: '356938035643803'\nimeiSv: '4370816125816151'\nkey:", 1)
open(out + "/ue.yaml", "w").write(ue)
