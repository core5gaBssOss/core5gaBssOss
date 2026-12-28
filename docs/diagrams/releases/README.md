# Earlier editions of the poster and the architecture map

When the Road to 6G poster or the architecture map changes for a release, the edition before it moves here, so that two releases can be compared side by side. The current poster is
[`../the-road-to-6g-32k.png`](../the-road-to-6g-32k.png).

| Edition | Drawn | Files |
|---|---|---|
| v0.4.0 (current) | 2026-12-28 | [PNG](../the-road-to-6g-32k.png) · [SVG](../the-road-to-6g-32k.svg) · [preview](../the-road-to-6g-preview.png) |
| v0.3.3 | 2026-12-19 | [PNG](v0.3.3/the-road-to-6g-32k.png) · [SVG](v0.3.3/the-road-to-6g-32k.svg) · [preview](v0.3.3/the-road-to-6g-preview.png) |

The v0.3.3 edition was drawn six days after that release was tagged, and was the one on GitHub until v0.4.0. The tag itself does not contain it.

## From v0.3.3 to v0.4.0

| | v0.3.3 | v0.4.0 |
|---|---|---|
| Nodes and peers | 169 | 170 |
| Mapped connections | 217 | 220 |
| Solid amber lines (project calls) | 45 | 123 |
| Amber tabs (pipeline NFs) | 44 | 36 |

- New: the Wi-Fi gateways (N3IWF and TNGF) with NWu / NWt, N2 and N3.
- No longer in the pipeline: CAPIF, HSS, UCMF, IMS AS, GBA BSF, NSSAAF, 5G DDNMF and EASDF.
- Drawn as built functions in place of outside peers: P-CSCF, I-CSCF, S-CSCF, SMS-GMSC, CBCF, NSWOF, DCSF, MMS node, EES, NSMF and NSSMF.
- The reference points that [`REFERENCE_POINTS.md`](../../REFERENCE_POINTS.md) lists as built on both sides are solid amber. Six lines with such a number stay dashed, because
  the poster draws something there that is not built: N1 and N15 for V2X policies, N6 between the EASDF and the UPF, N38 between two V-SMFs, N45 from
  the IMS AS (the IMS charging gateway charges instead) and N86 for time synchronization.
- The PCF, not the SMF, reads the influence data from the UDR.

A solid line means that both ends have code, not that every procedure of the specification is covered.

## The architecture map

| Edition | Drawn | Files |
|---|---|---|
| v0.4.0 (current) | 2026-12-28 | [light](../architecture.svg) · [dark](../architecture-dark.svg) · [with the reference points, 4K PNG](../architecture-protocols-4k.png) · [SVG](../architecture-protocols-4k.svg) · [source](../architecture.json) |
| v0.3.3 | 2026-12-20; the 4K picture 2026-12-14 | [light](v0.3.3/architecture.svg) · [dark](v0.3.3/architecture-dark.svg) · [with the reference points, 4K PNG](v0.3.3/architecture-protocols-4k.png) · [SVG](v0.3.3/architecture-protocols-4k.svg) · [source](v0.3.3/architecture.json) |

| | v0.3.3 | v0.4.0 |
|---|---|---|
| Tiles | 93 | 104 |
| Built (solid) | 51 (49 on the 4K picture) | 70 |
| In the pipeline (dashed) | 42 (44 on the 4K picture) | 34 |

- New tiles: N3IWF and TNGF, P-CSCF, I-CSCF, S-CSCF, IMS-GWF, DCSF, MMSC, CBCF, NSWOF, NSMF and NSSMF.
- From dashed to solid: NSSAAF, UCMF, EASDF, EES/ECS (the EES), 5G DDNMF, GBA BSF, IMS AS, and IWK-MSC, which is now the SMSC. Of the ECS nothing is built.
- The influence data goes from the UDR to the PCF, no longer to the SMF.
- The note on the right names the reference points that have code at both ends and are not drawn.

A solid tile means that there is code with tests, not that the function is complete: [`COMPONENT_STATUS.md`](../../COMPONENT_STATUS.md) says what is missing.
