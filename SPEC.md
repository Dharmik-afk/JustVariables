# JustVariables (JV) Language Specification — v1.3.0

| Property | Value |
| :--- | :--- |
| Specification Version | 1.3.0 |
| Status | Final |
| Filename Extension | `.jv` |
| Media Type (Provisional) | `application/jv` (unregistered) |
| Character Encoding | UTF-8 |
| Formal Grammar | ABNF (RFC 5234, RFC 7405) |

## 1. Introduction

JustVariables (JV) is a minimal, declarative configuration language for expressing structured data through immutable variable declarations.

JV provides typed values, structured objects, order-independent variable references, lightweight arithmetic, comparison and logical operators, declarative `select` expressions, string interpolation, and modular composition through isolated namespaces. JV describes static configuration data, not general-purpose computation; it omits functions, loops, null values, and mutable state.

### 1.1 Design Objectives

- **Domain-agnostic core**: The language defines syntax, five general-purpose data types, and deterministic evaluation. Domain schemas, filesystem conventions, and environment data belong to parsers and consuming applications.
- **Unambiguous semantics**: Strict typing, explicit scopes, and eager evaluation eliminate silent coercion and order-dependent behavior.
- **Compact grammar**: Small enough to implement cleanly in a standalone parser without external runtime dependencies.

### 1.2 Conformance Conventions

The key words MUST, MUST NOT, REQUIRED, SHOULD, SHOULD NOT, and MAY in this document are to be interpreted as described in RFC 2119.

## 2. File Format and Encoding

### 2.1 Filename Extension and Media Type

- JV files SHOULD use the filename extension `.jv`.
- When transmitted over network protocols, JV documents MAY be identified with the provisional, unregistered media type `application/jv` (UTF-8 encoded text; no required parameters; no binary magic header).
- The filename extension does not alter language syntax or semantics.

### 2.2 Character Encoding and Byte Order Mark

A JV document MUST be a well-formed UTF-8 byte sequence encoding valid Unicode scalar values (`U+0000`–`U+D7FF` and `U+E000`–`U+10FFFF`).

- Parsers MUST reject invalid UTF-8 byte sequences, overlong encodings, and encoded UTF-16 surrogate code points (`U+D800`–`U+DFFF`).
- Documents SHOULD NOT begin with a UTF-8 Byte Order Mark (`U+FEFF`, bytes `0xEF 0xBB 0xBF`). Generators MUST NOT emit a BOM.
- For interoperability, parsers MUST strip a single leading UTF-8 BOM at byte offset 0 before lexical analysis. A `U+FEFF` character appearing elsewhere in the document is treated as an ordinary character (invalid outside strings and comments).

### 2.3 Line Endings

- A line break is either LF (`U+000A`) or CRLF (`U+000D U+000A`).
- Parsers MUST normalize CRLF to LF prior to or during lexical analysis.
- A bare CR (`U+000D`) not immediately followed by LF MUST be rejected as a lexical error.

### 2.4 Control Characters

Control characters in the ranges `U+0000`–`U+0008`, `U+000A`–`U+001F`, and `U+007F` MUST NOT appear unescaped inside comments or string literals (except LF/CRLF terminating a comment). Horizontal tab (`U+0009`) is permitted in whitespace, comments, and string literals.

## 3. Architecture and Layer Separation

JV separates responsibilities across three distinct layers:

1. **Language Layer (This Specification)**: Defines lexical rules, grammar, the five core data types, scoping, expression evaluation, interpolation, and namespace isolation. Under the normative `Strict` policy (`PolicyMode::Strict`), every conforming parser MUST agree on whether a document is valid and on the evaluated values it produces.
2. **Implementation / Parser Layer**: Handles host I/O, document loading for `jv { source = ... }`, registration of read-only namespaces for `jv { host = ... }`, configurable resource limits, policy modes (`PolicyMode::Permissive` by default in the C++23 library, with opt-in `PolicyMode::Strict` for normative conformance), and diagnostic formatting.
3. **Consuming Application Layer**: Defines recognized application object types (e.g., `server`, `executable`, `pipeline`), required and optional fields, field type constraints, string interpretation (paths, URLs, durations, patterns), and domain-specific validation.

An unrecognized application object type is an application-layer validation error, not a JV syntax or evaluation error.

## 4. Lexical Structure

JV is case-sensitive throughout.

### 4.1 Whitespace and Newlines

- Horizontal whitespace consists solely of ASCII space (`U+0020`) and horizontal tab (`U+0009`). It separates adjacent tokens and is otherwise insignificant.
- Newlines (LF) are significant statement terminators:
  - Each top-level declaration MUST occupy its own logical line. Multiple top-level declarations on the same logical line are a syntax error.
  - Each object field declaration inside `{ ... }` MUST occupy its own logical line. Multiple field declarations on the same logical line are a syntax error.
  - Each `when` and `else` arm inside a `select` body MUST occupy its own logical line. Multiple `select` arms on the same logical line are a syntax error.
  - Inside list brackets `[ ... ]`, parentheses `( ... )` (including `select( ... )` target parentheses), and after `,` between switch patterns in `when p1, p2 => ...`, newlines (and trailing comments preceding them) behave as horizontal whitespace between expression tokens, except within nested `{ ... }` object or `select` bodies where fields and arms still require newline separation.
- JV has no explicit line-continuation token. Multiline expressions outside lists or parentheses MUST be enclosed in parentheses `( ... )`.

```jv
# Invalid: two declarations on one line
a = 1 b = 2

# Invalid: newline ends declaration before '+'
sum = 1
  + 2

# Valid
a = 1
b = 2
sum = (1
  + 2)
```

### 4.2 Comments

A comment begins with `#` (`U+0023`) outside a string literal and extends to the end of the physical line (or end of file). Comments have no semantic effect. Inside string literals, `#` is ordinary character data.

### 4.3 Identifiers

An identifier names a declaration, object type, object field, or variable reference.

- Identifiers MUST begin with an ASCII letter (`A`–`Z`, `a`–`z`) or underscore (`_`).
- Subsequent characters MUST be ASCII letters, ASCII digits (`0`–`9`), or underscores (`_`).
- Identifiers MUST be at least 1 character in length. Implementations MUST support identifiers of at least 256 ASCII characters.

