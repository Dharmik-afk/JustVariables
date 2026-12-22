# JustVariables (`jv`)

**JustVariables (JV)** is a minimal, declarative configuration language (`v1.3.0` Draft) and a dependency-free C++23 module library (`jv::jv`) for expressing structured configuration through immutable variable declarations.

- **Language Specification**: See [SPEC.md](SPEC.md) for the complete normative v1.3.0 Draft specification, formal ABNF grammar, and error categories.
- **Coding Agents**: See [AGENTS.md](AGENTS.md) for repository layout, module invariants, and build/test workflows.

## Highlights

- **Minimal & declarative**: Five core data types (`int64`/`float64` Numbers, `String`, `Boolean`, `List`, `Object`), order-independent references, lightweight arithmetic, exact comparison and short-circuit logical operators, contextual `select` expressions with branch type unification, separate object-type/variable namespaces (allowing a variable, object type, and field to share the same name), single-pass string interpolation, and isolated `jv` namespaces—no functions, loops, `null`, or mutable state.
- **Three-layer separation**: Strictly separates core language semantics, parser/host I/O & limits, and consuming-application schema validation (see [SPEC.md](SPEC.md), Section 3).
- **Deterministic & strict**: Eager evaluation across all declarations and imports, cycle detection, deterministic `float64` formatting, and no implicit type coercion outside string interpolation.
- **Safe for untrusted configs**: Built-in resource `Limits`, string memory budgets, import sandboxing, and capped structured diagnostics (`ErrorReport`).
- **Dependency-free C++23 module**: Exported as `export module jv;` (`jv::jv`) with host-registered `ObjectSchema` validation and typed `Document` / `Object` / `Value` query APIs.

## Quick Example

```jv
project_name    = "ExampleService"
project_version = 1.2

# Host-registered read-only namespace and document import
env = jv {
  host = "deploy"
}

net = jv {
  source = "config/network.jv"
}

# Forward reference (uses base_workers declared below)
max_workers  = base_workers * 2
base_workers = 4

# String interpolation with format specifiers
build_label = "{project_name}-v{project_version:.1f}-w{max_workers:03d}"

# Typed application object
service = http_server {
  name      = project_name
  label     = build_label
  bind_addr = "{net.host}:{net.port}"
  workers   = max_workers
}
```

## Requirements

- **CMake** >= 4.5
- **Ninja**
- A **C++23 modules-capable compiler** with `import std;` support (verified with Clang 21.1.8)

## Building & Testing

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
```

`JV_BUILD_TESTS` is `ON` by default when building top-level and builds the standalone `jv_tests` CTest suite.

## Using in a CMake Project

Add the repository (e.g., via `add_subdirectory`) and link against `jv::jv`:

```cmake
target_link_libraries(your_target PRIVATE jv::jv)
```

Then import the module in C++23 code:

```cpp
import jv;
```

## Public C++ API Overview

Exported from `export module jv;` ([src/jv.cppm](https://www.google.com/search?q=src/jv.cppm) and [src/types.cppm](https://www.google.com/search?q=src/types.cppm)):

| Area | Public Types / Entry Points |
| :--- | :--- |
| **Parsing** | `jv::Parser` (fluent builder), `jv::parseString`, `jv::parseFile` (returning `std::expected<..., ErrorReport>`) |
| **Data Model** | `Document`, `Object`, `ObjectData`, `Value`, `List`, `Field`, `ImportedDocument`, `ObjectScope` |
| **Options & Schemas** | `EvalOptions`, `Limits`, `HostNamespace`, `ObjectSchema`, `FieldSpec`, `UnknownObjectPolicy` |
| **Diagnostics** | `SourceLocation`, `Diagnostic`, `ErrorReport` |

## Documentation

| File | Contents |
| :--- | :--- |
| [SPEC.md](SPEC.md) | Full JustVariables `v1.3.0` (Draft) language specification, evaluation model, security/resource limits, formal ABNF grammar, and error categories. |
| [AGENTS.md](AGENTS.md) | Contributor and coding-agent guide: exact build/test/format commands, C++23 module partition map, internal invariants, and common pitfalls. |
| [examples/README.md](examples/README.md) | Annotated `.jv` configuration examples (including `select`, scoping, same-named object types/variables, and multi-doc imports) and C++23 host usage. |
