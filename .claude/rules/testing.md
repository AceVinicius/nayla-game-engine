---
paths:
  - "tests/**"
---

# Testing Rules

Test contracts, not incidental implementation details.

Layers: core unit, API contract, backend, integration, architecture/dependency. Report unavailable platforms or hardware; do not weaken tests.

## Writing tests

- Use `tests/check.h`: `CHECK`, `CHECK_OK`, `EXPECT` (exact result code), `TestCase` table + `RUN_TESTS`. Never copy `printf`/`return 1` blocks.
- No `assert()`: Release defines `NDEBUG` and compiles it away, so the test passes vacuously.
- Architecture checks are rows in `tests/architecture/test_core_invariants.c`, not new blocks.
- A check that cannot fail is worse than none: a test must show its subject ran, e.g. assert the injected allocator was used (`rules/defects.md` § C and tests).
- `tools/factory test` runs debug only; `check` is the gate.
