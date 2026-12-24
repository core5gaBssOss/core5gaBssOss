#!/usr/bin/env python3
"""Makes free5GC's settings for the comparison: free5gc-prepare.py <free5gc-compose at v4.3.0> <new folder> <http|https>.

Changed against the published settings: 128-NEA2 in the place of NEA0, as ours. With `https` the programs talk
over TLS and OAuth2 is off, because v4.3.0 cannot have both (docs/BENCHMARK_METHOD.md).
"""
import glob
import re
import shutil
import sys

src, lab, mode = sys.argv[1:4]
shutil.copytree(src + "/config", lab + "/config")
shutil.copytree(src + "/cert", lab + "/cert")
for name in glob.glob(lab + "/config/*cfg.yaml"):
    text = open(name).read()
    if "amfcfg" in name:
        text = text.replace("- NEA0\n      # - NEA2", "- NEA2")
    if mode == "https" and not any(other in name for other in ("upfcfg", "gnbcfg", "n3", "tng")):
        head, sep, tail = text.partition("\n  metrics:")
        if "webui" in name:
            head = head.replace("nrfUri: http://", "nrfUri: https://")
        else:
            head = re.sub(r"scheme: http\b(?!s)", "scheme: https", head)
            head = head.replace("http://", "https://").replace("oauth: true", "oauth: false")
        text = head + sep + tail
    open(name, "w").write(text)
