# AGENTS.md

Operational guide for AI coding agents working in **JustVariables (`jv`)** — a dependency-free C++23 module library (`jv::jv`) implementing the JustVariables `v1.3.0` configuration language.

**Authorities (single sources of truth):**
- Language semantics, grammar, and error taxonomy: [SPEC.md](SPEC.md)
- Public overview and user-facing integration docs: [README.md](README.md)
- C++ code formatting rules: [`.clang-format`](.clang-format)

## Commands

Run all commands from the repository root:

```bash
# Configure (needed on first build or after editing CMakeLists.txt)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo

# Build jv library and jv_tests binary
cmake --build build

# Run full test suite
ctest --test-dir build --output-on-failure

# Format C++ sources per .clang-format (run before finishing)
clang-format -i src/* tests/*
```

### Toolchain & Build Notes

- **Required stack:** CMake >= 4.5, Ninja, and a C++23 compiler supporting `import std;` (verified with Clang 21.1.8).
- `CMakeLists.txt` sets `CMAKE_EXPORT_COMPILE_COMMANDS ON` and `JV_BUILD_TESTS ON` (when top-level).
- `build/`, `.cache/`, and `compile_commands.json` are generated and gitignored.

## Boundaries

- **Always:**
  - Consult the relevant section of [SPEC.md](SPEC.md) before modifying lexical, grammar, typing, evaluation, or formatting behavior.
  - Update `CMakeLists.txt` (`CXX_MODULES`, `internal_modules`, or `PRIVATE` sources) whenever adding, removing, or renaming files in `src/`.
  - Add or update tests in `tests/test_jv.cpp` covering both valid behavior and diagnostic failures for every behavioral change.
  - Run `clang-format -i src/* tests/*`, `cmake --build build`, and `ctest --test-dir build --output-on-failure` before concluding.
- **Ask first:**
  - Before changing public API signatures or types exported in `src/jv.cppm` or `src/types.cppm`.
  - Before altering normative language behavior in [SPEC.md](SPEC.md) or relaxing default security `Limits`.
  - Before raising minimum CMake or C++ compiler requirements.
- **Never:**
  - Never add external third-party dependencies (including test frameworks); both `jv` and `jv_tests` must remain strictly dependency-free.
  - Never edit or commit files under `build/`, `.cache/`, or `compile_commands.json`.
  - Never use C++ exceptions for control flow in library code.
  - Never leak internal `jv::detail` types into `src/types.cppm` or `src/jv.cppm`.
  - Never invent new diagnostic category strings outside the 9 allowed categories below.

## Architecture & Module Layout

| Path | Module / Target | Visibility | Responsibility |
| :--- | :--- | :--- | :--- |
| `CMakeLists.txt` | `jv` (`jv::jv`), `jv_tests` | Build | Declares `CXX_MODULES`, `internal_modules`, `PRIVATE` sources, and `JV_BUILD_TESTS`. |
| `src/jv.cppm`, `src/jv.cpp` | `export module jv;` | Public (`CXX_MODULES`) | Re-exports `:types`; implements `jv::Parser`, `jv::parseString`, `jv::parseFile`, and query helpers. |
| `src/types.cppm` | `export module jv:types;` | Public (`CXX_MODULES`) | Public data model (`Value`, `Object`, `List`, `Document`, etc.), `EvalOptions`/`PolicyMode`/`Limits`/`ObjectSchema`, and `Diagnostic`/`DiagnosticSeverity`/`ErrorReport`. |
| `src/utf8.cppm`, `src/utf8.cpp` | `jv:utf8` | Internal (`jv::detail`) | Leading UTF-8 BOM stripping, Unicode scalar validation, bare CR / control char rejection, `CRLF -> LF` normalization. |
| `src/lexer.cppm`, `src/lexer.cpp` | `jv:lexer` | Internal (`jv::detail`) | Tokenization, `precededByWs` whitespace tracking, raw/numeric literals (`isMinIntAbs`), single-pass quoted string & `interpMode_` scanning. |
| `src/format.cppm`, `src/format.cpp` | `jv:format` | Internal (`jv::detail`) | `:format_spec` parsing, deterministic `float64` default formatting (`formatFloatDefault`), `:d/:i/:u/:f/:e/:g/:s` rules, string memory budgets. |
| `src/parser.cppm`, `src/parser.cpp` | `jv:parser` | Internal (`jv::detail`) | Recursive-descent AST construction, `PolicyRules` / `resolvePolicy`, newline vs. `ml-expression` separation, contextual keywords, postfix rules, structural limits. |
| `src/eval.cppm`, `src/eval.cpp` | `jv:eval` | Internal (`jv::detail`) | `Evaluator`: host schema validation, two-phase static type-lattice checking & cycle detection, `PolicyRules` enforcement, memoized short-circuit evaluation, eager `evalAllInDoc` sweep, `jv` import caching/sandboxing, checked numeric ops. |
| `tests/test_jv.cpp` | `jv_tests` | Tests | Standalone test suite importing `jv`. |
| `README.md`, `SPEC.md`, `examples/` | Docs & Examples | Docs | Human overview, normative `v1.3.0` spec, and annotated `.jv`/C++23 usage examples ([examples/README.md](examples/README.md)). |

