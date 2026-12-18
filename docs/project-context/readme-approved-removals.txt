# README.md lines the user approved removing (CLAUDE.md guardrail 10: any removal needs the user's
# explicit approval first, asked before the edit). One line per approved removal:
#   date | "the user's approval, quoted" | the exact README line, leading spaces included
# check_readme_append_only.py subtracts every copy of a listed line that the change removes from
# its line and word counts, but only for entries the same change adds: an entry already on main
# approves nothing further. Never add a line without that approval. Headings: use
# readme-approved-heading-renames.txt instead.
