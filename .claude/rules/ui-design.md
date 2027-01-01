---
paths:
  - "frontend/css/**"
  - "frontend/js/ui/**"
  - "frontend/index.html"
  - "frontend/owner-handoff.html"
---

# UI design rules

Load the `ui-design` skill before adding or restyling anything a user sees. In short:

- Reuse an existing component (`frontend/css/components.css`) before writing a new one.
- Colours, font sizes, spacing, radii and glows come from `frontend/css/tokens.css`. No raw
  value where a token exists, no legacy alias, no new token without the maintainer.
- One yellow `btn` per screen for the main action; `btn-secondary` for the rest;
  `btn-danger` only for what stops, deletes or revokes, and always behind a confirmation.
- Messages use `Toast`; questions use `confirmAction` (`frontend/js/ui/ConfirmDialog.js`),
  never `window.confirm` or `window.alert` directly.
- Corners are angular and notched. A notched element takes an inset edge and a `filter`
  glow, never an outer shadow.
- Every action is a real button, link or form control, keeps its focus outline, and works
  without hover: a TV has only the arrows.
- No `style="…"` in a template except a value computed at run time.
- A visible change to an existing screen is agreed with the maintainer first and comes with
  before and after screenshots, phone width included.
- Do not tidy old stylesheet rules in passing: that changes what users see.
