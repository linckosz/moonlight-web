---
name: ui-design
description: The look and feel of the MoonlightWeb interface as it exists today - colours and what each one means, type, spacing, which button for which action, cards, dialogs, toasts, focus ring, phone and TV rules, and what not to do. Load it before adding or restyling anything a user sees - a button, a field, a dialog, a message, a page section, a stylesheet rule.
user-invocable: false
---

# UI design

This describes the interface as it is, so that a new screen looks like the ones around it.
It is not a redesign brief. How the pages are built (views, overlays, `destroy()`, escaping)
is the `frontend-ui` skill; this one is only about what the user sees.

The direction, stated at the top of `frontend/css/tokens.css`: near-black surfaces, one
signature neon yellow, cyan and magenta as secondary neons, bevelled ("notched") corners,
thin neon edges with a glow on hover.

## Where things are

| File | Holds |
|---|---|
| `frontend/css/tokens.css` | Every colour, size, spacing step, radius, notch, shadow and glow, as CSS variables |
| `frontend/css/base.css` | Reset, page background, headings, the focus ring (keyboard and TV), scrollbar, text helpers, reduced motion |
| `frontend/css/layout.css` | Header, the scrolling main area, footer, the phone header |
| `frontend/css/components.css` | Buttons, card surface, form fields, badges, toasts, dialogs, tables, icons, `.u-*` utilities |
| `frontend/css/views/<page>.css` | What only one page uses (`hosts`, `apps`, `settings`, `login`, `admin`, `share`, `gamepad`) |
| `frontend/css/stream.css` | Everything drawn over the picture |
| `frontend/js/ui/icons.js` | The icons: inline SVG, `currentColor`, sized `1em` by `.icon` |
| `frontend/js/ui/Toast.js`, `ConfirmDialog.js`, `PairDialog.js` | The message, the question and the dialog to copy |

Look for an existing component first. A new rule goes in `components.css` only if two pages
use it; otherwise in that page's file.

## Colour: one role each

Use the variable, never the value. If no variable fits, that is a question for the
maintainer, not a new hex code.

| Variable | Role |
|---|---|
| `--surface-0` … `--surface-4` | Backgrounds, darkest to lightest: page, panel, dialog, raised control, hovered control |
| `--surface-glass` | The frosted card background (with `backdrop-filter`) |
| `--text-1`, `--text-2`, `--text-3` | Main text, secondary text and descriptions, disabled or faint text |
| `--accent-1` (yellow) | The main action of a screen, the selected state, the keyboard focus ring. `--accent-strong` on hover, `--accent-deep` when pressed |
| `--on-accent` | Text on a yellow fill (near-black). Never white on yellow |
| `--neon-cyan`, `--border-1`, `--border-2` | Edges and hairlines, secondary buttons on hover, informative highlights |
| `--c-success` | Ready, connected, "Open" |
| `--c-warning` | Needs attention, locked, degraded |
| `--c-danger` (same hue as `--neon-magenta`) | Destroys, stops or revokes something; offline |
| `--c-info` | Neutral information |
| `--c-danger-text`, `--c-warning-text` | The same meanings as **paragraph text**: the saturated colours read badly at small sizes |
| `--c-*-soft`, `--accent-soft`, `--cyan-soft` | The tinted background behind a coloured label or badge |

Colour is never the only signal: a state also has a word or an icon (`.status-badge` always
carries text).

The names at the bottom of `tokens.css` (`--bg-card`, `--text-primary`, `--accent`,
`--error`, `--radius`…) are legacy aliases kept for old rules. Do not use them in new code.

## Type

- `--font-ui` (Rajdhani, served from this machine in weights 500, 600, 700) for everything;
  `--font-mono` (Share Tech Mono) for codes, addresses, PINs and figures that must line up
  (`.u-mono`). Languages outside the Latin sets fall back to the system font, so do not rely
  on Rajdhani's narrow width to make a label fit.
- Sizes come from the scale: `--fs-xs` 12px, `--fs-sm` 14px, `--fs-md` 16px, `--fs-lg`
  18px, `--fs-xl` 22px, `--fs-2xl` 28px. Body text is 16px, weight 500.
