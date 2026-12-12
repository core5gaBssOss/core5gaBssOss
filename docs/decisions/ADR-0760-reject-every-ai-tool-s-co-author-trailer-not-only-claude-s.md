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
- The full-history scan stays Claude-only until main is rewritten; otherwise it would fail every
  run on the three existing trailers. Main's rewrite drops only those three trailer lines, with
  every commit's tree verified identical. The maintainer force-pushes it, because the "Protect main"
  ruleset forbids force-push and has no bypass actor. The follow-up then extends the full-history
  scan to the same list.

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

**Verified.** The hook, run locally on six messages, rejected `Co-authored-by: Codex
<codex@openai.com>`, `co-authored-by: GitHub Copilot <...>`, `Generated with Codex` and
`Co-Authored-By: Claude <noreply@anthropic.com>`, and passed `docs: fix the codex diagram label`
and `Co-authored-by: Jane Doe <jane@example.com>`. The CI job uses the same pattern string; its run
on this PR is in the PR.
