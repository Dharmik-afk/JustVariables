# JustVariables (`jv`)

**JustVariables (`jv`)** is a minimal, declarative configuration language (`v1.3.0`) paired with a dependency-free C++23 module library (`jv::jv`) for expressing structured configuration through immutable variable declarations.

> **Status:** Implements the JustVariables `v1.3.0` specification. See [SPEC.md](SPEC.md) for the normative language definition, formal ABNF grammar, and error taxonomy.

## Why JustVariables?

- **Small, predictable core:** Five data types (`int64`/`float64` Numbers, `String`, `Boolean`, `List`, `Object`), order-independent variable references, arithmetic, exact comparisons, short-circuit logic, declarative `select` expressions, single-pass string interpolation, and isolated `jv` namespaces.
- **Configurable policy & deterministic evaluation:** Eagerly validates every declaration and import (even unreferenced ones), detects all dependency and import cycles, formats `float64` deterministically, forbids implicit type coercion outside string interpolation, and supports `PolicyMode::Permissive` (default) or `PolicyMode::Strict` for normative conformance.
- **Three-layer architecture:** Cleanly separates core language semantics, parser/host I/O and resource limits, and consuming-application object schemas ([SPEC.md, Section 3](SPEC.md#3-architecture-and-layer-separation)).
- **Built for untrusted input:** Ships with configurable resource `Limits`, string memory budgets (mitigating expansion and format-padding DoS), filesystem import sandboxing, and capped structured diagnostics (`ErrorReport`).
- **Dependency-free C++23 module:** Consumed via `import jv;` with exception-free `std::expected` error reporting, host-registered `ObjectSchema` validation, and immutable typed query objects.

### Non-Goals

JustVariables describes static configuration data, not general-purpose computation. By design, it omits functions, loops, `null` / `undefined`, mutable state, and implicit shell/environment expansion.

## Quick Example

```jv
project_name    = "ExampleService"
project_version = 1.2
id_pattern      = `\d{2,4}`          # Raw string (no escapes or interpolation)

# Host-registered read-only namespace and isolated document import
env = jv {
  host = "deploy"
}

net = jv {
  source = "config/network.jv"
}

# Forward reference (uses base_workers declared below)
max_workers  = base_workers * 2
base_workers = 4

# Declarative switch expression with static branch type unification
port = select(env.profile) {
  when "prod", "staging" => 443
  when "dev" => 8080
  else => 3000
}

# String interpolation with printf-style format specifiers
build_label = "{project_name}-v{project_version:.1f}-w{max_workers:03d}"

# Typed application object (object types and variables use separate namespaces)
service = http_server {
  name      = project_name
  label     = build_label
  bind_addr = "{net.host}:{port}"
  workers   = max_workers
  pattern   = id_pattern
}
```

## Language at a Glance

| Feature | Behavior in `jv` `v1.3.0` |
| :--- | :--- |
| **Data Types** | `Number` (`int64` and finite IEEE 754 `float64`), `String` (UTF-8 quoted `"..."` or raw `` `...` ``), `Boolean` (`true`/`false`), `List` (`[...]`, heterogeneous, zero-indexed), `Object` (`type_name { ... }`, non-empty). |
| **Scoping** | Top-level declarations are order-independent and immutable. Object fields resolve sibling fields first, then top-level declarations; nested objects never inherit parent fields. Variable, field, and object-type names use separate namespaces. |
| **Operators** | Arithmetic (`+`, `-`, `*`, `/` always `float64`, `//` floor division, `%`), string `+`, non-associative exact comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`), and short-circuit logic (`!`, `&&`, `\|\|`). |
| **`select`** | Switch (`select(target) { when ... => ... else => ... }`) and conditional (`select { when cond => ... else => ... }`) forms; default `PolicyMode::Permissive` allows omitting `else`, duplicate literal arms, `Unknown`/unresolved branches, or mixed `Object<T>` types with warnings, while `PolicyMode::Strict` enforces full normative errors. |
| **Interpolation** | Single-pass `{expr}` and `{expr:spec}` (`d`, `i`, `u`, `f`, `e`, `g`, `s` with width/precision/zero-pad) inside quoted strings; escape braces with `{{` / `}}`. |
| **Composition** | Top-level `alias = jv { source = "..." }` (file import) and `alias = jv { host = "..." }` (host-provided snapshot). Namespaces are non-copyable and isolated per document. |

For full syntax, edge cases, and formal ABNF rules, see [SPEC.md](SPEC.md).

## Requirements

- **CMake** >= 4.5
- **Ninja**
- A **C++23 modules-capable compiler** with `import std;` support (verified with Clang 21.1.8)

## Building and Running Tests

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
ctest --test-dir build --output-on-failure
```

`JV_BUILD_TESTS` is enabled (`ON`) by default when building top-level and builds the standalone `jv_tests` CTest binary (no external test framework required).

## Integrating into a CMake Project

Add the repository via `add_subdirectory` (or `FetchContent`) and link against the `jv::jv` target:

```cmake
add_subdirectory(path/to/jv)
target_link_libraries(your_target PRIVATE jv::jv)
```

Import the library module in C++23 translation units:

```cpp
import std;
import jv;

int main() {
	jv::Parser parser;
	parser.addHostNamespace("deploy").set(
		"profile", jv::Value::makeString("prod"));
	parser.registerObject("http_server")
		.require("bind_addr", jv::Value::Kind::String)
		.require("workers", jv::Value::Kind::Int)
		.allowUnknown(true);

	auto doc = parser.parseFile("project.jv");
	if (!doc) {
		std::cerr << doc.error().format() << '\n';
		return 1;
	}
	if (const auto *srv = doc->findObject("service", "http_server")) {
		std::cout << srv->stringOr("bind_addr") << " ("
				  << srv->intOr("workers") << ")\n";
	}
}
```

See [examples/README.md](examples/README.md) for annotated `.jv` configurations and complete C++23 host usage examples (parsing, host namespaces, schema registration, and diagnostic handling).

## Public C++ API Overview

Exported from `export module jv;` ([src/jv.cppm](src/jv.cppm) and [src/types.cppm](src/types.cppm)):

| Area | Public Entry Points & Types |
| :--- | :--- |
| **Parsing** | `jv::Parser` (fluent builder including `.withPolicy(...)`), `jv::parseString`, `jv::parseFile` — all return `std::expected<..., ErrorReport>` without throwing for parse/eval errors. |
| **Data Model** | `Document` (including non-fatal `warnings`/`warningsTruncated`), `Object`, `ObjectData`, `Value`, `List`, `Field`, `ImportedDocument`, `ObjectScope` |
| **Options & Schemas** | `EvalOptions`, `PolicyMode` (`Permissive` default / `Strict`), `Limits`, `HostNamespace`, `ObjectSchema`, `FieldSpec`, `UnknownObjectPolicy` |
| **Diagnostics** | `SourceLocation`, `Diagnostic`, `DiagnosticSeverity`, `ErrorReport` (including independent error/warning capping and truncation status) |

## Security and Resource Controls

When parsing untrusted `.jv` files, configure `EvalOptions` and `Limits` to enforce:

- **Import sandboxing:** Restrict `jv { source = ... }` resolution to a sandbox root directory or disable filesystem imports completely.
- **Memory & structural caps:** Enforce total evaluated string memory budgets (including format-specifier width padding), nesting depth, list/object sizes, dependency chain length, import depth, and `select` arm counts.
- **Controlled host exposure:** Register only explicit, read-only `HostNamespace` snapshots rather than raw process environment tables.
- **Bounded diagnostics:** Cap reported diagnostics per run via `Limits` to prevent log flooding on adversarial inputs.

## Documentation

| Document | Description |
| :--- | :--- |
| [SPEC.md](SPEC.md) | Normative JustVariables `v1.3.0` language specification, evaluation model, security requirements, ABNF grammar, and error categories. |
| [examples/README.md](examples/README.md) | Annotated `.jv` examples (`select`, scoping, same-named types/variables, multi-document imports) and C++23 host usage. |
| [AGENTS.md](AGENTS.md) | Repository engineering guide for AI coding agents and contributors: exact build/format/test commands, C++23 module partition map, internal invariants, and pitfalls. |

## License

Licensed under the [MIT License](LICENSE).
