#!/usr/bin/env python3
"""Writes the names of the PFCP messages and information elements as a C++ table (ADR-1048).

    gen_names.py <TS 29.244 as text> libs/pfcp-core/src/pfcp_names.cpp [--check]

Everything comes from TS 29.244 V19.6.0: Table 7.3-1 (messages), Table 8.1.2-1 (information elements)
and the tables of 7.4 and 7.5 (what is in which). The text of the specification is not in this repository, so CI cannot repeat this.
An element whose reference is a table is grouped; how the others are read is in pfcp_json.cpp.
"""

import re
import sys


def name(text: str) -> str:
    return re.sub(r"[^A-Za-z0-9]+", "-", text).strip("-")


def rows(lines, title):
    """The numbered rows after the last line with this title, until they stop for 40 lines."""
    start = max(i for i, line in enumerate(lines) if line.startswith(title))
    quiet = 0
    for line in lines[start + 1:]:
        cells = [c.strip() for c in line.split("\t")]
        if re.fullmatch(r"\d+", cells[0]) and len(cells) > 1:
            quiet = 0
            yield int(cells[0]), cells[1:]
        else:
            quiet += 1
            if quiet > 40:
                return


# Names in the tables of clause 7 that are not those of Table 8.1.2-1.
ALSO = {"DNN": "APN-DNN", "MAC-Addressed-Detected": "MAC-Addresses-Detected",
        "Redundant-Transmission-Detection-Parameters": "Redundant-Transmission-Parameters"}
# "Same IEs and requirements as defined in" the other one (Tables 7.5.2.8-3 and 7.5.4.16-3); 7.5.4.9 has a figure.
SAME = {"Non-3GPP-Access-Forwarding-Action-Information": "3GPP-Access-Forwarding-Action-Information",
        "Update-Non-3GPP-Access-Forwarding-Action-Information": "Update-3GPP-Access-Forwarding-Action-Information",
        "Remove-QER": {"QER-ID"}}


def contents(lines, elements):
    """The elements of each message and group, from the tables of clauses 7.4 and 7.5."""
    known = {re.sub("[^a-z0-9]", "", n.lower()): n for n, _ in elements.values()}
    out = {}
    for at, title in enumerate(lines):
        if at < 3000 or not re.match(r"Table 7\.[45]\.[\dA-Za-z.]+-\d+", title):
            continue
        message = re.search(r"Information Elements? in (?:a |the )?(?:PFCP )?(.+?)(?: message)?\s*$", title, re.I)
        group = name(message[1]) if message else None
        for line in lines[at + 1:]:
            if line.startswith(("Table 7.", "7.", "8.")):
                break
            number = re.search(r"=\s*(\d+)\s*\(decimal\)", line)
            if number and group is None:
                group = elements[int(number[1])][0]
                continue
            cells = [c.strip() for c in line.rstrip("\t ").split("\t")]
            if len(cells) < 4 or cells[-1] in ("X", "-", "N4mb") or not all(c in ("X", "-") for c in cells[-4:-1]):
                continue  # a row ends with the interfaces it is for and the type of the element
            called = name(cells[-1])
            called = ALSO.get(called, called)
            one = known.get(re.sub("[^a-z0-9]", "", called.lower()))
            if one is None:  # one name with several types: that of the message in the title
                several = [n for n in known.values() if n.lower().startswith(called.lower() + "-")]
                fit = [n for n in several if re.sub(".*(PFCP|within|in)-", "", n).removeprefix(called + "-") in name(title)]
                one = several[0] if len(several) == 1 else fit[0] if len(fit) == 1 else None
            if one is None:
                raise SystemExit(f"{title}: there is no element {cells[-1]}")
            out.setdefault(group, set()).add(one)
    for group, other in SAME.items():
        out[group] = out[other] if isinstance(other, str) else other
    return out


def main() -> int:
    lines = open(sys.argv[1], encoding="utf-8").read().replace("\u00a0", " ").split("\n")
    messages = {}
    for number, cells in rows(lines, "Table 7.3-1: Message Types"):
        if cells[0].startswith("PFCP ") and number not in messages:
            messages[number] = name(cells[0].removeprefix("PFCP ").replace("Modifcation", "Modification"))
    elements = {}
    for number, cells in rows(lines, "Table 8.1.2-1: Information Element Types"):
        if number in elements or cells[0] in ("Reserved", "Spare") or len(cells) < 2 or not cells[1]:
            continue
        # The type and the reference of 8.2.186 are a table of values, not of elements.
        grouped = "Table 7." in cells[1] or "7.4.5.1.7" in cells[1]
        elements[number] = (name(cells[0]), grouped)
    names = [n for n, _ in elements.values()]
    twice = {n for n in names if names.count(n) > 1}
    if twice or len(messages) < 25 or len(elements) < 300:
        raise SystemExit(f"not as expected: {len(messages)} messages, {len(elements)} elements, twice: {twice}")
    inside = contents(lines, elements)
    empty = ({n for n, g in elements.values() if g} | set(messages.values())) - set(inside)
    if empty != {"Version-Not-Supported-Response"} or set(inside) - set(names) - set(messages.values()):
        raise SystemExit(f"without content: {empty}")
    out = [
        "// Generated by tools/pfcp/gen_names.py from TS 29.244 V19.6.0, Tables 7.3-1 and 8.1.2-1 and those of 7.4 and 7.5.",
        "// Do not edit.",
        "",
        "// clang-format off",
        '#include "pfcp_names.hpp"',
        "",
        "namespace pfcp_core::names {",
        "",
        "const std::map<std::uint8_t, std::string_view> kMessages{",
        *[f'    {{{k}, "{v}"}},' for k, v in sorted(messages.items())],
        "};",
        "",
        "const std::map<std::uint16_t, Element> kElements{",
        *[f'    {{{k}, {{"{v}", {str(g).lower()}}}}},' for k, (v, g) in sorted(elements.items())],
        "};",
        "",
        "const std::map<std::string_view, std::vector<std::string_view>> kContents{",
        *[f'    {{"{k}", {{{", ".join(chr(34) + v + chr(34) for v in sorted(vs))}}}}},' for k, vs in sorted(inside.items())],
        "};",
        "",
        "} // namespace pfcp_core::names",
        "",
    ]
    text = "\n".join(out)
    if "--check" in sys.argv:
        if open(sys.argv[2], encoding="utf-8").read() != text:
            print(f"{sys.argv[2]} is stale")
            return 1
        return 0
    open(sys.argv[2], "w", encoding="utf-8").write(text)
    print(f"{len(messages)} messages, {len(elements)} elements, {sum(g for _, g in elements.values())} grouped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
