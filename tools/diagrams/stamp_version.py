#!/usr/bin/env python3
"""Writes the version in the centre of the bottom of a picture (ADR-1081).

    stamp_version.py <version> <background> <picture.svg>...     e.g. v0.6.0 '#18111a'

The picture grows by a strip below it, so that the strip covers nothing. Stamping again replaces the
strip. A PNG or WebP is drawn from the stamped SVG.
"""
import re
import sys
from pathlib import Path

ID = "picture-version"
SINCE = (0, 6, 0)  # the editions before stay as they were published


def number(release: str) -> tuple[int, ...]:
    return tuple(int(x) for x in release.lstrip("v").split("."))


def wanted(release: str) -> bool:
    return number(release) >= SINCE


def version_of(svg: str) -> str | None:
    """The version that the strip of a picture tells."""
    m = re.search(rf'<g id="{ID}" data-version="([^"]+)"', svg)
    return m[1] if m else None


def stamp(svg: str, release: str, background: str) -> str:
    svg = re.sub(rf'\n?<g id="{ID}" data-version="[^"]+" data-height="([\d.]+)".*?</g>', "", _shrink(svg), flags=re.S)
    head = re.search(r"<svg\b[^>]*>", svg)[0]
    x, y, w, h = (float(v) for v in re.search(r'viewBox="([^"]+)"', head)[1].split())
    shown_w, shown_h = (float(re.search(rf'\b{k}="([\d.]+)', head)[1]) for k in ("width", "height"))
    strip = round(w * 0.036, 2)
    svg = svg.replace(head, _sized(head, (x, y, w, h + strip), shown_h * (h + strip) / h), 1)
    r, g, b = (int(background.lstrip("#")[i : i + 2], 16) for i in (0, 2, 4))
    dark = 0.299 * r + 0.587 * g + 0.114 * b < 128
    ink, line = ("#f4f1ea", "#6b6672") if dark else ("#22272b", "#b3b9b4")
    size, middle, cy = w * 0.0135, x + w / 2, y + h + strip * 0.42
    gap, rule = w * 0.082, w * 0.11
    label = f"Version {release.lstrip('v')}"
    band = (
        f'<g id="{ID}" data-version="{release}" data-height="{strip}">'
        f'<rect x="{x:g}" y="{y + h - 1:.2f}" width="{w:g}" height="{strip + 2:.2f}" fill="{background}"/>'
        f'<path d="M{middle - gap - rule:.2f} {cy:.2f} H{middle - gap:.2f} M{middle + gap:.2f} {cy:.2f} H{middle + gap + rule:.2f}" '
        f'stroke="{line}" stroke-width="{w * 0.0008:.2f}" fill="none"/>'
        f'<text x="{middle:g}" y="{cy + size * 0.36:.2f}" text-anchor="middle" font-family="DejaVu Sans, sans-serif" '
        f'font-size="{size:.2f}" font-weight="700" fill="{ink}">{label}</text></g>'
    )
    end = svg.rindex("</svg>")
    return svg[:end].rstrip("\n") + "\n" + band + "\n" + svg[end:]


def _sized(head: str, box: tuple[float, ...], shown_h: float) -> str:
    head = re.sub(r'viewBox="[^"]+"', 'viewBox="' + " ".join(f"{v:.10g}" for v in box) + '"', head)
    return re.sub(r'(\bheight=")[\d.]+', lambda m: f"{m[1]}{round(shown_h)}", head, count=1)


def _shrink(svg: str) -> str:
    """Takes back the height that an earlier strip added."""
    m = re.search(rf'<g id="{ID}" data-version="[^"]+" data-height="([\d.]+)"', svg)
    if not m:
        return svg
    head = re.search(r"<svg\b[^>]*>", svg)[0]
    x, y, w, h = (float(v) for v in re.search(r'viewBox="([^"]+)"', head)[1].split())
    shown_h = float(re.search(r'\bheight="([\d.]+)', head)[1])
    before = h - float(m[1])
    return svg.replace(head, _sized(head, (x, y, w, before), shown_h * before / h), 1)


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    for name in sys.argv[3:]:
        path = Path(name)
        path.write_text(stamp(path.read_text(), sys.argv[1], sys.argv[2]))
        print(f"{name}: {version_of(path.read_text())}")