### 4.4 Reserved Keywords

Only two identifiers are globally reserved keywords in v1.3.0:

| Keyword | Meaning |
| :--- | :--- |
| `true` | Boolean literal `true` |
| `false` | Boolean literal `false` |

Reserved keywords MUST NOT be used as declaration identifiers, field identifiers, or object type identifiers.

The following identifiers are contextual keywords:

- `jv` is reserved exclusively in object-type position for top-level declarations (`alias = jv { ... }`) and MUST NOT be used as an object type identifier anywhere else. It remains a valid variable or field identifier.
- `select` is reserved in primary-expression / object-type position when followed by `(` or `{` (`select(expr) { ... }` or `select { ... }`) and MUST NOT be used as an object type identifier (`ObjectSchema` or object literal). It remains a valid variable or field identifier.
- `when` and `else` are contextual exclusively at arm-head position inside `select { ... }` and remain valid variable, field, and object type identifiers everywhere else.

Words such as `if`, `for`, `import`, `source`, `host`, and `type` are ordinary identifiers.

## 5. Data Model and Literals

JV defines five value types: **Number**, **String**, **Boolean**, **List**, and **Object**.

There is no `null` or `undefined` value. Implicit conversion between types MUST NOT occur outside explicit string interpolation (Section 9).

### 5.1 Number

JV represents Number values internally using two exact numeric subtypes determined by literal syntax and operator rules:

- **Integer (`int64`)**: Signed 64-bit two's-complement integer in the range $[-2^{63}, 2^{63}-1]$ (`-9223372036854775808` through `9223372036854775807`).
- **Float (`float64`)**: Finite IEEE 754 binary64 (double-precision) floating-point number.

**Literal Classification and Rules**:

- A numeric literal containing no decimal point (`.`) and no exponent (`e` or `E`) produces an `int64`.
- A numeric literal containing a decimal point (`.`) or an exponent (`e` or `E`) produces a `float64`.

```jv
count   = 42        # int64
offset  = -10       # int64
zero    = 0         # int64

ratio   = 3.14      # float64
whole   = 1.0       # float64
tiny    = 1.5e-10   # float64
scaled  = 2e4       # float64
```

- Leading zeros are forbidden except for the single digit `0` (`007` and `01.5` are lexical errors).
- A decimal point MUST have at least one ASCII digit on both sides (`.5` and `5.` are lexical errors).
- Digit separators (`1_000`) and non-decimal bases (`0x1F`, `0b10`) are not supported.
- Signs (`+`, `-`) are unary operators, not part of the literal token. However, when a single unary `-` is directly applied to the integer literal `9223372036854775808` (with optional permitted whitespace between `-` and the literal), parsers MUST produce the minimum `int64` value (`-9223372036854775808`) without reporting intermediate positive-literal overflow. Any other form—including parenthesized `-(9223372036854775808)` or double-negated `--9223372036854775808`—MUST be rejected as an `int64` overflow error.
- Integer literals outside `int64` bounds and floating-point literals that overflow to Infinity or evaluate to NaN MUST be rejected as errors.

### 5.2 String

Strings are immutable, explicitly sized sequences of valid UTF-8 Unicode scalar values (compatible with C++ `std::u8string` and equivalent UTF-8 byte buffers).

- Any valid Unicode scalar value (`U+0000`–`U+D7FF`, `U+E000`–`U+10FFFF`) is valid in a decoded string, including multi-byte UTF-8 characters and embedded NUL (`U+0000`).
- This specification imposes no fixed maximum byte length on strings (subject to implementation resource limits, Section 11).

JV provides two string literal forms, both evaluating to the String type:

- **Quoted String Literals (`"..."`)**:
  - Delimited by double quotation marks (`"`, `U+0022`) on a single physical line.
  - Support escape sequences (listed below) and string interpolation (Section 9).
- **Raw String Literals (`` `...` ``)**:
  - Delimited by backticks (`` ` ``, `U+0060`) on a single physical line.
  - Perform no escape sequence processing (`\` is ordinary character data) and no string interpolation (`{` and `}` are ordinary character data).
  - Raw string literals MUST NOT contain backticks (`` ` ``) or forbidden control characters (Section 2.4); horizontal tab (`U+0009`) is permitted. Strings requiring a literal backtick or escaped control characters use quoted string literals.

```jv
pattern  = `\d{2,4}`
template = `/users/{id}`
```

**Escape Sequences (Quoted String Literals Only)**:

| Escape | Meaning | Unicode Scalar Value |
| :--- | :--- | :--- |
| `\n` | Line feed | `U+000A` |
| `\t` | Horizontal tab | `U+0009` |
| `\r` | Carriage return | `U+000D` |
| `\0` | NUL | `U+0000` |
| `\"` | Double quotation mark | `U+0022` |
| `\\` | Backslash | `U+005C` |
| `\uXXXX` | 4-hex-digit scalar value | `U+0000`–`U+FFFF` (excluding surrogates) |
| `\UXXXXXXXX` | 8-hex-digit scalar value | `U+0000`–`U+10FFFF` (excluding surrogates) |

- Hexadecimal digits in `\u` and `\U` MAY be uppercase or lowercase (`0`–`9`, `A`–`F`, `a`–`f`).
- Escapes encoding UTF-16 surrogates (`U+D800`–`U+DFFF`) or values greater than `U+10FFFF` MUST be rejected as lexical errors.
- Any unrecognized escape sequence MUST be rejected as a lexical error.

### 5.3 Boolean

Boolean literals are `true` and `false`. Boolean values support logical negation (`!`), short-circuit logical operators (`&&`, `||`), and equality comparisons (`==`, `!=`, and `select(target)` matching). Arithmetic operators and ordering comparisons (`<`, `<=`, `>`, `>=`) are not defined on Boolean values.

### 5.4 List

Lists are ordered, zero-indexed, heterogeneous collections enclosed in `[` and `]`, with elements separated by `,`.

```jv
empty   = []
sources = [ "main.cpp", "parser.cpp", ]
mixed   = [ 1, "two", true, [3, 4] ]
```

