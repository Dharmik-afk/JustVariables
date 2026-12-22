# AGENTS.md

Operational instructions for AI coding agents working in the **JustVariables (`jv`)** repository — a dependency-free C++23 module library (`jv::jv`) implementing the JustVariables `v1.3.0` Draft configuration language.

- For the normative language specification (three-layer architecture, semantics, ABNF grammar, and error categories), see [SPEC.md](SPEC.md).
- For library overview, CMake integration, and public C++ API summary, see [README.md](README.md).

## Commands

Run these from the repository root:

```bash
# Configure (if build/ does not exist or CMakeLists.txt changed)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo

# Build library and test binary
cmake --build build

# Run the full test suite
ctest --test-dir build --output-on-failure

# Format C++ sources per .clang-format
clang-format -i src/* tests/*
```

### Toolchain & Build Notes

- **Required toolchain**: CMake >= 4.5, Ninja, and a C++23 modules-capable compiler with `import std;` support (verified with Clang 21.1.8).
- `CMakeLists.txt` enables `CMAKE_EXPORT_COMPILE_COMMANDS ON` and `JV_BUILD_TESTS` (`ON` by default when top-level).
- `build/`, `.cache/`, and `compile_commands.json` are gitignored (`.gitignore`).

## Repository & Module Layout

C++23 modules live in `src/` and are registered explicitly in `CMakeLists.txt`. If you add or rename files in `src/`, update the matching `FILE_SET` (`CXX_MODULES` or `internal_modules`) or `PRIVATE` sources list in `CMakeLists.txt`.

| Path | Module / Target | Role |
| :--- | :--- | :--- |
| `CMakeLists.txt` | `jv` (`jv::jv`), `jv_tests` | Build config, `CXX_MODULES` / `internal_modules` file sets, `JV_BUILD_TESTS`. |
| `src/jv.cppm`, `src/jv.cpp` | `export module jv;` (`CXX_MODULES`) | Re-exports `:types`; implements fluent `jv::Parser`, `jv::parseString`, `jv::parseFile`, and query helpers on `Document`, `Object`, `Value`, `ObjectSchema`, and `ErrorReport`. |
| `src/types.cppm` | `export module jv:types;` (`CXX_MODULES`) | Public data model (`Value`, `Object`, `ObjectData`, `List`, `Field`, `Document`, `ImportedDocument`, `ObjectScope`), options (`EvalOptions`, `Limits`, `HostNamespace`, `ObjectSchema`, `FieldSpec`, `UnknownObjectPolicy`), and diagnostics (`SourceLocation`, `Diagnostic`, `ErrorReport`). |
| `src/utf8.cppm`, `src/utf8.cpp` | `jv:utf8` (`internal_modules`, `jv::detail`) | Strips optional leading UTF-8 BOM, validates Unicode scalar values, rejects surrogates/overlong sequences/bare CR/forbidden control chars, and normalizes `CRLF` to `LF`. |
| `src/lexer.cppm`, `src/lexer.cpp` | `jv:lexer` (`internal_modules`, `jv::detail`) | Tokenizes with `precededByWs` tracking, comparison/logical/`=>` operators, raw strings, numeric literals (`9223372036854775808` tracked via `isMinIntAbs`), and single-pass quoted string scanning (spawning a nested `Lexer` in `interpMode_` for `{expr:spec}` and `\"...\"` inner strings). |
| `src/format.cppm`, `src/format.cpp` | `jv:format` (`internal_modules`, `jv::detail`) | Parses `:format_spec`, implements deterministic `float64` formatting (`formatFloatDefault`) and `:d/:i/:u/:f/:e/:g/:s` rules, and enforces string memory budgets. |
| `src/parser.cppm`, `src/parser.cpp` | `jv:parser` (`internal_modules`, `jv::detail`) | Recursive-descent AST builder (`DocumentAst`, `DeclAst`, `ExprAst` including `UnaryNotExprAst`, `BinaryCmpExprAst`, `BinaryLogicExprAst`, `SelectExprAst`): newline statement/field/`select`-arm separation, `ml-expression` rules inside `(...)`/`[...]`, non-associative comparisons, contextual `select`/`when`/`else`, identifier-rooted postfix `.`/`[]`, top-level-only `jv { ... }`, non-empty objects, direct `-9223372036854775808` -> `INT64_MIN`, and nesting/element/`maxSelectArms` limits. |
| `src/eval.cppm`, `src/eval.cpp` | `jv:eval` (`internal_modules`, `jv::detail`) | `Evaluator`: host schema validation (rejecting `"jv"` and `"select"`), `parseAndInitDoc`, two-phase static type-lattice checking & cycle detection (`staticCheckDecl`/`staticCheckExpr`), demand-driven memoized short-circuit evaluation (`evalAllInDoc`), `jv` import caching/sandboxing, exact `compareIntFloat`, checked integer/float arithmetic, and immutable `Document` export. |
| `tests/test_jv.cpp` | `jv_tests` | Self-contained test suite importing `jv` (uses `CHECK`, `parseOk`, `expectErr`/`EXPECT_ERR`, and `ScopedTempDir`; no external test framework). |
| `README.md` | Docs | Project landing page, quick example, CMake integration, and public C++ API overview. |
| `SPEC.md` | Docs | Normative JustVariables `v1.3.0` (Draft) language specification, ABNF grammar, and error categories. |

