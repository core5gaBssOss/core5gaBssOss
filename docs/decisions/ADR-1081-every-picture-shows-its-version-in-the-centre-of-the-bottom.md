## ADR-1081: Every picture shows its version in the centre of the bottom

**Date:** 2027-01-01. **Status:** Accepted (user, 2027-01-01: "make sure all architecture images has version number in centre bottom", for version 0.6.0, after a preview).

**Context.** The name of each picture file ends with its release (ADR-0966), but a picture that is shared without its name told its version only in small print, and some told none.

**Decision.** From v0.6.0 on, each picture has a strip below the drawing with "Version 0.6.0" in the centre.

- `tools/diagrams/stamp_version.py` makes the picture taller, so that the strip covers nothing. A second run replaces the strip.
- `render_architecture.py` adds it to the two maps. The pictures drawn outside the repository get it from the tool, and their PNG and WebP files are drawn from the SVG with the strip.
- `check_readme_sync.py` fails in CI when an SVG of the current release does not show that release, or when a PNG has another shape than its SVG.
- The content is drawn for the release too, not only the label: the v0.6.0 edition has the ADAES and the edge connections. It is redrawn before the release.

**Rejected.**

- A label inside the drawing: in several pictures the centre of the bottom is taken.
- The strip on the editions of earlier releases: they stay as they were published.

**Limits.** The check does not read the WebP files. The pictures other than the two maps have no generator in the repository.

**Verified.** 2027-01-01: `check_readme_sync.py` passes, and fails for an SVG without the strip and for the PNG of an earlier edition (both tried). The maps of v0.5.0 come out of the changed renderer byte for byte as before.
