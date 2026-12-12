## ADR-0760: Reject every AI tool's co-author trailer, not only Claude's

**Date:** 2026-12-12. **Status:** Accepted (maintainer-directed 2026-12-12: "remove codex from
contributors", option "Both": block it from now on, and rewrite main).

**Context.** The guards from ADR-0485 (`.githooks/commit-msg` and CI's `attribution-check`) match
only Claude and Anthropic trailers. Three squash-merges on main carry
`Co-authored-by: Codex <codex@openai.com>`: #156 (`90bbd10d`), #157 (`986639cf`) and #158
(`6abe448e`), all README and diagram docs from 2026-12-06/07. GitHub lists a commit's co-authors as
contributors, so the repository shows "Codex" as one. Nothing stopped these trailers, because the
pattern did not name the tool.

**Decision:**
- `.githooks/commit-msg` and the `attribution-check` range and PR-description scan reject a
  `Co-authored-by:` line (any letter case) that names Claude, Anthropic, Codex, OpenAI, ChatGPT,
  Copilot or Gemini. They also reject a "Generated with" line naming Claude Code, Codex, ChatGPT,
  Copilot or Gemini. A human co-author, and a message that merely mentions one of these words
  (e.g. "docs: fix the codex diagram label"), still pass.
- Main is rewritten to drop only those three trailer lines: the same 17 commits from #156 on, each
  commit's tree, author and date verified identical, and raw messages identical apart from the
  removed line. The maintainer force-pushed it on 2026-12-12 (`a3ccd79c` -> `00c85bad`), turning
  the "Protect main" ruleset off for the push and back on (it has no bypass actor). The full-history
  scan then takes the same list as the range scan.

**Rejected alternatives.**
- *Only rewrite history.* ADR-0485 shows this fails on its own: a cleanup around 2026-09-10 removed
  trailers, and 29 more arrived in the following month.
- *Only block new ones.* The maintainer asked for the name to go from the contributor list, which
  the existing commits keep in place.
- *A `.mailmap` entry.* GitHub's contributor list does not read `.mailmap`, so it would hide
  nothing there.
- *A blanket `Co-authored-by` ban.* That would also block human co-authors.

**Disclosed.**
- The list names seven tools and is not exhaustive; another tool's trailer would pass.
- As in ADR-0485, `attribution-check` detects and does not block: main has no required status
  checks.
- GitHub may cache the contributor list for some time after the rewrite.

**Verified.** After the force-push, `git log origin/main --format=%B | grep -ci "co-authored-by: codex"` printed 0, and `git diff a3ccd79c 00c85bad` listed no file. The hook, run locally on six messages, rejected `Co-authored-by: Codex
<codex@openai.com>`, `co-authored-by: GitHub Copilot <...>`, `Generated with Codex` and
`Co-Authored-By: Claude <noreply@anthropic.com>`, and passed `docs: fix the codex diagram label`
and `Co-authored-by: Jane Doe <jane@example.com>`. The CI job uses the same pattern string; its run
on this PR is in the PR.

**Update 2026-12-12 (maintainer-approved: "force push yes").** The two release tags whose history
still reached the old commits were force-moved to their rewritten twins on main. Each twin has an
identical tree, and each tag keeps its original message, tagger and date:
- `v0.3.1`: `03d19454` → `fbeb99aa`
- `v0.3.2`: `f8f51b3a` → `32d51f1b`

The GitHub Releases stayed attached and published. No tag now reaches a commit with an AI co-author
trailer. GitHub's cached contributor list, and the pull-request refs of #156–#158, can only be
refreshed or removed by GitHub Support.