- `h1`, `h2`, section titles, buttons and badges are UPPERCASE with letter-spacing, done in
  CSS. Write the catalog text in normal case.
- A label is `--fs-sm` / 600 (`.settings-label`); its description is `--fs-xs`, `--text-2`
  (`.setting-desc`); a hint under a field is `.hint` or `.settings-note`.
- Text length changes a lot between the eight languages. No fixed width on anything that
  holds text; let it wrap (`.pairing-actions-stack` exists for long button labels).

## Spacing and shape

- Spacing uses the 4px scale: `--space-1` 4, `-2` 8, `-3` 12, `-4` 16, `-5` 24, `-6` 32,
  `-8` 48. Gaps between controls are `--space-2` or `--space-3`; between blocks `--space-5`.
- Corners are angular: `--radius-sm` 2px, `--radius-md` 3px, `--radius-lg` 4px. Nothing
  round belongs to the app; the one round control (the Discord button) is round on purpose,
  to read as "somewhere else".
- The notch is the signature: `clip-path: var(--notch-sm)` on buttons, `var(--notch-lg)` on
  cards and dialogs. A clipped element cannot show an outer `box-shadow` or an outer
  outline: its edge is an **inset** shadow (`--edge-cyan`, `--edge-accent`) and its glow a
  `filter` (`--glow-cyan`, `--glow-accent`).
- A card (`.host-card`, `.app-card`, `.settings-section`) is one shared rule in
  `components.css`: glass background, large notch, cyan inset edge. Add a new card to that
  selector list instead of copying it.
- Motion is short (0.15 s for colour, 0.2–0.3 s for appearing) and never carries meaning on
  its own: `base.css` switches animations off under `prefers-reduced-motion`.

## Buttons: which one for what

All are `<button class="btn …">` (`components.css`). At most one yellow button per screen or
dialog.

| Class | Looks like | Use it for |
|---|---|---|
| `btn` alone | Yellow fill, dark text | The one main action: Save, Send, Join, Done |
| `btn btn-secondary` | Dark, cyan edge | Every other action: Cancel, Copy, Refresh, Back. The default choice |
| `btn btn-neutral` | Yellow outline | A main action that should not shout: "Add manually", "Reset defaults", the login submit |
| `btn btn-danger` | Magenta fill | Stops, deletes, revokes, logs out. Always behind a confirmation |
| `btn btn-open` | Green fill | Opening a host that is ready |
| `btn btn-link` | Underlined yellow text | A minor action inside a sentence or under a block |
| `btn-icon` | 38px square, icon only | Header actions. Needs an `aria-label`; `.has-label` shows the name beside it where there is room |
| `view-close-btn` | 34px × | Closing a page opened over the list |

Modifiers: `btn-small` (dense rows, tables), `btn-loading` (spinner, no clicks) while the
action runs, and the `disabled` attribute (not a class) when it cannot run. A disabled
button says why nearby when the reason is not obvious.

In a row of actions the cancelling button comes first and the confirming one last
(`ConfirmDialog.js`, `.pairing-actions`).

## Fields

Copy the structure of `SettingsView.js`: `.settings-section` > `.settings-section-title` >
`.settings-field` > `.settings-label` + `.setting-desc` + the control (`.settings-select`,
`.settings-slider`, `.settings-checkbox-label`). The select has one custom chevron
everywhere; do not restyle a native control locally. A setting that only experts need is
hidden in Simple mode by `frontend/js/ui/viewMode.js`: follow what the neighbouring rows do.

## Dialogs and messages

| Need | Use | Not |
|---|---|---|
| Report that something happened, or failed | `Toast.success / error / warning / info` (4 s; `durationMs` for advice to read; `sticky` plus `action` for an offer) | A dialog the user has to close |
| Ask "are you sure?" | `confirmAction(message, { danger, confirmLabel })` from `ConfirmDialog.js` | `window.confirm` called directly: a TV browser swallows it |
| State something the user must acknowledge | `noticeDialog` from `ConfirmDialog.js` | `window.alert` |
| A form or a multi-step exchange | `.pairing-overlay` > `.pairing-dialog` (see `PairDialog.js`, `BackendDialog.js`) | A new overlay shell |
| A problem with one field | Text under that field (`.hint`, `.text-danger`, `.settings-note`) | A toast that disappears before it is read |