- Empty lists (`[]`) are valid.
- A single trailing comma after the last element is permitted.
- Elements are accessed via zero-based bracket indexing on an identifier-rooted reference (`sources[0]`, `matrix[0][1]`).
- The index expression MUST evaluate to an `int64` satisfying `0 <= index < length`. A `float64` index (e.g., `1.0`), a non-numeric index, a negative index, or an out-of-bounds index (including any index into `[]`) MUST produce an evaluation error.
- Lists do not support `+`, `*`, or any arithmetic operators.

### 5.5 Object

Objects are typed collections of named fields enclosed in `{` and `}`.

```jv
service = http_server {
  host = "127.0.0.1"
  port = 8080
  routes = [
    route {
      path = "/health"
      method = "GET"
    }
  ]
}
```

- An object MUST contain at least one field declaration. Empty objects (`http_server {}`) MUST be rejected as syntax errors.
- Field identifiers MUST be unique within the same object body.
- Object type identifiers occupy a separate namespace from variable and field identifiers; an object type MAY share the same spelling as a variable or field (`config = config { enabled = true }`).
- Anonymous objects MAY appear anywhere an expression is permitted (such as list elements or object field values).
- Fields are accessed using `.` on an identifier-rooted reference (`service.port`, `service.routes[0].path`). Accessing a field on a non-object value or accessing an undeclared field MUST produce an evaluation error.

## 6. Declarations, Scope, and References

### 6.1 Top-Level Declarations

A JV document consists of one or more top-level declarations of the form `identifier = value`.

- An empty document or a document containing only whitespace and comments MUST be rejected.
- Top-level identifiers MUST be unique within a document.
- All declarations are immutable. Reassignment and mutation are not supported.

### 6.2 Forward and Undefined References

Top-level declarations are registered across the entire document before expression evaluation. Declarations MAY reference top-level identifiers declared later in the same document.

```jv
worker_count = parallel_jobs * 2
parallel_jobs = 8
```

Referencing an identifier that does not exist in any visible scope MUST produce an undefined-reference error.

### 6.3 Object Field Scope

Inside an object body, identifier resolution for a field declaration `F = expression` searches scopes in the following strict order:

1. Sibling fields declared within the same object body, excluding `F` itself.
2. Top-level declarations in the current document.

```jv
optimization = 2
version = 1

app = executable {
  name = "compiler"
  version = 2
  # Resolves 'optimization' to top-level optimization (2)
  optimization = optimization
  # Resolves 'name' and 'version' to sibling fields ("compiler", 2)
  tag = "{name}-v{version}"
}
```

- If `F` appears on the right-hand side of `F = expression` and no top-level declaration named `F` exists, an undefined-reference error MUST be reported.
- Nested object bodies create their own field scope and MUST NOT inherit fields from enclosing parent objects; fallback proceeds directly from the nested object's sibling fields to top-level document declarations.

### 6.4 Circular Dependencies

Direct or indirect circular dependencies MUST be detected and reported as evaluation errors.

**Dependency Granularity**:

- **Top-level declarations**: Dependency tracking operates at top-level declaration granularity. Accessing any field or list element of a top-level declaration `D` (e.g., `D.a` or `D[0]`) depends on `D` as a whole. Consequently, `x = obj.a` together with `obj = t { a = 1, b = x }` is a circular dependency (`x -> obj -> x`) and MUST be rejected, as is a nested object referencing its own enclosing top-level declaration.
- **Object sibling fields**: Within a single object body, dependency tracking operates at field granularity, allowing sibling fields to reference one another in any order provided no cycle exists among them.

Cycle detection MUST span:

- Top-level self-references (`x = x + 1`) and mutual top-level cycles (`a = b`, `b = a`).
- Sibling field cycles (`a = b`, `b = a`) and object-to-global cycles (`x = obj.a`, `obj = t { a = x }`).
- Dependencies through arithmetic, interpolation, lists, list indices, field accesses, and `jv` imports.

### 6.5 Document Scope Isolation

Each JV document has an independent top-level scope. Declarations in an imported document never enter the importing document's top-level scope, and an imported document never inherits declarations from its importer.

## 7. Composition and External Namespaces (`jv`)

JV provides a single built-in top-level composition construct using the contextual object type `jv`:

```jv
alias = jv {
  source = "config/network.jv"
}
```

or:

```jv
alias = jv {
  host = "env"
}
```

### 7.1 Structural Rules

- A `jv` construct is permitted only as the direct right-hand side of a top-level declaration. Using `jv { ... }` inside a list, object field, parenthesized expression, or anonymous expression MUST be rejected as a syntax error.
- A `jv` block MUST contain exactly one field, whose name MUST be either `source` or `host`.
- Specifying both `source` and `host`, specifying neither, duplicating a field, or specifying any other field name MUST be rejected as an error.
- Consistent with Section 6.3, the expression on the right-hand side of `source = expr` or `host = expr` is evaluated in the containing document's top-level scope (so a top-level variable named `source` or `host` may be referenced normally).
- A `jv` declaration MUST NOT reference its own alias while evaluating its `source` or `host` expression.

### 7.2 Document Imports (`source`)

- The `source` expression MUST evaluate to a non-empty String. Any other type or an empty string (`""`) MUST produce an import error.
- The implementation's document loader resolves the source string to another JV document, parses and eagerly evaluates it in its own isolated scope, and exposes its top-level declarations through `alias`.
- **Filesystem resolution baseline**: When loading from a filesystem, relative source paths SHOULD resolve relative to the directory containing the importing document (not the host process working directory), with no implicit shell expansion (`~` or `$VAR`). Implementations MAY provide virtual or sandboxed resolvers.
- **Deduplication**: Repeated imports of the same underlying document SHOULD share a single loaded and evaluated instance rather than re-parsing it.
- **Circular imports**: Direct or indirect circular document dependencies (including cycles routed through dynamic `source` expressions) MUST be detected and rejected.

### 7.3 Host-Provided Namespaces (`host`)

- The `host` expression MUST evaluate to a non-empty String identifying a read-only namespace registered with the parser by the consuming application prior to evaluation.
- If no host namespace is registered under that name, or if an accessed member does not exist in that namespace, the implementation MUST report an error.
- Every value exposed through a host namespace MUST conform to JV's five core data types (Section 5) and all value validity rules (valid UTF-8 strings, finite `float64`, valid ASCII member identifiers, non-empty objects).
- Host namespaces SHOULD be immutable frozen snapshots for the duration of an evaluation run so repeated reads of the same member always yield identical values.

