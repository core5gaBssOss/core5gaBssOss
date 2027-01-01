# Releasing

Releases are cut by the maintainer (ADR-0467, ADR-0509).

## Versioning

- [Semantic Versioning](https://semver.org/spec/v2.0.0.html). While the version is 0.x, a minor
  release may break configuration or APIs; a patch release never does.
- The 3GPP release is not part of the version number. The release a version targets is stated in
  its `CHANGELOG.md` entry.
- The console shows the version in `deploy/db/product.json` (ADR-1075). While a version is made it has that number and
  `"state": "in development"`; at the release `"state": "released"`.
- The version lives in three places, which must agree: the `project(... VERSION ...)` line in
  `CMakeLists.txt`, `"version"` in `vcpkg.json`, and the tag `vX.Y.Z`. Changing `vcpkg.json`
  invalidates the CI vcpkg cache (its key hashes that file), so the first CI run after a version
  bump rebuilds the C++ dependencies.

## Cutting a release

1. On a branch, bump the version in `CMakeLists.txt` and `vcpkg.json`, and set `deploy/db/product.json` to it with
   `"state": "released"`. After the tag, the next version goes there as `"in development"`. In `CHANGELOG.md`, move the
   *Unreleased* entries under a new `## [X.Y.Z] - YYYY-MM-DD` heading and update the compare links
   at the bottom. Open a PR, wait for CI, and merge it.
   Before it, with the images of the release (ADR-1033): `scripts/lab/upgrade-test.sh` from the last release. It starts the
   whole Compose lab, upgrades it, goes back and upgrades again. After the tag, add the release's new migrations to
   `deploy/db/released-migrations.sha256`: `sha256sum <file> >> deploy/db/released-migrations.sha256`. From then on they never change.
2. Tag the merge commit on `main` and push the tag:

   ```sh
   git fetch origin
   git tag -a vX.Y.Z -m "vX.Y.Z" origin/main
   git push origin vX.Y.Z
   ```

3. Publish the release, with that version's `CHANGELOG.md` section as its notes. The section ends
   at the next `## [` heading or at the link references; a wrapped line that starts with a link
   does not end it. Release pages do not resolve relative links, so they are pointed at the tag:

   ```sh
   awk '/^## \[X.Y.Z\]/{f=1;next} /^## \[/{f=0} /^\[[^]]+\]: /{f=0} f' CHANGELOG.md |
     sed -E 's#\]\((\.?[A-Za-z][^):]*)\)#](https://github.com/core5gaBssOss/core5gaBssOss/blob/vX.Y.Z/\1)#g' \
     > /tmp/notes.md
   gh release create vX.Y.Z --title "vX.Y.Z" --notes-file /tmp/notes.md --verify-tag
   ```

v0.1.0, the first release, was published this way on 2026-10-31 (version 0.1.0 was already set in
`CMakeLists.txt` and `vcpkg.json`, so it needed only the date in `CHANGELOG.md`, then steps 2 and 3).

## The test before each release (user-directed, mandatory, 2026-12-29)

1. **Before the tag:** 100,000 customers, 50,000 consumer and 50,000 enterprise, 2,000,000 CDRs, and **every product of the README**, those new in the release included:
   at least 100 product cases, each for 100 consumers and 100 enterprise customers
   (`scripts/e2e-voice/RUN.md`, [ADR-0968](decisions/ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md)). If a check fails, the release is not published.
2. **After it, if there is time before the next release:** 8,000,000 CDRs more, 10,000,000 in all.

**[`RELEASE_TEST_PLAN.md`](RELEASE_TEST_PLAN.md) has the rule and the cases of each release; it grows with every release.**

**From v0.5.0** the cases are spread over all 100,000 customers, about 373 consumers and 373 enterprise customers for each of 134 cases, and the CDRs equally over the cases,
whatever their total ([ADR-0969](decisions/ADR-0969-from-v0-5-0-the-test-cases-and-the-cdrs-are-spread-equally.md)).

A release that adds something that can be charged adds its product to the README and its case to `scripts/e2e-voice/product_round.py`. This replaces "may be tagged
before its run ends" below for step 1. The run of v0.4.0 began before this rule, with 80,000 and 20,000 customers.

## Qualification run (added 2026-12-19)

Every release from v0.3.0 is also qualified by one end-to-end run on a single machine, through the
real core and charging path with UERANSIM traffic (ADR-0744; at least two network slices from the
release after ADR-0751). The README section "End-to-end scale test — every release" carries each
run's figures and disclosures. A run takes days, so a release may be tagged and published before
its run ends: v0.3.3 was published on 2026-12-18 with a "qualification in progress" note, and its
results are appended to the release notes and the README when the run completes. A run keeps the
tagged build unchanged; fixes found during it ship in the next release.

A run also tests IMS calls, 4G, 3G and 2G voice and SMS as soon as a release contains them
([ADR-0836](decisions/ADR-0836-release-qualification-runs-include-ims-4g-3g-and-2g-calls.md), which lists what each needs and what
the run must show). What a release does not contain is listed in the results as not tested.
