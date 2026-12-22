# JustVariables (`jv`) Examples

This directory contains runnable examples for the JustVariables `v1.3.0` configuration language and C++23 module API.

| File / Directory | Topics Covered |
| :--- | :--- |
| [01_basics.jv](01_basics.jv) | `int64` / `float64` numbers, arithmetic, quoted vs raw strings, interpolation & format specifiers, booleans, lists, and objects. |
| [02_scoping_and_objects.jv](02_scoping_and_objects.jv) | Order-independent forward references, sibling field scope, top-level fallback, and nested object scope isolation. |
| [03_select_and_logic.jv](03_select_and_logic.jv) | Switch & conditional `select` forms, multi-value & multiline patterns, comparison/logical operators, exact numeric comparisons, `int64` $\to$ `float64` branch promotion, short-circuit guards, contextual keywords, and variables/fields/object types sharing the same name. |
| [04_multi_doc/](04_multi_doc/project.jv) | Multi-document composition (`jv { source = ... }`), host namespaces (`jv { host = ... }`), and dynamic `select`-driven imports. |
| [05_cpp_host.cpp](05_cpp_host.cpp) | C++23 consumer using `import jv;`, `jv::Parser`, `ObjectSchema` validation, `HostNamespace`, `sandboxRoot`, `parseFile`, and typed getters. |