### 7.4 Non-Copyable Namespace Semantics

An alias bound by a `jv` declaration is a compile-time read-only namespace, not a first-class value:

- Accessing members uses `.` (`alias.setting`, `alias.nested.value`, `alias.items[0]`).
- The internal `source` or `host` field of the `jv` declaration is not exposed on `alias` (unless the imported document or host namespace independently defines a member with that name).
- Assigning a namespace to another declaration (`copy = alias`), placing a namespace in a list (`items = [alias]`), assigning a namespace to an object field (`obj = t { ns = alias }`), or interpolating a namespace (`"{alias}"`) MUST be rejected as an error.
- A namespace identifier MAY appear only as the root of a member access chain that resolves to a concrete JV value (Number, String, Boolean, List, or Object).

## 8. Expressions and Operators

### 8.1 Identifier-Rooted Postfix Access

Postfix operators `.` (member access) and `[]` (list indexing) MUST be applied only to identifier-rooted reference chains (`a.b[0].c`).

- Applying `.` or `[]` to literals, list expressions, object expressions, or parenthesized expressions (such as `[1, 2][0]`, `(obj).field`, or `item { x = 1 }.x`) MUST be rejected as a syntax error.
- Whitespace MUST NOT appear immediately before `.`, immediately after `.`, or immediately before `[` in a reference chain (`a . b` and `a [0]` are syntax errors). Whitespace and newlines are permitted inside `[ ... ]`.

### 8.2 Arithmetic Operators

| Operator | Operation | Operand Types | Result Type |
| :--- | :--- | :--- | :--- |
| `+` | Addition | Number, Number | `int64` if both `int64`; else `float64` |
| `-` | Subtraction | Number, Number | `int64` if both `int64`; else `float64` |
| `*` | Multiplication | Number, Number | `int64` if both `int64`; else `float64` |
| `/` | True division | Number, Number | Always `float64` |
| `//` | Floor division | Number, Number | `int64` if both `int64`; else `float64` |
| `%` | Modulo | Number, Number | `int64` if both `int64`; else `float64` |
| `+` (unary) | Identity | Number | Same as operand |
| `-` (unary) | Negation | Number | Same as operand |

- **Promotion**: Combining an `int64` and a `float64` converts the `int64` operand to `float64` before evaluation.
- **True division (`/`)**: Converts both operands to `float64` and performs IEEE 754 division (`5 / 2 -> 2.5`; `4 / 2 -> 2.0`).
- **Floor division (`//`)**: Rounds the quotient toward $-\infty$ (`5 // 2 -> 2`; `-7 // 2 -> -4`). For `float64` operands, computes IEEE 754 `floor(a / b)`.
- **Modulo (`%`)**:
  - For `int64` operands, satisfies the exact identity `a == (a // b) * b + (a % b)`, where the result has the same sign as the divisor `b` (or is `0`): `-7 % 3 -> 2`; `7 % -3 -> -2`.
  - For `float64` operands, computes the floored remainder `r = a - floor(a / b) * b` in IEEE 754 `float64` (preserving the sign of `b` when non-zero; floating-point rounding may cause `a == (a // b) * b + (a % b)` not to hold bit-for-bit).
- **Error conditions**: Division, floor division, or modulo by `0` or `0.0`; signed 64-bit `int64` overflow (including unary `-` on `-9223372036854775808` and `-9223372036854775808 // -1`); `int64` $\to$ `float64` promotion outside $[-2^{53}, 2^{53}]$ that loses precision in IEEE 754 `float64` (under normative `Strict` conformance; under `Permissive` policy—the C++23 library default—implementations MAY emit an `Evaluation / Arithmetic` warning and apply IEEE 754 rounding); and non-finite `float64` results (`+Inf`, `-Inf`, `NaN`) MUST produce evaluation errors. Zero-divisor checks take precedence over conversion precision checks.

### 8.3 String Concatenation

When both operands of binary `+` are String, `+` concatenates their UTF-8 sequences. Mixing String with any other type in `+` MUST produce a type error.

### 8.4 Comparison Operators

JV provides six non-associative binary comparison operators returning Boolean:

- **Equality (`==`, `!=`)**: Defined strictly on same-category scalar values: `Number` with `Number` (`int64` and finite `float64`), `String` with `String`, and `Boolean` with `Boolean`. Comparing `List`, `Object`, `Namespace`, or mismatched scalar categories (e.g., `1 == "1"`, `1 == true`, `"true" == true`) MUST produce a `Type` error.
- **Ordering (`<`, `<=`, `>`, `>=`)**: Defined strictly on `Number` operands (`int64` and finite `float64`). Applying ordering comparisons to `String`, `Boolean`, `List`, `Object`, or `Namespace` MUST produce a `Type` error.
- **Exact Numeric Comparison**: Comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`) and `select(target)` matching between `int64` and finite `float64` MUST perform exact mathematical comparison—preserving transitivity above $2^{53}$ (e.g., `9007199254740993 == 9007199254740992.0` is `false`; `9223372036854775807 < 9223372036854775808.0` is `true`) and treating `-0.0 == 0` as `true`.
- **Non-Associative**: Chained comparisons (`0 <= x < 10`, `a == b == c`) MUST be rejected as syntax errors.

### 8.5 Logical Operators

- **Unary `!`**: Requires a Boolean operand and produces its Boolean negation.
- **Logical `&&` and `||`**: Require Boolean operands and evaluate left-to-right with short-circuiting:
  - `false && rhs` evaluates to `false` without evaluating `rhs` at runtime.
  - `true || rhs` evaluates to `true` without evaluating `rhs` at runtime.
  - Both operands MUST still pass Phase 1 static type and dependency checks (Section 10.1).

### 8.6 `select` Expressions

JV provides a declarative `select` expression in two contextual forms:

```jv
# Switch form
port = select(env) {
  when "prod", "staging" => 443
  when "dev" => 8080
  else => 3000
}

