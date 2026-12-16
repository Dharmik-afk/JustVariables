# AGENTS.md

Guidance for coding agents working in the **JustVariables (`jv`)** repository.

## Project Overview

JustVariables is a minimal, declarative configuration language (`v1.2.0` Draft, specified in `README.md`) implemented as a dependency-free C++23 module library (`jv::jv`) with a standalone CTest suite (`jv_tests`).

The project maintains strict three-layer separation (`README.md` Section 3):
1. **Language Layer**: Lexical rules, ABNF grammar, 5 core types (`int64`/`float64` Numbers, `String`, `Boolean`, `List`, `Object`), scoping, arithmetic, single-pass string interpolation, and isolated namespaces.
2. **Implementation / Parser Layer**: UTF-8 normalization, host I/O, `jv { source = ... }` loading/deduplication, `jv { host = ... }` namespaces, sandboxing, resource `Limits`, and capped `Diagnostic` reporting.
3. **Consuming Application Layer**: Host-registered `ObjectSchema` validation, `UnknownObjectPolicy`, host namespaces, and typed `Document` / `Object` / `Value` query APIs.

## Build, Format, and Test Commands

Requires **CMake >= 4.5**, **Ninja**, and a **C++23 modules-capable compiler** with `import std;` support (verified with Clang 21.1.8).

```bash
# Configure (if build/ does not exist or CMakeLists.txt changed)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo

# Build library and test binary
cmake --build build

# Run test suite
ctest --test-dir build --output-on-failure

# Format C++ sources per .clang-format
clang-format -i src/* tests/*
```

Notes:
- `build/`, `.cache/`, and `compile_commands.json` are gitignored (`.gitignore`).
- `CMakeLists.txt` enables `CMAKE_EXPORT_COMPILE_COMMANDS ON` and `JV_BUILD_TESTS` (on by default when top-level).

## Repository & Module Architecture

C++23 modules are organized in `src/` and registered explicitly in `CMakeLists.txt`:

- **Public Module Units (`CXX_MODULES`)**:
  - `src/jv.cppm`, `src/jv.cpp` (`export module jv;`): Re-exports `:types`; implements the fluent `jv::Parser` builder, `jv::parseString`, `jv::parseFile`, and query helpers on `Document`, `Object`, `Value`, `ObjectSchema`, and `ErrorReport`.
  - `src/types.cppm` (`export module jv:types;`): Public data model (`Value`, `Object`, `ObjectData`, `List`, `Field`, `Document`, `ImportedDocument`, `ObjectScope`), options (`EvalOptions`, `Limits`, `HostNamespace`, `ObjectSchema`, `FieldSpec`, `UnknownObjectPolicy`), and diagnostics (`SourceLocation`, `Diagnostic`, `ErrorReport`).
- **Internal Module Partitions (`internal_modules`, namespace `jv::detail`)**:
  - `src/utf8.cppm`, `src/utf8.cpp` (`jv:utf8`): Strips optional leading UTF-8 BOM, validates scalar values, rejects surrogates/overlong sequences/bare CR/forbidden control chars, and normalizes `CRLF` to `LF`.
  - `src/lexer.cppm`, `src/lexer.cpp` (`jv:lexer`): Tokenizes source with `precededByWs` tracking, raw strings, numeric literals (tracking `9223372036854775808` via `isMinIntAbs`), and single-pass quoted string scanning (spawning a nested `Lexer` in `interpMode_` for `{expr:spec}` and `\"...\"` inner strings).
  - `src/format.cppm`, `src/format.cpp` (`jv:format`): Parses `:format_spec`, implements deterministic `float64` formatting (`formatFloatDefault`) and `:d/:i/:u/:f/:e/:g/:s` rules, and checks string memory budgets.
  - `src/parser.cppm`, `src/parser.cpp` (`jv:parser`): Recursive-descent AST builder (`DocumentAst`, `DeclAst`, `ExprAst`), enforcing newline statement/field separation, `ml-expression` multiline rules inside `(...)` and `[...]`, identifier-rooted postfix `.`/`[]`, top-level-only `jv { ... }`, non-empty objects, direct `-9223372036854775808` -> `INT64_MIN`, and nesting/element limits.
  - `src/eval.cppm`, `src/eval.cpp` (`jv:eval`): `Evaluator` driving host schema validation, `parseAndInitDoc`, demand-driven memoized evaluation with cycle detection, eager validation sweep (`evalAllInDoc`), `jv` import caching/sandboxing, checked integer/float arithmetic, and immutable `Document` export.
- **Tests**:
  - `tests/test_jv.cpp`: Self-contained `jv_tests` executable importing `jv`.

If you add or rename files in `src/`, update the matching `FILE_SET` (`CXX_MODULES` or `internal_modules`) or `PRIVATE` sources list in `CMakeLists.txt`.

## Code & Language Invariants

- **Formatting & Style**: Follow `.clang-format` (`BasedOnStyle: LLVM`, `UseTab: Always`, `TabWidth: 4`, `IndentWidth: 4`, `AlignAfterOpenBracket: DontAlign`, `AlignOperands: DontAlign`).
- **Module Hygiene**: Import the C++23 standard library via `import std;` immediately after the module declaration (`module ...;` / `export module ...;`), rather than `#include`ing standard headers in a global module fragment. Reserve global module fragments strictly for non-modular third-party or platform headers if ever required, and keep implementation details in `jv::detail` partitions rather than exposing internal AST/lexer types in `jv:types`.
- **No Exceptions as Control Flow**: Return `std::expected<..., ErrorReport>` / `std::optional` and append structured `Diagnostic` entries. Always respect `limits.maxDiagnostics` and set `truncated = true` when capped.
- **Diagnostic Categories**: Use the existing category strings:
  - `Encoding / Lexical`, `Syntax`, `Declaration / Scope`, `Type`, `Evaluation / Arithmetic`, `Formatting`, `Composition (jv)`, `Limit`, `Schema`.
- **Specification Compliance (`README.md`)**:
  - Preserve **eager evaluation** across all top-level declarations, fields, lists, and imported documents (even unreferenced ones).
  - Preserve **cycle granularity**: declaration-level for top-level declarations; field-level for sibling fields inside an object; nested objects must not inherit parent object fields.
  - Keep `jv` import aliases as **non-copyable compile-time namespaces** (`NamespaceHandle`), never first-class `Value`s.
  - Enforce all resource/security controls (`Limits`, `sandboxRoot`, `allowFilesystemImports`, `validateHostNamespace`, `allocatedStringBytes_`, checked int overflow, finite float64).
  - Do not introduce implicit type coercion outside string interpolation.

## Testing Expectations

- `tests/test_jv.cpp` uses lightweight `CHECK`, `parseOk`, `expectErr`/`EXPECT_ERR`, and `ScopedTempDir` helpers with no external test framework.
- When modifying parsing, evaluation, formatting, or schema APIs, add tests covering both valid behavior and failure diagnostics (verifying diagnostic category, source location/line, and error message).
- Run `cmake --build build && ctest --test-dir build --output-on-failure` before finishing any change.
