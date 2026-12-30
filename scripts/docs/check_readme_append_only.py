#!/usr/bin/env python3
"""README.md is append/update only: nothing is ever removed from it (CLAUDE.md guardrail 10, ADR-0512,
user-directed and strict).

usage: check_readme_append_only.py BASE [HEAD]
  BASE, HEAD: git object specs of the two README versions, e.g. origin/main:README.md, or :README.md
  for the staged version. HEAD defaults to the same file in the working tree. The pages of the README
  in docs/readme/ are checked the same way (ADR-0992), e.g. origin/main:docs/readme/products.md.

Fails when, from BASE to HEAD:
  - a section heading (<h2>...</h2> or a Markdown heading) disappears, unless the rename is listed
    with the user's approval in docs/project-context/readme-approved-heading-renames.txt and the
    new heading is present,
  - the number of non-blank lines goes down, or
  - the number of words goes down,
  apart from lines the user approved removing: listed with the user's quoted approval in
  docs/project-context/readme-approved-removals.txt by the same change (an entry already in BASE's
  copy of that file approves nothing more, so a generic line like "</p>" stays protected). Every
  copy of an approved line that HEAD has fewer of than BASE is subtracted from both counts.
Updating a line in place (a status that moves on, a corrected row) passes as long as nothing is cut.
Every BASE line no longer present verbatim is listed, so a reviewer sees each in-place update."""
import collections
import re
import subprocess
import sys

RENAMES = "docs/project-context/readme-approved-heading-renames.txt"
REMOVALS = "docs/project-context/readme-approved-removals.txt"
HEADING = re.compile(r"^\s*(?:<h[1-6][^>]*>(.*?)</h[1-6]>|#{1,6}\s+(.*?))\s*$")


def git_show(spec):
    r = subprocess.run(["git", "show", spec], capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"cannot read {spec}: {r.stderr.strip()}")
    return r.stdout


def headings(text):
    out = []
    for line in text.split("\n"):
        m = HEADING.match(line)
        if m:
            out.append((m.group(1) or m.group(2)).strip())
    return out


def approved_renames(head_spec):
    # The approvals are read from the same revision as HEAD (e.g. ":path" for the staged tree in the
    # pre-commit hook), so an unstaged edit to the list cannot approve a staged heading removal.
    if head_spec is None:
        try:
            text = open(RENAMES).read()
        except FileNotFoundError:
            return {}
    else:
        rev = head_spec.rsplit(":", 1)[0]
        r = subprocess.run(["git", "show", f"{rev}:{RENAMES}"], capture_output=True, text=True)
        if r.returncode != 0:
            return {}
        text = r.stdout
    out = {}
    for n, line in enumerate(text.split("\n"), 1):
        if line.strip() and not line.startswith("#"):
            if " => " not in line or line.split(" => ", 1)[1].count(" | ") < 2:
                sys.exit(f"{RENAMES}:{n}: expected 'old => new | date | approval', got {line!r}")
            old, rest = line.split(" => ", 1)
            new, _date, approval = (x.strip() for x in rest.split(" | ", 2))
            if not approval:
                sys.exit(f"{RENAMES}:{n}: rename of {old!r} carries no quoted user approval")
            out[old.strip()] = new
    return out


def file_at(spec_rev, path):
    # spec_rev: the revision part of a "rev:README.md" spec ("" = the index, as ":README.md" is), or
    # None for the working tree. A missing file reads as empty.
    if spec_rev is None:
        try:
            return open(path).read()
        except FileNotFoundError:
            return ""
    r = subprocess.run(["git", "show", f"{spec_rev}:{path}"], capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else ""


def removal_entries(text):
    # One approved removal per line:  date | "the user's approval, quoted" | the exact README line
    # The README line is everything after the second " | ", leading spaces included, so a table row
    # with its own pipes is fine.
    out = {}
    for n, line in enumerate(text.split("\n"), 1):
        if not line.strip() or line.startswith("#"):
            continue
        parts = line.split(" | ", 2)
        if len(parts) != 3 or not parts[2].strip():
            sys.exit(f"{REMOVALS}:{n}: expected 'date | \"approval\" | exact README line', got {line!r}")
        approval = parts[1].strip()
        if len(approval) < 3 or not (approval.startswith('"') and approval.endswith('"')):
            sys.exit(f"{REMOVALS}:{n}: removal of {parts[2]!r} carries no quoted user approval")
        out[parts[2]] = approval
    return out


def approved_removals(base_spec, head_spec):
    # Only entries this change adds: present in HEAD's copy of the list, absent from BASE's.
    base_rev = base_spec.rsplit(":", 1)[0]
    head_rev = None if head_spec is None else head_spec.rsplit(":", 1)[0]
    head_entries = removal_entries(file_at(head_rev, REMOVALS))
    base_entries = removal_entries(file_at(base_rev, REMOVALS))
    return {l: a for l, a in head_entries.items() if l not in base_entries}


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    name = sys.argv[1].rsplit(":", 1)[1]
    base = git_show(sys.argv[1])
    head = git_show(sys.argv[2]) if len(sys.argv) == 3 else open(name).read()
    errs = []
    head_h = headings(head)
    renames = approved_renames(sys.argv[2] if len(sys.argv) == 3 else None)
    gone = [h for h in headings(base) if h not in head_h and renames.get(h) not in head_h]
    for h in headings(base):
        if h not in head_h and renames.get(h) in head_h:
            print(f"approved rename ({RENAMES}): {h!r} -> {renames[h]!r}")
    if gone:
        errs.append(f"section headings removed: {gone}")
    b_lines = [l for l in base.split("\n") if l.strip()]
    h_lines = [l for l in head.split("\n") if l.strip()]
    b_words, h_words = len(base.split()), len(head.split())
    removals = approved_removals(sys.argv[1], sys.argv[2] if len(sys.argv) == 3 else None)
    b_count, h_count = collections.Counter(b_lines), collections.Counter(h_lines)
    allow_lines = allow_words = 0
    for line, approval in removals.items():
        removed = max(0, b_count[line] - h_count[line])
        if removed:
            print(f"approved removal ({REMOVALS}), {removed} cop{'y' if removed == 1 else 'ies'}: {line[:120]!r} {approval}")
        allow_lines += removed
        allow_words += removed * len(line.split())
    if len(h_lines) < len(b_lines) - allow_lines:
        errs.append(f"non-blank lines went down: {len(b_lines)} -> {len(h_lines)}"
                    + (f" (approved removals allow {allow_lines})" if allow_lines else ""))
    if h_words < b_words - allow_words:
        errs.append(f"words went down: {b_words} -> {h_words}"
                    + (f" (approved removals allow {allow_words})" if allow_words else ""))
    head_set = set(h_lines)
    changed = [l for l in b_lines if l not in head_set]
    if changed:
        print(f"{len(changed)} line(s) of the base {name} are no longer present verbatim (updated in place or removed):")
        for l in changed:
            print("  -", l[:160])
    for e in errs:
        print("FAIL:", e)
    if errs:
        print(f"{name} is append/update only (CLAUDE.md guardrail 10, ADR-0512): never remove anything from it.")
        sys.exit(1)
    print(f"OK: {name} {len(b_lines)} -> {len(h_lines)} non-blank lines, {b_words} -> {h_words} words, no section removed")


if __name__ == "__main__":
    main()