# Conditional form
workers = select {
  when cpu_count > 8 => 16
  when cpu_count > 2 => cpu_count * 2
  else => 2
}
```

- **Mandatory `when` and `else`**: Every `select` expression MUST contain at least one `when` arm and, under normative `Strict` conformance, MUST end with a single `else => expression` arm. Under `Permissive` policy (the C++23 library default), implementations MAY allow omitting `else` (emitting a `Syntax` warning) and report an `Evaluation / Arithmetic` error at runtime if no `when` arm matches.
- **Duplicate Literal `when` Arms**: Under normative `Strict` conformance, duplicate literal `when` arms—including duplicate switch patterns (checked via exact scalar equality, e.g., `1` and `1.0`, `0` and `-0.0`, `"a"` and `` `a` ``) and duplicate boolean literal conditions in conditional `select` (`when true`, `when false`)—MUST be rejected as `Syntax` errors. Under `Permissive` policy, implementations MAY allow them with a `Syntax` warning, matching top-to-bottom (first match wins).
- **Transparent Scoping**: `select` does not introduce an object scope; target, pattern, condition, and result expressions all resolve in the immediately enclosing scope (sibling fields of an enclosing object first, then top-level declarations).
- **Single-Type Unification**: All `when` and `else` branch result expressions MUST unify to a single statically known type across the lattice (`Int`, `Float`, `Numeric`, `String`, `Bool`, `List`, `Object<T>`, `Unknown`):
  - Under normative `Strict` conformance, no branch MAY have static type `Unknown`, and the final unified result MUST NOT remain ambiguous `Numeric` (unless another branch is `float64`, which resolves the result unambiguously to `float64`). Under `Permissive` policy, implementations MAY emit a `Type` warning and defer type verification to runtime evaluation of the winning branch.
  - Mixing `int64` and `float64` across branches unifies to `float64` and promotes any winning `int64` branch value to `float64` (e.g., `2` becomes `2.0`), rejecting precision-losing `int64` $\to$ `float64` conversions under `Strict` conformance (or warning with IEEE 754 rounding under `Permissive` policy).
  - `Object` branches MUST share the exact same object type identifier (`Object<T>`) under `Strict` conformance. Under `Permissive` policy, implementations MAY unify mixed `Object<T>` branches to `Object` at the Language Layer with a `Type` warning (intersecting and unifying shared fields recursively, degrading incompatible fields to `Unknown`) while letting the Consuming Application Layer validate the winning object.
  - Returning a `jv` namespace from any branch is always a `Composition (jv)` error.
- **Switch Matching**: In `select(target) { ... }`, `target` and every `when` pattern MUST be same-category scalar values (`Number`, `String`, or `Boolean`) using exact scalar equality (`==`). Comma-separated patterns in a `when` arm match left-to-right if any pattern equals `target`.
- **Conditional Matching**: In `select { ... }`, each `when` condition MUST evaluate to Boolean and arms are tested top-to-bottom until the first `true` condition.

### 8.7 Precedence and Associativity

From highest precedence to lowest:

| Precedence | Operators | Associativity | Notes |
| :--- | :--- | :--- | :--- |
| 1 | `.`, `[]` | Left-to-right | Identifier-rooted references only |
| 2 | Unary `+`, `-`, `!` | Right-to-left | Chainable; no `--` token (`5--3` is `5 - (-3)`) |
| 3 | `*`, `/`, `//`, `%` | Left-to-right | Multiplicative |
| 4 | Binary `+`, `-` | Left-to-right | Additive / string concatenation |
| 5 | `==`, `!=`, `<`, `<=`, `>`, `>=` | Non-associative | Chaining is a syntax error |
| 6 | `&&` | Left-to-right | Short-circuit logical AND |
| 7 | `||` | Left-to-right | Short-circuit logical OR |

Parentheses `( ... )` override precedence for value expressions.

## 9. String Interpolation and Formatting

Double-quoted string literals support embedded expression evaluation via `{expression}` and `{expression:format_spec}`. Raw string literals (`` `...` ``) do not support interpolation.

### 9.1 Single-Pass Interpolation Scanning

To prevent escape sequences from colliding with interpolation syntax, quoted string literals are scanned in a single left-to-right pass from the opening `"` to the unescaped closing `"`:

- **Literal text segments (outside `{...}`)**:
  - All escape sequences from Section 5.2 are decoded directly into literal UTF-8 characters. An escaped brace such as `\u007B` or `\u007D` emits a literal `{` or `}` and MUST NOT start or terminate an interpolation item.
  - `{{` emits a literal `{`, and `}}` emits a literal `}`.
  - An unmatched `}` outside an interpolation item MUST produce a syntax error.
- **Interpolation items (`{...}`)**:
  - A single unescaped `{` begins an interpolation item terminated by its matching top-level unescaped `}` (ignoring braces inside inner string literals). An unclosed `{` MUST produce a syntax error.
  - Inside an interpolation item, optional horizontal whitespace (`ws`) is permitted before and after `expression`.
  - An optional `:` at nesting depth 0 (outside `(...)`, `[...]`, and inner string literals) splits `expression` from `format_spec`. No whitespace is permitted inside `format_spec`.
  - `expression` is parsed according to Section 8 (single-line expression).
  - **Inner string literals**: String literals written inside an interpolation expression are delimited by `\" ... \"` (representing escaped quotes within the enclosing quoted string). Inside an inner string literal, standard escape sequences (`\n`, `\t`, `\r`, `\0`, `\\`, `\uXXXX`, `\UXXXXXXXX`) are decoded directly into the inner string value; inner string literals are plain strings and MUST NOT be recursively interpolated. Escaping a quote inside an inner string literal is not supported, and raw string literals (`` `...` ``) are not permitted inside interpolation expressions.

```jv
dir  = "build"
name = "app"
full = "{dir + \"/\" + name}"       # "build/app"
wrap = "{{{name}}}"                 # "{app}"
lit  = "\u007Bname\u007D"           # "{name}" (no interpolation)
```

### 9.2 Default Type Stringification

When no `format_spec` is present:

| Type | Output |
| :--- | :--- |
| `int64` | Base-10 signed decimal integer (`42 -> "42"`, `-7 -> "-7"`) |
| `float64` | Deterministic shortest round-trip decimal representation (see rules below) |
| `Boolean` | `"true"` or `"false"` |
| `String` | Unchanged UTF-8 sequence |
| `List`, `Object`, `Namespace` | Evaluation error |