## Code & Language Invariants

### C++23 Module Hygiene
- Import the C++23 standard library via `import std;` immediately after the module declaration (`module ...;` / `export module ...;`) rather than `#include`ing standard headers in a global module fragment.
- Reserve global module fragments strictly for non-modular third-party or platform headers if ever required.
- Keep all internal AST, lexer, UTF-8, format, and evaluator types inside `jv::detail` partitions; never leak internal types into `jv:types`.

### Error Handling & Diagnostics
- Do **not** use exceptions for control flow. Return `std::expected<..., ErrorReport>` or `std::optional` and append structured `Diagnostic` entries.
- Always respect `limits.maxDiagnostics` and set `truncated = true` when the cap is reached.
- Use **only** the existing diagnostic category strings:
  - `Encoding / Lexical`
  - `Syntax`
  - `Declaration / Scope`
  - `Type`
  - `Evaluation / Arithmetic`
  - `Formatting`
  - `Composition (jv)`
  - `Limit`
  - `Schema`

### Specification Compliance ([SPEC.md](SPEC.md))
- **Three-layer separation**: Keep language semantics, parser/host I/O/limits, and consuming-application schema validation cleanly separated (`SPEC.md` Section 3).
- **Two-phase checking & eager evaluation**: Preserve Phase 1 static checks across all branches/operands and `evalAllInDoc` across all top-level declarations, fields, lists, and imported documents (even unreferenced ones).
- **Contextual keywords**: Keep `true` and `false` as the only globally reserved keywords; `select`, `when`, and `else` are contextual only (`select` rejected as `ObjectSchema`/object literal type).
- **Cycle granularity**: Track cycles at **declaration level** for top-level declarations and **field level** for sibling fields inside an object; nested objects must never inherit parent object fields.
- **Non-copyable namespaces**: Keep `jv` import aliases as compile-time `NamespaceHandle`s, never first-class `Value`s.
- **Strict typing**: Do not introduce implicit type coercion outside string interpolation.
- **Security & resource controls**: Enforce `Limits`, `sandboxRoot`, `allowFilesystemImports`, `validateHostNamespace`, `allocatedStringBytes_`, checked `int64` overflow, and finite `float64` checks.

## Common Pitfalls

| Area | Pitfall / Rule |
| :--- | :--- |
| `CMakeLists.txt` | Adding/renaming files in `src/` without updating `CXX_MODULES`, `internal_modules`, or `PRIVATE` sources breaks module scanning. |
| `INT64_MIN` literal | Only direct unary `-` on `9223372036854775808` (`isMinIntAbs`) produces `INT64_MIN`; parenthesized `-(9223372036854775808)` and `--9223372036854775808` must fail with overflow. |
| Reference whitespace | Lexer tracks `precededByWs`; whitespace before `.`, after `.`, or before `[` in reference chains must be rejected as a syntax error. |
| Interpolation scanning | Single-pass `interpMode_` lexer must decode literal escapes directly so `\u007B` does not start interpolation and inner `\"...\"` strings are never recursively interpolated. |
| Diagnostic caps | Every new error path must honor `limits.maxDiagnostics` and set `truncated = true` when capped. |

## Formatting & Verification Checklist

- **Formatting** (`.clang-format`): `BasedOnStyle: LLVM`, `UseTab: Always`, `TabWidth: 4`, `IndentWidth: 4`, `AlignAfterOpenBracket: DontAlign`, `AlignOperands: DontAlign`.
- **Testing**: When changing parsing, evaluation, formatting, or schema APIs, add tests in `tests/test_jv.cpp` covering both valid behavior and failure diagnostics (asserting diagnostic category, source location/line, and error message).
- **Before finishing a change**:
  1. Run `clang-format -i src/* tests/*`.
  2. Run `cmake --build build && ctest --test-dir build --output-on-failure` and ensure all tests pass.
  3. Update `SPEC.md` if any language rule changes, `README.md` if public C++ APIs or integration steps change, and `AGENTS.md` if module partitions, build flags, or internal invariants change.
