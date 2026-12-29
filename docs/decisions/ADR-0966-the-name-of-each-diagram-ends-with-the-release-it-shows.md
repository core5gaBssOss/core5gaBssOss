## ADR-0966: The name of each diagram ends with the release it shows

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** The diagrams on GitHub had names without a version, but for the hero. A new edition replaced the one before under the same name, so a reader could not tell from a file
which release it shows, nor follow a picture back. The user asked for the version number in the file names ("use the naming convention of the file with version number to track it backwards"),
and for every diagram to show v0.4.0.

**Decision:** Every picture in `docs/diagrams/` and the hero in `docs/assets/` is named `<name>-v<release>.<ext>`. When a release changes it, the edition before moves to `docs/diagrams/releases/v<release>/` with its name.

- `architecture.json` keeps its name, because it is the source and git has its history. Its new field `release` gives the names of the two maps that `render_architecture.py` writes.
- `check_readme_sync.py` fails in CI when a current picture does not carry that release, or an earlier one not the release of its folder.
- An edition is named after the release that was the latest one while GitHub showed the picture. The tag itself can hold an older edition: the eight crystal diagrams of `v0.3.3/` were drawn between 2026-12-07 and 2026-12-19, the tag is of 2026-12-13.
- Kept from before v0.4.0: the hero of v0.2.0 and v0.3.2, and of v0.3.3 all eight crystal diagrams, both reference-point pictures, the poster and the maps. Their contents are unchanged.
- The title, the motto and the two photos in `docs/assets/` are not diagrams of the software and keep their names.

All pictures were checked against main at `1121363e`: the crystal diagrams and the hero are drawn again; N22, N23 and N43 have the services of the code in the three 4K pictures; the poster and the maps, drawn on 2026-12-28, are only renamed.

**Rejected alternatives.**

- *A second copy without a version for old links.* Two files with the same picture drift apart, and the point is that the name tells the edition. Links from outside to the old names end; the README shows the new ones.
- *Only git tags.* The tags hold the files, but nobody can compare two pictures without checking out both, and a picture changed after a tag is in none.
- *A date in the name.* Readers know releases, not drawing dates; the dates are in `docs/diagrams/releases/README.md`.

**Limits.** The crystal diagrams, the hero and the 4K pictures are still drawn outside the repository; only the two maps have their generator here. The hero shows the rate test of 2026-12-29, not yet the run with 30 million charging records.

**Verified.** `check_readme_sync.py` passes, and fails for a picture without the release in its name and for one in the wrong folder; every link in the changed pages leads to a file.