**Deterministic `float64` Default Formatting**:

To guarantee identical output across all conforming implementations:

- `-0.0` MUST normalize to `"0.0"`.
- Let `d` be the shortest decimal significand that rounds back to the exact IEEE 754 `float64` value under round-half-to-even, and let `e` be its base-10 exponent in normalized scientific form ($1 \le |m| < 10$, $\text{value} = m \times 10^e$).
- If the value is `0.0`, emit `"0.0"`.
- If `-4 <= e <= 15`, format in fixed decimal notation, appending `".0"` if the result would otherwise have no decimal point (e.g., `1.0 -> "1.0"`, `100.0 -> "100.0"`, `0.0001 -> "0.0001"`).
- Otherwise (`e < -4` or `e >= 16`), format in scientific notation using lowercase `e`, an explicit `+` or `-` exponent sign, and at least two exponent digits (e.g., `1e-05`, `1e+16`, `1.5e-10`).

### 9.3 Format Specifiers

```abnf
format-spec = [ "0" ] [ width ] [ "." precision ] format-type
width       = 1*DIGIT
precision   = 1*DIGIT
format-type = %s"d" / %s"i" / %s"u" / %s"f" / %s"e" / %s"g" / %s"s"
```

| Specifier | Accepted Type | Output & Alignment |
| :--- | :--- | :--- |
| `d`, `i` | `int64` only | Signed base-10 integer; right-aligned |
| `u` | `int64 >= 0` only | Unsigned base-10 integer; right-aligned |
| `f` | `int64` or `float64` | Fixed-point decimal (default precision: `6`); right-aligned |
| `e` | `int64` or `float64` | Scientific notation with lowercase `e`, explicit `+`/`-` sign, and at least 2 exponent digits (default precision: `6`); right-aligned |
| `g` | `int64` or `float64` | General notation (default precision: `6`); right-aligned |
| `s` | `String` only | UTF-8 string; left-aligned |

**Format Rules**:

- `width` is a minimum field width measured in Unicode scalar values. Values wider than `width` MUST NOT be truncated. Output produced by width padding is subject to the implementation's string memory budget (Section 11).
- Without a leading `0`, padding uses ASCII space (`U+0020`).
- Leading `0` padding is valid only for numeric specifiers (`d`, `i`, `u`, `f`, `e`, `g`). When zero-padding a negative number, the `-` sign precedes the zero padding (e.g., `{-5:04d}` produces `"-005"`).
- Precision (`.N`) is valid only for `f`, `e`, and `g`.
- Floating-point rounding for `f`, `e`, and `g` MUST use IEEE 754 round-half-to-even. Negative zero (`-0.0`) MUST normalize to positive zero (`0.0`) prior to formatting.
- For `g`: precision specifies the number of significant digits (precision `0` is treated as `1`). Let `exp` be the base-10 exponent of the rounded value in scientific form. If `-4 <= exp < precision`, format in fixed notation with `precision - 1 - exp` fractional digits; otherwise format in `e` notation with `precision - 1` fractional digits. In both cases, trailing fractional zeros and any resulting trailing decimal point MUST be stripped.
- Passing a `float64` to `d`/`i`/`u`, a negative `int64` to `u`, a `Boolean`/`List`/`Object`/`Namespace` to any specifier, or specifying leading `0` or `.N` with `s` MUST produce an evaluation error.
- Dynamic/nested format specifiers and conversion flags (`!r`, `!s`) are not supported and MUST be rejected.

## 10. Evaluation Model and Diagnostics

### 10.1 Eager Validation, Two-Phase Checking & Short-Circuit Evaluation

Implementations MUST eagerly validate and evaluate every top-level declaration, object field, list element, and `jv` declaration across every loaded document, regardless of whether a declaration is referenced elsewhere.

For example, `unused = 1 / 0` or an unreferenced `bad = jv { source = "missing.jv" }` MUST always produce an error.

Expressions containing `select`, `&&`, and `||` follow a two-phase evaluation model:

1. **Phase 1 (Static Check across all branches and operands)**: Resolve all identifiers in enclosing scopes, register dependency edges for cycle detection (catching circular dependencies even inside untaken arms), validate scalar/boolean/arithmetic operand types, validate format-specifier types, validate switch target/pattern type compatibility, and unify all `select` branch result types.
2. **Phase 2 (Short-Circuit Runtime Evaluation)**: Evaluate only the switch target (if present), tested `when` patterns/conditions top-to-bottom, and the single winning result branch (or `else`), promoting a winning `int64` to `float64` when the unified `select` type is `float64`. Similarly, `&&` and `||` evaluate their right-hand operand only when not short-circuited by the left-hand operand.

### 10.2 Conceptual Processing Pipeline

1. **Decode & Validate UTF-8**: Strip optional leading BOM, validate UTF-8, and normalize CRLF to LF.
2. **Lex & Parse**: Produce syntax trees enforcing newline separation, non-empty objects and `select` bodies, top-level-only `jv` blocks, non-associative comparisons, and identifier-rooted postfix access.
3. **Register Declarations**: Register all top-level identifiers in the document's symbol table and reject duplicates.
4. **Two-Phase Demand-Driven Memoized Evaluation with Cycle Detection**: Perform Phase 1 static checking and Phase 2 memoized evaluation on demand when referenced, tracking active evaluation stacks across top-level declarations, sibling fields, and imported documents. Whenever a `jv` declaration is evaluated, its `source` or `host` expression is evaluated first in the containing document's top-level scope; for `source`, the target document is loaded (or retrieved from the deduplication cache), parsed, registered, and evaluated before returning its namespace binding. Any attempt to enter a declaration, sibling field, or document already on an active stack MUST immediately report a circular-dependency or circular-import error.
5. **Eager Validation Sweep**: Iterate through every top-level declaration in the root document (and every loaded document) and trigger evaluation for any declaration not yet evaluated, guaranteeing full static and runtime validation of all expressions, interpolations, `jv` bindings, and type/range checks.

### 10.3 Diagnostics