## Change Routing

Use this map to locate the right code and spec sections before editing:

| Area of Change | Primary Source Files | Spec / Doc References |
| :--- | :--- | :--- |
| Encoding, BOM, newlines, control chars | `src/utf8.*` | [SPEC.md](SPEC.md) Sec. 2 |
| Tokens, escapes, literals, string interpolation lexing | `src/lexer.*` | [SPEC.md](SPEC.md) Sec. 4, 5.1–5.2, 9.1 |
| Grammar, precedence, `select` syntax, `jv` placement | `src/parser.*` | [SPEC.md](SPEC.md) Sec. 4.1, 4.4, 7.1, 8, Appendix A |
| Scoping, cycles, types, `select` unification, imports, arithmetic | `src/eval.*` | [SPEC.md](SPEC.md) Sec. 5–8, 10, 11 |
| Format specifiers, `float64` stringification, string budgets | `src/format.*`, `src/eval.*` | [SPEC.md](SPEC.md) Sec. 9.2–9.3, 11.2 |
| Public C++ API, `ObjectSchema`, `Limits`, `ErrorReport` | `src/types.cppm`, `src/jv.*`, `src/eval.*` | [README.md](README.md), [SPEC.md](SPEC.md) Sec. 3, 10.3, 11 |

## Code & Specification Invariants

### C++23 Module Hygiene
- Place `import std;` immediately after `module ...;` or `export module ...;` instead of `#include`ing standard library headers in a global module fragment.
- Reserve global module fragments strictly for non-modular platform/third-party headers (none are currently needed).
- Keep all AST, lexer, UTF-8, formatter, and evaluator internals inside `jv::detail` partitions.

### Error Handling & Diagnostics
- Return `std::expected<..., ErrorReport>` or `std::optional` and record structured `Diagnostic` entries (with `DiagnosticSeverity` and document/location when available).
- Honor `limits.maxDiagnostics` independently for errors (`truncated = true`) and warnings (`warningsTruncated = true`) so warnings never suppress fatal errors or halt evaluation.
- Keep `PolicyRules` strictly inside `jv::detail` (`src/parser.cppm`), exposing only `PolicyMode` (`Permissive` default / `Strict`) in `src/types.cppm`.
- Use **only** these 9 diagnostic category strings (the 8 language categories in [SPEC.md](SPEC.md) Appendix B plus `Schema` for Layer-3 host schema validation):
  `Encoding / Lexical`, `Syntax`, `Declaration / Scope`, `Type`, `Evaluation / Arithmetic`, `Formatting`, `Composition (jv)`, `Limit`, `Schema`.

