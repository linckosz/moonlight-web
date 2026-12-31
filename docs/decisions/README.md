# Decision log

One file per decision that a future contributor, human or AI agent, would otherwise have to
rediscover: a design that was chosen over another, an approach that was tried and dropped, a
limit that is there on purpose.

It is the long-term memory of the project. Git history says what changed; this folder says why,
and what was ruled out.

## When to add an entry

- A design choice between real alternatives was made.
- Something that looks like the obvious fix was tried and does not work.
- A constraint comes from outside the code (a browser, a driver, a host, a protocol).

Do not add an entry for what the code or a commit message already makes clear.

## File name

`YYYY-MM-DD-short-subject.md`, for example `2026-12-28-touch-layout-per-device.md`. The date is
the day the decision was taken.

## Layout

Copy [`TEMPLATE.md`](TEMPLATE.md). Keep an entry under one page.

## Rules

- English, plain words, facts that were checked. Say how each was checked.
- Nothing personal: no home-directory path, machine name, address, account or key.
- An entry is never rewritten when the decision changes. Add a new entry and set the old one's
  status to `superseded by <file>`.
- Older design notes live in [`docs/design/`](../design/) and the reasons behind the streaming
  workarounds in [wiki chapter 05](../wiki/05-Streaming-and-Transports.md).
