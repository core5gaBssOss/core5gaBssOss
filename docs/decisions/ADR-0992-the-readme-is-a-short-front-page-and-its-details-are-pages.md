## ADR-0992: the README is a short front page and its details are pages in docs/readme

**Date:** 2026-12-30. **Status:** Accepted (user-approved).

**Context.** The README had grown to 896 non-blank lines and 19,271 words. A visitor had to scroll through all of them to learn what the project does. The user asked for an index with the eye-catching facts, and the rest behind links.

**Decision:** The README keeps the hero picture, the key numbers, what stands out, the architecture picture, how to run it, where it stands and an index. All else moved to 14 pages in `docs/readme/`.

- The text moved word for word. Links are adjusted, and `open PR` became `merged since` for decisions that are on `main`. Six outdated statements were corrected.
- The pages are protected like the README: the pre-commit hook and the `readme-append-only` job compare each of them with `check_readme_append_only.py`.
- The generators and checks that write into the README follow the text they own: `gen_readme_areas.py` (`r19-areas.md`), `gen_reference_points.py` (`new-in-v0.4.0.md`), `check_readme_sync.py` (`architecture.md`), `test_product_round.py` (`products.md`). The badges stay on the front page.
- New details go to the page of their subject. The front page changes when one of its facts changes.
- The moved lines and headings are listed in `readme-approved-removals.txt` and `readme-approved-heading-renames.txt` with the user's approval, as ADR-0810 asks. The headings are recorded as renamed to "Find your way", the index that leads to them.

**Rejected alternatives.**

- *Collapsed sections in the README.* The page stays as long to load and to search, and links into closed sections do not open them everywhere.
- *A GitHub wiki.* It is another repository, without pull requests, checks or a version for each release.

**Limits.** Links from outside to a section of the old README open the front page, not the section.

**Verified.** 2026-12-30: all words of the old README are in the new pages, apart from 69 of the corrected statements; no broken link between the pages; the four generators and checks, `test_product_round.py` and markdownlint pass.
