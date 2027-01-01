#!/usr/bin/env python3
"""Keep the README architecture diagram honest. Runs in CI's lint job and locally.

Four checks, each a way the diagram could drift from the code (ADR-0356, ADR-0361):

1. The committed SVGs are byte-identical to what render_architecture.py produces from
   docs/diagrams/architecture.json -- so a JSON edit without a re-render, or a hand edit of the
   SVG, fails the build. This is what makes a rendered image acceptable where ADR-0356 had
   rejected one: the render step is a check, not something to remember.
2. README.md shows the overview; docs/readme/architecture.md links the companion diagrams and embeds both checked maps.
3. Every tile drawn solid ("built") names a `source` -- a directory or file in this repository,
   or a service in deploy/docker/docker-compose.yml -- and that source exists. A solid tile for
   something that is not in the tree is the overclaim CLAUDE.md forbids; this makes it a build
   failure rather than a review finding.
4. The name of every picture ends with the release it shows; earlier editions are in
   docs/diagrams/releases/<release>/ (ADR-0966).
"""
import json
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parents[2]
failures: list[str] = []

# 1. rendered output is current
data = json.loads((root / "docs/diagrams/architecture.json").read_text())
sys.path.insert(0, str(root / "tools/diagrams"))
import render_architecture  # noqa: E402
import stamp_version  # noqa: E402

release = data["release"]  # each picture's name ends with the release it shows (ADR-0966)
maps = render_architecture.outputs(data)
for theme, name in maps:
    committed = root / "docs/diagrams" / name
    if not committed.exists():
        failures.append(f"{name} is missing -- run tools/diagrams/render_architecture.py")
    elif committed.read_text() != render_architecture.render(data, theme):
        failures.append(f"{name} is stale against architecture.json -- run tools/diagrams/render_architecture.py")

# 2. README embeds the overview first and keeps both inventory variants available.
# The README shows the overview; docs/readme/architecture.md has every diagram.
readme = (root / "README.md").read_text()
overview = readme.partition('<h2 align="center">Architecture</h2>')[2]
architecture = (root / "docs/readme/architecture.md").read_text().replace('"../diagrams/', '"docs/diagrams/').replace("(../diagrams/", "(docs/diagrams/")
first_image = re.search(r'<img\s+src="([^"]+)"', overview)
# The overview may be shown as its web-sized preview (docs/diagrams/web/, page-load size); the
# full-resolution PNG must then still be linked (checked with the other crystal assets below).
if not first_image or first_image[1] not in (
    f"docs/diagrams/crystal/readme-architecture-{release}.png",
    f"docs/diagrams/web/readme-architecture-{release}.webp",
):
    failures.append("README Architecture must lead with the overview image")
for name in (f"docs/diagrams/{name}" for _, name in maps):
    if name not in architecture:
        failures.append(f"docs/readme/architecture.md does not embed the checked map {name}")
for name in (
    "readme-architecture", "5gc-interface-map", "nwdaf-ai-flow", "deployment-topology",
    "charging-bss-oss-flow", "coverage-atlas", "sbi-trust-flow", "5g-aka-registration",
):
    for ext in ("svg", "png"):
        asset = f"docs/diagrams/crystal/{name}-{release}.{ext}"
        if asset not in architecture or not (root / asset).is_file():
            failures.append(f"docs/readme/architecture.md is missing {asset}")
# Every picture in these folders says which release it shows, in its name.
for folder in ("docs/diagrams", "docs/diagrams/crystal", "docs/diagrams/web"):
    for picture in sorted((root / folder).iterdir()):
        if picture.suffix in (".svg", ".png", ".webp") and not picture.stem.endswith(f"-{release}"):
            failures.append(f"{folder}/{picture.name}: the name must end with -{release}; "
                            "an earlier edition belongs in docs/diagrams/releases/")
# Every picture shows that version in the centre of the bottom (ADR-1081). The strip makes a picture taller,
# so a PNG drawn before the strip was added has another shape than its SVG.
if stamp_version.wanted(release):
    for folder in ("docs/diagrams", "docs/diagrams/crystal", "docs/assets"):
        for picture in sorted((root / folder).glob(f"*-{release}.svg")):
            svg = picture.read_text()
            if stamp_version.version_of(svg) != release:
                failures.append(f"{folder}/{picture.name} does not show its version -- run tools/diagrams/stamp_version.py")
                continue
            width, height = (float(re.search(rf'\b{k}="([\d.]+)', svg)[1]) for k in ("width", "height"))
            png = picture.with_suffix(".png")
            if png.exists():
                size = [int.from_bytes(png.read_bytes()[i : i + 4], "big") for i in (16, 20)]
                if abs(size[1] / size[0] - height / width) > 0.002:
                    failures.append(f"{folder}/{png.name} is not drawn from {picture.name}")
for picture in sorted((root / "docs/diagrams/releases").glob("v*/*")):
    if not picture.stem.endswith(f"-{picture.parent.name}"):
        failures.append(f"{picture.relative_to(root)}: the name must end with its folder's release")
if "```mermaid\nflowchart TB" in readme:
    failures.append("README.md still carries the old Mermaid architecture block (ADR-0361 replaced it)")

# 3. every built tile points at something that exists
compose = (root / "deploy/docker/docker-compose.yml").read_text()
services = set(re.findall(r"^  ([a-z][a-z0-9-]*):\s*(?:&[a-z0-9-]+)?\s*$", compose, re.M))
for n in data["nodes"]:
    if n.get("planned"):
        continue
    src = n.get("source")
    if not src:
        failures.append(f"tile {n['id']} is drawn solid but names no source")
        continue
    if src.startswith("compose:"):
        if src[8:] not in services:
            failures.append(f"tile {n['id']}: compose service '{src[8:]}' not in docker-compose.yml")
    elif not (root / src).exists():
        failures.append(f"tile {n['id']}: source '{src}' does not exist")

if failures:
    print("\n".join("architecture diagram: " + f for f in failures))
    sys.exit(1)
built = sum(1 for n in data["nodes"] if not n.get("planned"))
planned = len(data["nodes"]) - built
print(f"architecture diagram: checked SVGs current, README diagram suite present, {built} built tiles resolve to sources, {planned} planned")
