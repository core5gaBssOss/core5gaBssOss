## ADR-0810: README append-only check accepts removals of lines the user approved, one change at a time

**Date:** 2026-12-18. **Status:** Proposed.

**Context.** CLAUDE.md guardrail 10 (ADR-0511, ADR-0512) makes README.md append/update only; any
removal needs the user's explicit approval first. `scripts/docs/check_readme_append_only.py`
(pre-commit hook and CI `readme-append-only`) fails when the non-blank line count or the word count
goes down. ADR-0548 gave approved heading renames a recorded path, but an approved removal of
content had none: it could only fail the check, or be pushed past it.

The case that needed it (2026-12-18): #243 put the 32K poster under "Release 19 reference points
from N0 through N100" in place of the NF-connections image, so the README showed the poster twice.
The user then directed: "Keep the previous Diagram for \"Release 19 reference points from N0 through
N100\" , its showing duplicates". Restoring it removes the second copy of the poster block. Those
lines are still present verbatim at the first poster, so the check's list of missing lines does not
even show them; only the counts drop. Earlier the same day the user chose "Extend the checker" over
"Bypass this once" for exactly this kind of approved removal.

**Decision:**

- Approved removals are recorded in `docs/project-context/readme-approved-removals.txt`, one per
  line: `date | "quoted approval" | exact README line`. The README line is everything after the
  second ` | `, leading spaces and table pipes included.
- **An entry approves only the change that adds it.** The checker reads the list from HEAD's and
  BASE's revisions (as ADR-0548 reads its list from HEAD's) and uses only entries absent from BASE's
  copy. An entry already on main approves nothing further, so a generic line such as `</p>` is not
  left removable for good. The file keeps every past approval as the audit record.
- For each newly approved line, every copy HEAD has fewer of than BASE is subtracted from both the
  line count and the word count before comparing. The checker prints each approved removal it
  applies, with its approval.
- An entry without a double-quoted approval makes the checker exit with an error.
- Headings are unchanged: a removed heading still needs `readme-approved-heading-renames.txt`
  (ADR-0548), and removing a heading without that still fails.

**Rejected alternatives.**

- **Bypass the hook once and merge a red `readme-append-only`:** leaves no record in the repo of
  what was approved, and trains everyone to merge past the check. The user chose against it.
- **Approve removals by "line missing verbatim":** misses the case that prompted this, a duplicate
  copy whose text still exists elsewhere in the README.
- **Permanent approvals (as heading renames are):** fine for a unique heading, unsafe for lines like
  `</p>` or `  </a>` that recur throughout the README.
- **Bind an approval to the README blob it was given against:** stops working as soon as main's
  README changes before merge; scoping it to the adding change gives the same one-shot property.

**Disclosed:** the check still compares totals, as before: a change that removes an approved line
and also cuts an unlisted line of the same size while adding one elsewhere is not caught by counts
alone. The list of lines no longer present verbatim is still printed for the reviewer.

**Verified** (2026-12-18, a scratch git repository, both call forms):
- no approval entry: removing a duplicate block fails (words 22 -> 18);
- the same removal with new approval entries passes, as `HEAD:README.md` (working tree, CI form)
  and `HEAD:README.md :README.md` (staged, pre-commit form);
- entries already committed in BASE: a further removal of the same lines fails;
- an unquoted approval exits with an error;
- the real README: origin/main against itself passes (601 -> 601), and #243's change
  (64675467~1 -> 64675467) still passes.
