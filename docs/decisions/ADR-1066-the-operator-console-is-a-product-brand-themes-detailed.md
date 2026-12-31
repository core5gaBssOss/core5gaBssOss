## ADR-1066: The operator console is a product: brand, themes, detailed menus and a page for every function

**Date:** 2026-12-31. **Status:** Accepted. User-directed after the first look at the v0.5.0 console: "very primitive, not all NFs are clickable", "I want product configurations of ALL NFs", "more professional with our product LOGO and color themes", "all detailed menus". Builds on ADR-0420, ADR-1022 and ADR-1043.

**Context.** The console had six buttons in a row. The detail of a node opened at the top of a long page, so a click further down seemed to do nothing. The settings of all functions were behind one list without a link from the node, as one long form each. Which products belong to a function could not be seen anywhere.

**Decision:**

- **Brand.** A vector mark (`gui/web/src/assets/logo.svg`): the four crystal blades around the AI chip of the release picture, with the project's name. It is also the icon of the page.
- **Themes:** Daylight, Midnight, High contrast, or as the computer. Every colour is a role in `styles.css`. The browser keeps the choice; it is no setting of the network.
- **Menu:** monitoring, network functions, products and prices, customers, control. Every function is in it below its area with its state, and it can be searched. Each page has an address, so back, forward and links to one setting work.
- **A page for each function** (`functions.tsx`): status, settings by topic, products and prices, price parameters, interfaces, databases, versions and history, restart. The topics are made from the derived schemas (`menus.ts`): a new setting is in the menu without a change of the console.
- **A change goes over several topics.** What is changed and not sent stays while the operator looks elsewhere, is listed with the value before and after, and is sent as one proposal for a second person.
- **Products of a function:** the services it carries or charges, the facts it tells, the products of the catalog and the ready products that depend on it, and a new product that starts from it. The table of services and functions is in `derive_product_templates.py`.
- **Overview:** states, databases, what needs a person, the traffic and the busiest functions, from what the functions report each ten seconds.
- Reference points have a screen with links to the settings of both sides (`reference-points.json`, generated from the register).

**Not done.**

- The traffic starts when the page is opened and is gone when it is closed. It counts HTTP requests, not octets, calls or sessions. Longer history stays in Prometheus.
- 26 components have no price parameters. Nothing is charged at functions such as the NRF; their page says so.
- The descriptions in the menu are short titles, and some settings have no explanation yet beyond their name.
- English only.

**Rejected alternatives.** *A component library*: more dependencies and licences for what one style sheet does, and its inline styles break the content security policy. *One page of settings for each function*: the AMF has 58. *Grafana inside the console*: AGPL, and another sign-in.

**Verified:** `gui/web/scripts/render_smoke.py` opens every entry of the menu of all 68 functions (990 pages) with the settings they are shipped with, under the production content security policy: no error, no empty page, and opening a page changes no setting. It changes one setting, looks elsewhere, comes back and sends it, and starts a product from a function. Pictures in three themes and at the width of a phone were looked at. Not yet used against a running installation.