- Diagnostics SHOULD report severity (`Error`, `Warning`, `Info`), document identifier/path, 1-based line number, and 1-based column number whenever available.
- Implementations MUST NOT silently ignore lexical, syntactic, import, or evaluation errors.
- Implementations SHOULD cap reported error diagnostics and non-fatal warning diagnostics independently per run (recommended default: `5` diagnostics each, configurable by the host), so warnings do not suppress fatal errors. When the error cap is exceeded, processing stops and the line `Further errors suppressed.` is appended.

## 11. Implementation Limits and Security Considerations

### 11.1 Resource Limits

Consistent with RFC 8259, implementations MAY enforce limits on document size, nesting depth, string size, collection sizes, dependency depth, and import depth to protect against excessive memory or CPU consumption.

- When a limit is exceeded, the implementation MUST report a limit error rather than silently truncating data.
- For cross-implementation portability, conforming implementations SHOULD support at least the following default capacities (and SHOULD allow host applications to configure them):

| Resource | Recommended Minimum Default |
| :--- | :--- |
| Identifier length | 256 ASCII characters |
| Nesting depth (lists, objects, parentheses) | 64 levels |
| Reference dependency chain length | 1,000 steps |
| Active import nesting depth | 64 levels |
| Elements per list | 65,536 elements |
| Fields per object | 4,096 fields |
| `when` arms per `select` (`max_select_arms`) | 4,096 arms |

### 11.2 Security Considerations

When processing untrusted `.jv` documents, implementations and host applications SHOULD enforce the following safeguards:

- **Import sandboxing**: Unrestricted `jv { source = ... }` expressions can traverse directories (`../../etc/passwd`) or trigger unintended filesystem access. Parsers accepting untrusted input SHOULD restrict imports to an allowed root directory or disable filesystem imports entirely.
- **String-expansion DoS ("billion laughs" and format padding)**: Chained string concatenation or interpolation (e.g., `b = a + a`, `c = b + b`, ...) or extreme format widths (e.g., `"{1:999999999d}"`) can allocate excessive memory from a tiny input document. Implementations SHOULD enforce a configurable total decoded/evaluated string memory budget and reject format widths that would exceed it.
- **Cycle termination**: Implementations MUST guarantee termination on cyclic variable or import graphs via explicit cycle detection.
- **Host namespace exposure**: Host applications SHOULD NOT blindly expose entire OS environments or secrets through `jv { host = ... }`; register only explicitly allowlisted configuration values.

## 12. Complete Multi-Document Example

**`project.jv`**

```jv
# Project metadata
project_name    = "ExampleService"
project_version = 1.2

# Host-registered read-only namespace (provided by the consuming app)
env = jv {
  host = "deploy"
}

# Document imports
net = jv {
  source = "config/network.jv"
}

profile_cfg = jv {
  source = "config/{env.profile}.jv"
}

# Forward reference (uses base_workers declared below)
max_workers  = base_workers * 2
base_workers = 4
timeout_ms   = 5000

# Empty list and formatted string interpolation
extra_headers = []
build_label   = "{project_name}-v{project_version:.1f}-w{max_workers:03d}"

# Application-defined object
service = http_server {
  name       = project_name
  label      = build_label
  bind_addr  = "{net.host}:{net.port}"
  tls        = profile_cfg.enable_tls
  headers    = extra_headers
  # Resolves 'timeout_ms' to top-level declaration (5000)
  timeout_ms = timeout_ms
  workers    = max_workers
}
```

**`config/network.jv`**

```jv
# Nested import
defaults = jv {
  source = "defaults.jv"
}

host = defaults.bind_host
port = 8443
```

**`config/defaults.jv`**

```jv
bind_host = "0.0.0.0"
```

**`config/prod.jv`**

```jv
enable_tls = true
```

## Appendix A: Formal ABNF Grammar

This grammar uses ABNF as defined in RFC 5234 and case-sensitive string extensions (`%s"..."`) from RFC 7405. It operates on decoded Unicode scalar values after UTF-8 decoding, optional BOM removal, and `CRLF -> LF` normalization.

Semantic constraints (unique identifiers, reserved keyword exclusions, `int64`/`float64` bounds, non-copyable namespaces, and single-pass string interpolation scanning per Section 9.1) are enforced beyond the context-free grammar as specified in Sections 4–10.

