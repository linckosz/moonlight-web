---
name: testing
description: How tests are written in MoonlightWeb - the Vitest suites of the frontend, the in-repo Qt test framework of the backend, how to add a suite, what is covered by the coverage gate, and what can only be checked by hand. Load it before writing or changing a test, or when deciding how a change will be proven.
user-invocable: false
---

# Writing tests

## What a test is for here

- A test asserts **observable behaviour**: inputs to outputs, bytes emitted, messages sent.
  Never private internals. It must survive a refactor of the implementation.
- A bug fix ships with a test that **fails without the fix**. Check it: revert the fix in
  your head or on disk and see the test go red.
- A test name or its leading comment says what rule it pins and what would break for a user
  if the rule were lost.
- No sleeping, no real network, no real clock. Inject the time and the transport.
- Test data is invented: no real address, device name or account.

## Frontend — Vitest (`frontend/test/`)

- One file per unit or per behaviour: `frontend/test/<Name>.test.js`. Add
  `// @vitest-environment jsdom` at the top when the unit touches the DOM.
- Import from `vitest` (`describe`, `it`, `expect`, `vi`). A module that acts as it loads is
  loaded afresh with `vi.resetModules()` and a dynamic `import()`.
- Run: `npm --prefix frontend test` from the repository root. One file: `npx vitest run test/<Name>.test.js`.
- The coverage gate (70% lines, functions and statements, 60% branches) applies only to the
  modules listed in `coverage.include` of `frontend/vitest.config.js`: the pure-logic units.
  A new pure-logic module is added to that list together with its test.
- DOM-, WebRTC-, WebCodecs- and WebGPU-heavy glue is outside the gate on purpose. Do not mock
  a whole browser API to cover it; move the logic into a pure module and test that.

## Backend — Qt Test runner (`backend/tests/`)

A small in-repo framework, `test_framework.h`: free functions, no test classes.

```cpp
#include "test_framework.h"
#include "common/Thing.h"

// What rule this suite pins, and what breaks without it.
void run_thing_tests()
{
    SECTION("Thing");
    CHECK(thing.isValid());
    CHECK_EQ(thing.name(), QStringLiteral("expected"));
}
```

To add a suite:

1. Create `backend/tests/test_<name>.cpp` with a `run_<name>_tests()` function.
2. Add the file to the `run_tests` sources in `backend/tests/CMakeLists.txt`, with any
   production source it needs that is not already listed.
3. Declare and call `run_<name>_tests()` in `backend/tests/main.cpp`.

Security suites that need only Qt Core and Network (guards, PINs, share and join rules) live in
a second binary, `mw-security-tests`, so that the same checks run on Linux, macOS and Windows:
its sources are listed in `backend/CMakeLists.txt` and its runner is
`backend/tests/security_main.cpp`. Several suites run only there. Before adding a suite, look
where its nearest neighbour is registered and do the same.

Follow a neighbouring suite for each step. Test output goes through `fprintf(stderr, …)`, not
`qInfo()`: the production logger would swallow it.

Run: `cmd //c backend/tests/run_coverage.bat` (Windows, Qt kit in `QTDIR`). It rebuilds the
test tree each time and ends with `Backend TNR: N/N checks passed`. It does not run locally
on Linux or macOS; the pull request's CI runs it.

Design for testability: parsing, validation, policy and state machines live in classes with
no socket and no event loop, with time passed in (see `ConnectionGuard`).

## What cannot be unit-tested

The streaming pipeline — relays, shim, WebRTC, transports, capture and encode — and anything
that depends on a real device, browser, GPU or network. These are checked by hand on a
development instance. For such a change, the report and the pull request say:

- what was done, step by step, and what was seen;
- on which host system, browser, device and network (LAN, another network, mobile data);
- which combinations were **not** tried.

"Should work" is not a test result. If nothing could be tried, say exactly that.

## Do not

- Lower a coverage threshold, skip a test, or delete an assertion to get a green run.
- Add a test that only repeats the implementation (asserting that a constant equals itself).
- Leave a test that depends on the order of other tests or on files outside the repository.
