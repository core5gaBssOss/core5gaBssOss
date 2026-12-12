# core5gaBssOss logo kit

The project's logo kit, supplied by the maintainer on 2026-12-06 and added to the repository on
2026-12-11. The kit's own notes are in [README.txt](README.txt).

| File | Use |
|---|---|
| `A-horizontal-lockup.svg` / `.png` (1280 × 400) | Not the logo (maintainer, 2026-12-12) and not used in the README; the SVG was the basis of `../social-preview.png` |
| `A-navy.svg` / `.png` | Primary mark on the navy background |
| `A-white-background.svg` / `.png` | Primary mark for light surfaces |
| `A-monochrome-white.svg` / `.png` | Transparent background, for dark surfaces only |
| `B-navy`, `C-navy`, `D-navy` | Alternative marks, not in use |
| `mark-comparison.svg` | The four marks side by side |

The lockup's text is vector outlines (Archivo Bold condensed, IBM Plex Mono), so nothing has to be
installed to render it. The SVGs carry no scripts and no external references.

## The "→ 6G" in the tagline

The lockup's tagline reads "5G-ADVANCED → 6G · CORE · BSS · OSS". The maintainer decided on
2026-12-11 to keep it. It states a direction, not an implementation. The project implements 3GPP
Release 19 (5G-Advanced). 6G has no stage-3 specification yet and nothing here implements it; see
`docs/project-context/project-name-rationale.md`, which keeps 6G out of the project's title for
that reason. The README already states the intent to carry this architecture forward when
Release 20 defines 6G.

## The README's top

On 2026-12-11 the maintainer chose the lockup PNG as the README's title image. The older hero
diagram (`../hero-diagram.svg`) is no longer shown under it. The README keeps it as a text link with
its description, because the README is append/update only (CLAUDE.md guardrail 10).

On 2026-12-12 the maintainer said the lockup is not the logo and asked for the README's earlier top
back for the time being: `../title.svg` (`../title-dark.svg` in dark mode) as the title and the hero
diagram shown as an image again. The maintainer is drafting the final logo and README top. The
hero image is now the maintainer's `../hero-diagram-v0.3.2.png` (3200 × 2500); the earlier
`../hero-diagram.svg` stays in the repository.

## `../social-preview.png`

`../social-preview.png` (1280 × 640) is the lockup centred on its own background colour
(`#0B1626`), rendered with headless Chrome. GitHub does not read it from the repository: a
maintainer uploads it under Settings → General → Social preview.