A dialog has a title, one short paragraph, and its actions at the bottom. A new one closes
on Escape and on its cancelling button (most existing ones do; `ConfirmDialog.js` is the
model). An error
message says what happened and what to do next, in the user's words; no code, no stack.

Stacking order in use: page chrome 100–200, dialogs 1000, share dialogs 1200, toasts 2000,
stream layers and the fullscreen fallback 9990 and above. Pick the level of the nearest
existing thing of the same kind; do not add a new top.

## Phone

- The working breakpoint is `@media (max-width: 600px)`; the stream also reacts to a short
  landscape screen (`max-height: 520px`). Reuse these; do not introduce a new width.
- Below it: one column, buttons that shared a row stack, toasts span the width, tables
  become one card per row (`.sessions-table` in `components.css`).
- Anything a finger presses is at least about 38–40px in both directions.
- Hover is decoration only. Whatever it reveals must also be reachable by tap and by focus.
  A new rule that lifts or glows on hover goes under `@media (hover: hover)`, so a tap does
  not leave it stuck.
- Fixed things at the bottom add `var(--kbd-inset)` so the on-screen keyboard does not
  cover them, and respect `env(safe-area-inset-*)` near the edges.

## TV and remote

On a TV the focus is the only pointer, three metres away (`RemoteNav.js`, `base.css`).

- Every action is a real `<button>`, `<a href>` or form control. A clickable `<div>` cannot
  be reached with the arrows.
- Never remove or restyle the focus outline. On notched elements it is drawn **inside**
  (`outline-offset` negative) because the clip-path would cut it; a new notched component is
  added to those selector lists in `base.css`.
- Anything that opens over the page is listed in `LAYER_SELECTOR` (`RemoteNav.js`) so the
  arrows stay inside it. Mark the element that should get the focus with `data-nav-initial`:
  the safe choice, so Cancel in a dangerous question.
- Elements of a list that is rebuilt keep the focus through a stable `id` or `data-nav-key`.
- Back does not reach the page on a TV: every layer has a visible way out.
- Lay controls out on a rough grid. The arrows move to the nearest element in that
  direction, so a control tucked in a corner may be unreachable.
- No action may depend on hover, right-click, long-press or drag alone.

## Do not

- Write a colour, a font size or a spacing as a raw value when a token exists, or add a
  token without asking.
- Use a legacy alias, or a variable that `tokens.css` does not define.
- Put `style="…"` in a template, except for a value computed at run time (a progress
  width). Use a class or a `.u-*` utility; hide with `.u-hidden` or the `hidden` attribute.
- Round the corners, add a drop shadow to a notched element, or bring in a second accent.
- Add an icon set, a font, a CSS framework or a remote asset. A new icon is a function in
  `icons.js`, drawn with strokes in `currentColor`.
- Write text in the markup or the script: every word is a catalog key in all eight
  languages (`i18n` skill). No text baked into an image.
- Use yellow for something that is not the main action or a selection, or red for anything
  that is not destructive or broken.
- Restyle an existing component from a page's stylesheet to make one screen different.
- Change how an existing screen looks as a side effect. A visible change is agreed with the
  maintainer first and comes with before and after screenshots, on a phone width too.

## Before you call it done

1. Phone width (360px), desktop, and keyboard only: Tab reaches everything, the ring shows.
2. With `localStorage.mw_remote_nav = 'on'` on a desktop: the arrows reach every control and
   stay inside an open dialog. That is a stand-in, not a TV: say which real devices were
   tried and which were not.
3. The longest language does not break the layout (German and French are usually longest).
4. `npm --prefix frontend run check`, and the screenshots in the pull request. A screenshot
   shows no machine name, account name, address or PIN: it becomes public.

The existing stylesheets do not follow every rule above (raw sizes in `stream.css` and
`views/share.css`, for instance). New code follows the rules; do not "fix" old rules in
passing, since that changes what users see.