```abnf
; --- Document Structure ---

document        = ws-nl declaration *( nl-sep declaration )
                  ws [ comment ] *( newline ws [ comment ] )

declaration     = identifier ws "=" ws top-value

top-value       = jv-import / expression

jv-import       = %s"jv" ws "{" ws-nl jv-field ws-nl "}"
jv-field        = ( %s"source" / %s"host" ) ws "=" ws expression

; --- Single-Line Expressions (outside parentheses and list brackets) ---

expression       = or-expr
or-expr          = and-expr *( ws "||" ws and-expr )
and-expr         = cmp-expr *( ws "&&" ws cmp-expr )
cmp-expr         = additive-expr [ ws cmp-op ws additive-expr ]
additive-expr    = mult-expr *( ws ( "+" / "-" ) ws mult-expr )
mult-expr        = unary-expr *( ws ( "*" / "//" / "/" / "%" ) ws unary-expr )
unary-expr       = ( "+" / "-" / "!" ) ws unary-expr
                 / primary-expr

; --- Multiline Expressions (inside parentheses and list brackets) ---

ml-expression    = ml-or-expr
ml-or-expr       = ml-and-expr *( ws-nl "||" ws-nl ml-and-expr )
ml-and-expr      = ml-cmp-expr *( ws-nl "&&" ws-nl ml-cmp-expr )
ml-cmp-expr      = ml-additive-expr [ ws-nl cmp-op ws-nl ml-additive-expr ]
ml-additive-expr = ml-mult-expr *( ws-nl ( "+" / "-" ) ws-nl ml-mult-expr )
ml-mult-expr     = ml-unary-expr *( ws-nl ( "*" / "//" / "/" / "%" ) ws-nl ml-unary-expr )
ml-unary-expr    = ( "+" / "-" / "!" ) ws-nl ml-unary-expr
                 / primary-expr

cmp-op           = "==" / "!=" / "<=" / ">=" / "<" / ">"

; --- Primary & Select Expressions ---

primary-expr     = literal
                 / list-expr
                 / select-expr
                 / object-expr
                 / reference-expr
                 / "(" ws-nl ml-expression ws-nl ")"

select-expr      = select-switch / select-cond

select-switch    = %s"select" ws "(" ws-nl ml-expression ws-nl ")" ws "{" ws-nl
                   switch-arm *( nl-sep switch-arm )
                   nl-sep select-else
                   ws-nl "}"

select-cond      = %s"select" ws "{" ws-nl
                   cond-arm *( nl-sep cond-arm )
                   nl-sep select-else
                   ws-nl "}"

switch-arm       = %s"when" 1*wschar expression *( ws "," ws-nl expression )
                   ws "=>" ws expression

cond-arm         = %s"when" 1*wschar expression
                   ws "=>" ws expression

select-else      = %s"else" ws "=>" ws expression

; --- References, Lists, and Objects ---

; Postfix '.' and '[]' are restricted strictly to identifier-rooted references
; with no whitespace before '.', after '.', or before '['.
reference-expr  = identifier *( "." identifier / "[" ws-nl ml-expression ws-nl "]" )

list-expr       = "[" ws-nl
                  [ ml-expression *( ws-nl "," ws-nl ml-expression ) [ ws-nl "," ] ]
                  ws-nl "]"

; Semantic constraint: type-ident MUST NOT be "jv", "select", "true", or "false".
object-expr     = identifier ws "{" ws-nl
                  field-decl *( nl-sep field-decl )
                  ws-nl "}"

field-decl      = identifier ws "=" ws expression

; --- Literals ---

literal         = number-literal / string-literal / boolean-literal

boolean-literal = %s"true" / %s"false"

number-literal  = int-part [ frac-part ] [ exp-part ]
int-part        = "0" / ( digit1-9 *DIGIT )
frac-part       = "." 1*DIGIT
exp-part        = ( %s"e" / %s"E" ) [ "+" / "-" ] 1*DIGIT
digit1-9        = %x31-39

string-literal  = quoted-string / raw-string
quoted-string   = DQUOTE *string-char DQUOTE
string-char     = unescaped / escape-seq
unescaped       = %x09 / %x20-21 / %x23-5B / %x5D-7E / non-ascii
escape-seq      = "\" ( %s"n" / %s"t" / %s"r" / %s"0" / DQUOTE / "\"
                      / ( %s"u" 4HEXDIG )
                      / ( %s"U" 8HEXDIG ) )

raw-string      = %x60 *raw-string-char %x60
raw-string-char = %x09 / %x20-5F / %x61-7E / non-ascii

; --- Identifiers ---

; Semantic constraint: MUST NOT be "true" or "false".
identifier      = ident-start *ident-cont
ident-start     = ALPHA / "_"
ident-cont      = ALPHA / DIGIT / "_"

; --- Whitespace, Newlines, Comments ---

nl-sep          = ws [ comment ] newline ws-nl
ws-nl           = *( ws [ comment ] newline ) ws
ws              = *wschar
wschar          = %x20 / %x09                 ; Space or horizontal tab
newline         = %x0A                        ; Normalized LF

comment         = "#" *comment-char
comment-char    = %x09 / %x20-7E / non-ascii
non-ascii       = %x80-D7FF / %xE000-10FFFF   ; Valid non-ASCII Unicode scalars

; Core RFC 5234 rules:
; ALPHA  = %x41-5A / %x61-7A
; DIGIT  = %x30-39
; HEXDIG = DIGIT / "A"-"F" / "a"-"f"
; DQUOTE = %x22
```

## Appendix B: Error Categories

| Category | Examples |
| :--- | :--- |
| `Encoding / Lexical` | Invalid UTF-8, surrogate code point, bare CR, forbidden control character, unknown escape, malformed number, `int64` literal overflow |
| `Syntax` | Empty document, multiple declarations/fields/select-arms on one line, empty object `{}`, `select` without `when` or (in `Strict`) `else`, duplicate literal `when` arms (in `Strict`), chained comparisons (`0 <= x < 10`), non-top-level `jv` block, postfix `.`/`[]` on non-identifier (including `select { ... }.a`), whitespace before `.`/`[` or after `.`, unclosed delimiter or interpolation brace, `select` inside interpolation |
| `Declaration / Scope` | Duplicate top-level identifier, duplicate object field, undefined identifier (including in untaken `select` branches), top-level self-reference, circular dependency (including through untaken `select` branches) |
| `Type` | Non-numeric arithmetic, mixed String + Number, list arithmetic, non-`int64` list index, field access on non-object, non-string `jv` `source` or `host`, non-Boolean `!`/`&&`/`||`/`when` condition, ordering comparison on non-Number, cross-type or non-scalar equality (`==`, `!=`, `select(target)`), `select` branch type mismatch (including mixed `Object<T>` in `Strict`), `Unknown` or unresolved `Numeric` `select` branch type (in `Strict`) |
| `Evaluation / Arithmetic` | Division/modulo by zero, `int64` arithmetic overflow, precision-losing `int64` $\to$ `float64` promotion (in `Strict`), unmatched `select` without `else` (in `Permissive`), non-finite `float64` (`Inf`/`NaN`), negative or out-of-bounds list index, undeclared field access |
| `Formatting` | Invalid format specifier, `float64` passed to `d`/`i`/`u`, negative `int64` passed to `u`, `0`-pad or precision on `s`, interpolating List/Object/Namespace |
| `Composition (jv)` | Missing/extra/duplicate `jv` field, both `source` and `host` present, empty `source`/`host`, missing document, unregistered host namespace, circular import, copying or storing a namespace |
| `Limit` | Exceeded identifier length, nesting depth, dependency chain, import depth, collection size, `select` arm count, or string memory budget (including format width padding) |

## Normative References

- **RFC 2119**: Bradner, S., *Key words for use in RFCs to Indicate Requirement Levels*, March 1997.
- **RFC 5234**: Crocker, D. and P. Overell, *Augmented BNF for Syntax Specifications: ABNF*, January 2008.
- **RFC 7405**: Kyzivat, P., *Case-Sensitive String Support in ABNF*, December 2014.
- **RFC 8259**: Bray, T., *The JavaScript Object Notation (JSON) Data Interchange Format*, December 2017.
- **IEEE 754**: *IEEE Standard for Floating-Point Arithmetic*.
- **The Unicode Standard**: Unicode Consortium, *UTF-8 encoding and Unicode scalar value definitions*.
