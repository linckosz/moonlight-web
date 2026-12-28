---
paths:
  - "backend/tests/**"
  - "frontend/test/**"
  - "frontend/vitest.config.js"
---

# Test rules

- A test never needs the network, a real host, a real device, a GPU or the wall clock.
  Inject the time and the transport; no sleeping.
- No personal data in a test or a fixture: invented names, documentation addresses
  (`192.0.2.x`, `example.com`), no real device, account, key or path.
- Never lower a threshold, skip a test or delete an assertion to get a green run. The
  gate in `frontend/vitest.config.js` is 70% lines, functions and statements and 60%
  branches, measured only over the files in `coverage.include`.
- A new pure-logic frontend module is added to `coverage.include` together with its
  `frontend/test/<Name>.test.js`. Do not add DOM-, WebRTC-, WebCodecs- or WebGPU-heavy glue
  to that list, and do not mock a whole browser API to cover it.
- Backend suites use `backend/tests/test_framework.h` only: `SECTION`, `CHECK`, `CHECK_EQ`,
  free functions, output through `fprintf(stderr, ...)`.
- A new backend suite is a `run_<name>_tests()` in `backend/tests/test_<name>.cpp`, added
  to the `run_tests` sources in `backend/tests/CMakeLists.txt` and declared and called in
  `backend/tests/main.cpp`. Miss one and the suite silently never runs.
- A security suite is registered in `backend/tests/security_main.cpp` and in the
  `mw-security-tests` target of `backend/CMakeLists.txt`; several run only there. The Linux
  and macOS packaging jobs execute that runner, so it must build without Windows APIs.
- A bug fix comes with a test that fails without the fix. Assert observable behaviour,
  never private internals.
- Do not depend on test order or on files outside the repository.

For depth, load the `testing` skill.
