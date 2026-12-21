#!/usr/bin/env python3
"""Counts shown by the README maturity badges (ADR-0820).

usage: gen_readme_badges.py [--check]
  no option: write the counts into README.md, between the maturity-badges markers
  --check:   fail when a badge claims more than the repository holds

Test cases and ADRs are rounded down ("1,700+"), so ordinary work does not make them stale. --check
fails only on an overstated count; an understated one is printed, because it is true but old. The
API count is the one docs/R19_COMPLETENESS.md reports ("used" is a lower bound, not conformance).
The reference points are those of docs/reference-points.json in state "built" and "one side"; the
network functions are the directories of nfs/ but the hello-nf sample."""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
README = ROOT / "README.md"
BLOCK = re.compile(r"<!-- maturity-badges:begin.*?<!-- maturity-badges:end -->", re.S)
TEST = re.compile(r"^\s*(?:TEST|TEST_F|TEST_P|TYPED_TEST)\(", re.M)


def counts():
    tests = sum(len(TEST.findall(p.read_text(errors="replace")))
                for p in (ROOT / "tests").rglob("*.cpp"))
    adrs = len({p.name[:8] for p in (ROOT / "docs/decisions").rglob("ADR-[0-9]*.md")})
    register = (ROOT / "docs/R19_COMPLETENESS.md").read_text()
    total, unused = map(int, re.search(
        r"has \*\*(\d+)\*\* files\. \*\*(\d+)\*\* of", register).groups())
    states = [p["state"] for p in json.loads((ROOT / "docs/reference-points.json").read_text())["points"]]
    nfs = sum(1 for p in (ROOT / "nfs").iterdir() if p.is_dir() and p.name != "hello-nf")
    return {"tests": tests // 100 * 100, "ADRs": adrs // 10 * 10, "APIs": total - unused,
            "points built": states.count("built"), "points one side": states.count("one side"),
            "NFs": nfs}, total


# name -> the count inside its badge, in the alt text and in the shields.io URL
PATTERNS = {
    "tests": (r"Test cases: ([\d,]+)\+", r"test%20cases-([\d%C,]+?)%2B-", "Test cases: {:,}+",
              lambda n: f"test%20cases-{n:,}%2B-".replace(",", "%2C")),
    "ADRs": (r"Decisions: ([\d,]+) ADRs or more", r"decisions-([\d%C,]+?)%2B%20ADRs-",
             "Decisions: {:,} ADRs or more",
             lambda n: f"decisions-{n:,}%2B%20ADRs-".replace(",", "%2C")),
    "APIs": (r"REL-19 API files in use: (\d+) of", r"API%20files%20in%20use-(\d+)%20of%20",
             "REL-19 API files in use: {} of", lambda n: f"API%20files%20in%20use-{n}%20of%20"),
    "points built": (r"Reference points N0-N100: (\d+) built", r"N0--N100-(\d+)%20built",
                     "Reference points N0-N100: {} built", lambda n: f"N0--N100-{n}%20built"),
    "points one side": (r"built, (\d+) one side", r"built%20%7C%20(\d+)%20one%20side",
                        "built, {} one side", lambda n: f"built%20%7C%20{n}%20one%20side"),
    "NFs": (r"Network functions: (\d+)", r"network%20functions-(\d+)-", "Network functions: {}",
            lambda n: f"network%20functions-{n}-"),
}


def main():
    actual, total = counts()
    text = README.read_text()
    found = BLOCK.search(text)
    if not found:
        sys.exit("README.md has no maturity-badges block")
    block, bad = found.group(0), False
    for name, (alt, url, alt_new, url_new) in PATTERNS.items():
        shown = [int(m.replace("%2C", "").replace(",", ""))
                 for p in (alt, url) for m in re.findall(p, block)]
        if len(shown) != 2:
            sys.exit(f"README.md: expected the {name} count once in the alt text and once in the URL")
        if "--check" in sys.argv:
            if max(shown) > actual[name] or shown[0] != shown[1]:
                print(f"README badge '{name}' says {shown}, the repository holds {actual[name]}")
                bad = True
            elif shown[0] < actual[name]:
                print(f"note: README badge '{name}' says {shown[0]}, {actual[name]} now")
        block = re.sub(url, lambda m: url_new(actual[name]), re.sub(
            alt, lambda m: alt_new.format(actual[name]), block))
    if "--check" in sys.argv:
        if bad:
            sys.exit("run scripts/docs/gen_readme_badges.py")
        print("README maturity badges claim no more than the repository holds")
        return
    README.write_text(text[:found.start()] + block + text[found.end():])
    print(f"wrote README.md maturity badges: {actual}, {total} REL-19 files")


if __name__ == "__main__":
    main()
