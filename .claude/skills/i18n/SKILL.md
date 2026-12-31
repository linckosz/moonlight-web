---
name: i18n
description: Translations in MoonlightWeb - the browser runtime, the eight catalogs and their source language, the catalog check, the server's own translated words (tray), the Tolgee editor setup and the translated README. Load it before adding or changing a user-visible string, a key or a language.
user-invocable: false
---

# Translations

One set of JSON catalogs, `frontend/locales/<lang>.json`, holds every language for both
sides: the browser reads them at run time through a small in-repo module, and the server
reads their `host` section for the words it shows on the desktop (tray menu and notices).
English is the source language and the fallback.

## Map

| Path | Owns |
|---|---|
| `frontend/locales/en.json` | The reference catalog: nested sections (`common`, `hosts`, `settings`, `admin`, `stream`, `host`, ...) |
| `frontend/locales/{de,fr,ja,pt,ru,tr,zh}.json` | The other seven. `pt` is Brazilian Portuguese, `zh` is Simplified Chinese |
| `frontend/js/i18n/i18n.js` | The runtime: `init()`, `t(key, vars)`, `applyDOM(root)`, `setLanguage()`, `getLanguage()`, `AVAILABLE_LANGUAGES` |
| `frontend/scripts/check-i18n.cjs` | The catalog check, part of `npm run check` and of the CI `frontend` job |
| `backend/src/HostTranslator.h`, `.cpp` | The server's translator: `kTexts` maps each English `tr()` text to its key under `host` |
| `backend/src/TrayManager.cpp` | Where the tray's `tr()` texts are written |
| `backend/tests/test_host_translator.cpp` | Pins the table against `en.json` and the shipped catalogs against `acceptable()` |
| `frontend/test/i18n.test.js` | Pins lookup, fallback, interpolation and `applyDOM` |
| `frontend/.tolgeerc.json`, `tolgee/docker-compose.yml` | An optional self-hosted editor that pushes and pulls the catalogs. Nothing at run time depends on it |
| `backend/installer/moonlightweb.iss` | The Windows installer's own texts (`[Languages]`, `[CustomMessages]`), apart from the catalogs |
| `README.ja.md` | The Japanese README, linked from the top of `README.md` and `README.next.md` |

## How lookup works

- `init()` picks the language: the stored choice (`localStorage` key `mw-lang`), else the
  first entry of `navigator.languages` whose two-letter base is shipped, else English. It
  always loads `en.json`, then the chosen catalog.
- `t('section.key', {name: value})` resolves the dotted key in the active catalog, then in
  English, then returns the key itself. Placeholders are `{{name}}`; an unknown one is
  left as written.
- There is no plural handling. A text that depends on a count uses separate keys chosen
  by the caller.
- `applyDOM()` fills static markup: `data-i18n="key"` sets the text content,
  `data-i18n-attr="title:key, placeholder:key"` sets attributes.
- `setLanguage()` stores the choice and reloads the page; no view re-renders in place.

## Invariants

- **Every key exists in all eight files.** `check-i18n.cjs` fails on a key missing from a
  locale and on a key a locale has that `en.json` has not.
- **Every `t('literal')` in `frontend/js/` names a key of `en.json`.** A key built at run
  time is written `t('prefix.' + x)`; the check then requires only that the prefix names a
  section. Do not build keys any other way, or the check cannot see them.
- **No user-visible text in a `.js` or `.html` file.** The English in `index.html` is only
  what shows before the catalogs load.
- **`t()` returns plain text, not safe HTML.** Inside an HTML template it goes through
  `escapeHtml` like any other value, and so do its `vars`.
- **`host.*` values obey the server's rules**, checked by `check-i18n.cjs` and again by
  `HostTranslator::acceptable()` at load: the same `%1`..`%N` placeholders as the English,
  at most four times its length and never over 512 characters, no control or
  text-direction character the English has not, the same `&&`, and exactly one `&` before
  a letter when the English has a menu letter (none when it has none). A translation that
  fails is dropped and the English shows.
- **A `host` key and its `tr()` text are one contract.** The English value in `en.json`
  must equal the text in `tr()` and in `kTexts` character for character
  (`test_host_translator.cpp`).
- **The server reads catalogs only from the installation's own frontend folder**
  (`HostTranslator::catalogRoots`), never from the working directory or the environment.

## Known traps

- Two placeholder syntaxes: `{{name}}` in the browser, `%1` under `host`. Mixing them
  passes JSON parsing and fails the check, or prints the braces to the user.
- The check reads `t(...)` calls in `.js` files only. A wrong key in a `data-i18n`
  attribute of `index.html` is not caught: it shows the English already in the markup.
- A missing key never throws: the page shows the dotted key. Look at the page in a second
  language after adding text.
- The installer does not use the catalogs. Its `[Languages]` list (en, fr, zh, ja, pt, ru,
  de) and messages are edited in `moonlightweb.iss`; `ChineseSimplified.isl` is vendored
  because Inno Setup does not ship it.
- `frontend/.tolgeerc.json` lists seven files for push: `zh.json` is not among them, so a
  push from the editor does not carry Chinese.
- `docs/wiki/04-Frontend.md` section 4.6 and the `mw-lang` row of
  `docs/wiki/07-Settings-Reference.md` section 7.4 name fewer languages than are shipped,
  and point to a `docs/i18n.md` that is not in the repository. The code is the reference.
- The marketing site under `website/` has its own per-language folders. They are not part
  of these catalogs and the check does not read them.
- `promote-readme.sh` rewrites `README.md` only. `README.ja.md` is edited by hand.

## Adding a key

1. Add it to `frontend/locales/en.json` in the section of the page that shows it, worded
   like its neighbours.
2. Add the same key, translated, to the other seven files, at the same place in the tree.
3. Use it with `t()` or `data-i18n`.
4. For a server text: write it in English inside `tr()`, add the pair to `kTexts` in
   `backend/src/HostTranslator.cpp`, and add the key under `host` in all eight files.
5. Run `cd frontend && npm run i18n` (or `npm run check`). It prints the key count and the
   locale list when everything agrees.

A translation nobody fluent has read is said so in the pull request, per language.

## Adding a language

1. Create `frontend/locales/<code>.json` with the full key set of `en.json`. The code is
   two lower-case letters: the browser matches on the two-letter base, and the server
   only lists files named `xx.json` or `xx-YY.json`.
2. Add `{ code, label }` to `AVAILABLE_LANGUAGES` in `frontend/js/i18n/i18n.js`, the label
   in the language's own name. The settings selector and the detection read that list.
3. Add the file to `frontend/.tolgeerc.json` if the editor is to carry it.
4. The server needs nothing: it lists the catalog files it finds (`pickLanguage`).
5. Run `npm run check` and `npm test`; the backend suite `run_host_translator_tests`
   checks the new file's `host` section in CI.

## Read more

- `docs/wiki/04-Frontend.md`, section 4.6 i18n.
- Skills: `frontend-ui` (where text is rendered and escaped), `code-style`, `testing`.