### Language & Security Invariants
- **Three-layer separation** ([SPEC.md](SPEC.md) Sec. 3): Keep core language semantics (`jv:parser`/`jv:eval`), host I/O & limits (`EvalOptions`/`Limits`), and application schemas (`ObjectSchema`) strictly decoupled.
- **Two-phase checking + eager sweep** ([SPEC.md](SPEC.md) Sec. 10.1): Preserve Phase 1 static type/scope/cycle checking across all branches and operands (including untaken `select` arms and short-circuited `&&`/`||` RHS), and preserve `evalAllInDoc` across every top-level declaration, field, list, and imported document.
- **Cycle granularity** ([SPEC.md](SPEC.md) Sec. 6.4): Track cycles at declaration granularity for top-level bindings and field granularity for sibling fields inside one object. Nested objects must never inherit parent object fields.
- **Non-copyable namespaces** ([SPEC.md](SPEC.md) Sec. 7.4): `jv` import aliases are compile-time `NamespaceHandle`s only—never first-class `Value`s.
- **Strict typing** ([SPEC.md](SPEC.md) Sec. 5, 8): Never introduce implicit type coercion outside string interpolation (only exact numeric comparison and `int64 -> float64` numeric promotion where specified).
- **Resource & sandbox guards** ([SPEC.md](SPEC.md) Sec. 11): Maintain `Limits`, `sandboxRoot`, `allowFilesystemImports`, `validateHostNamespace`, `allocatedStringBytes_`, checked `int64` arithmetic, and finite `float64` validation.

## High-Risk Pitfalls

| Area | Rule / Failure Mode |
| :--- | :--- |
| `CMakeLists.txt` | Adding or renaming files under `src/` without updating `CXX_MODULES`, `internal_modules`, or `PRIVATE` sources breaks C++23 module dependency scanning. |
| `INT64_MIN` literal | Only direct unary `-` on `9223372036854775808` (`isMinIntAbs`) produces `INT64_MIN`. Parenthesized `-(9223372036854775808)` and `--9223372036854775808` must fail with overflow. |
| Contextual keywords | Only `true` and `false` are globally reserved. `jv`, `select`, `when`, and `else` are contextual—except `jv` and `select` are rejected as object type identifiers / `ObjectSchema` names. |
| Postfix whitespace | The lexer tracks `precededByWs`; any whitespace before `.`, after `.`, or before `[` in reference chains (`a . b`, `a [0]`) must fail as a `Syntax` error. |
| Single-pass interpolation | `interpMode_` must decode literal escapes directly so `\u007B` does not open interpolation, and inner `\"...\"` strings are never recursively interpolated. |
| Exact `int64`/`float64` comparison | Never cast `int64` blindly to `double` for comparisons or `select(target)` matching; preserve exact mathematical ordering above $2^{53}$ via `compareIntFloat` and treat `-0.0 == 0` as `true`. |
| Diagnostic caps | Any newly added error or warning emission path must check `limits.maxDiagnostics` independently (`truncated` for errors, `warningsTruncated` for warnings). |

## Testing & Verification Checklist

- **Test style (`tests/test_jv.cpp`):** Follow existing helpers (`CHECK`, `parseOk`, `expectErr`/`EXPECT_ERR`, `ScopedTempDir`). Do not introduce external test libraries.
- **Error assertions:** For negative tests, assert the diagnostic category, source location/line, and message (and `truncated` behavior if testing caps).
- **Filesystem tests:** Isolate any temporary `.jv` import fixtures inside `ScopedTempDir`.
- **Before finishing any change:**
  1. Run `clang-format -i src/* tests/*` (`.clang-format` is authoritative; do not hand-reformat unrelated files).
  2. Run `cmake --build build && ctest --test-dir build --output-on-failure` and verify zero failures.
  3. Keep docs synchronized: update [SPEC.md](SPEC.md) for language rule changes, [README.md](README.md) for public C++ API or integration changes, and [AGENTS.md](AGENTS.md) for module layout, build flag, or internal invariant changes.
