#!/usr/bin/env python3
"""Each 3GPP service that a function has routes for is in the profile that it registers at the NRF,
with the version of its YAML. Without this nobody finds the service (ADR-1114: the AMF found no LMF)."""
import glob, os, re, sys

os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
versions = {}
for path in glob.glob("specs/5G_APIs-REL-19/*.yaml"):
    text = open(path, encoding="utf-8").read()
    server = re.search(r"url: ['\"]?\{apiRoot\}/([\w-]+)/(v\d+)", text)
    version = re.search(r"^  version: ['\"]?([^'\"\s]+)", text, re.M)
    if server and version:
        versions[server[1]] = (server[2], version[1])

# The names that the NRF knows (ServiceName of TS29510_Nnrf_NFManagement.yaml); northbound APIs are not
# among them.
names = open("specs/5G_APIs-REL-19/TS29510_Nnrf_NFManagement.yaml", encoding="utf-8").read()
names = set(re.findall(r"^ +- ([\w-]+)$", names[names.index("\n    ServiceName:"):], re.M))

faults = []
for folder in sorted(glob.glob("nfs/*/src")):
    name = folder.split("/")[1]
    text = "".join(re.sub(r"^\s*//.*$", "", open(p, encoding="utf-8").read(), flags=re.M)
                   for p in glob.glob(folder + "/*.[ch]pp"))
    if name == "nrf" or "add_route" not in text:
        continue
    constants = dict(re.findall(r'(\w+)\s*=\s*"/([\w-]+)/v\d+[^"]*"', text))
    served = set()
    for route in re.findall(r"add_route\((.{0,300}?)\[", text, re.S):
        served |= set(re.findall(r'"/(n[\w-]+)/v\d', route))
        served |= {api for constant, api in constants.items() if re.search(rf"\b{constant}\b", route)}
    for api in sorted(served & versions.keys() & names):
        if f'"{api}"' not in text:
            faults.append(f"{name}: {api} is not registered")
        for got in re.findall(rf'(?:entry|service|array)[({{]"{api}",\s*"(v\d+)",\s*"([^"]+)"', text):
            if got != versions[api]:
                faults.append(f"{name}: {api} is registered as {' '.join(got)}, its YAML is {' '.join(versions[api])}")
if faults:
    sys.exit("services that others cannot find at the NRF:\n  " + "\n  ".join(faults))
