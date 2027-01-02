## ADR-1066: The operator console is a product: brand, themes, detailed menus and a page for every function

**Date:** 2026-12-31. **Status:** Accepted. User-directed after the first look at the v0.5.0 console: "very primitive, not all NFs are clickable", "I want product configurations of ALL NFs", "more professional with our product LOGO and color themes", "all detailed menus". Builds on ADR-0420, ADR-1022 and ADR-1043.

**Context.** The console had six buttons in a row. The detail of a node opened at the top of a long page, so a click further down seemed to do nothing. The settings of all functions were behind one list without a link from the node, as one long form each. Which products belong to a function could not be seen anywhere.

**Decision:**

- **Brand.** A vector mark (`gui/web/src/assets/logo.svg`): the four crystal blades around the AI chip of the release picture, with the project's name. It is also the icon of the page.
- **Themes:** Daylight, Midnight, High contrast, or as the computer. Every colour is a role in `styles.css`. The browser keeps the choice; it is no setting of the network.
- **Menu:** monitoring, network functions, products and prices, customers, control. Every function is in it below its area with its state, and it can be searched. Each page has an address, so back, forward and links to one setting work.
- **A page for each function** (`functions.tsx`): status, settings by topic, products and prices, interfaces, databases, versions and history, restart. The topics are made from the derived schemas (`menus.ts`): a new setting is in the menu without a change of the console.
- **A change goes over several topics.** What is changed and not sent stays while the operator looks elsewhere, is listed with the value before and after, and is sent as one proposal for a second person.
- **Products of a function:** the services it carries or charges, the facts it tells, the products of the catalog and the ready products that depend on it, and a new product that starts from it. The table of services and functions is in `derive_product_templates.py`.
- **Overview:** states, databases, what needs a person, the traffic and the busiest functions, from what the functions report each ten seconds.
- **A lost answer is not a refusal.** A browser drops its open requests when the computer's network changes. The console reads again once; for a change it says that it may have been carried out.
- Reference points have a screen with links to the settings of both sides (`reference-points.json`, generated from the register).

- **The products need ADR-1042 and ADR-1043,** which were made for v0.6.0. The user decided on 2026-12-31 that both and this console are in v0.5.0. Some settings of the CAPIF core, the NWDAF, the AIOTF, the UAE, the VAE and the LI ADMF had no field on the screens; they have one now.

**Not done.**

- The traffic starts when the page is opened and is gone when it is closed. It counts HTTP requests, not octets, calls or sessions. Longer history stays in Prometheus.
- Nothing is charged at functions such as the NRF; their page says so. That a price asks for a parameter of a message that does not reach the CHF (ADR-1044 and later) comes with v0.6.0, as does the history of single settings.
- The descriptions in the menu are short titles, and some settings have no explanation yet beyond their name.
- English only.

**Rejected alternatives.** *A component library*: more dependencies and licences for what one style sheet does, and its inline styles break the content security policy. *One page of settings for each function*: the AMF has 58. *Grafana inside the console*: AGPL, and another sign-in.

**Verified:** `gui/web/scripts/render_smoke.py` opens every entry of the menu of all 67 functions (888 pages) with the settings they are shipped with, under the production content security policy: no error, no empty page, and opening a page changes no setting. It changes one setting, looks elsewhere, comes back and sends it, and starts a product from a function. Pictures in three themes and at the width of a phone were looked at. In a complete Compose installation of v0.5.0 (2027-01-01), in a real browser with the terminal's certificate, password and code: 64 of 66 functions running, two that the lab does not start, 40 of 40 database connections; the settings of all 67 functions open; one setting of the NEF and one drone product were proposed, approved by a second person, and seen again. A phone's data was charged after that. The NEF was then restarted from the console, with a second approval, and ran with version 1 of its settings nine seconds later. That trial found the lost answer, and that `make lab-phone` made no prices when the console had made a product before; both are corrected.
