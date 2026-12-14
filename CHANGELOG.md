# Release notes

## 0.1.0 · Experimental preview

Klin includes a C11 bootstrap compiler, a compiler written in Klin and a
small standard library. [Getting started](README.md) covers both build paths
and the [syntax reference](docs/syntax.md) ends with a complete program.

### Included

- Fixed-width integers, binary32 and binary64 floats, explicit conversions,
  pointers, fixed arrays and slices with a length.
- Structs, tagged unions, checked optional bindings, typed errors and `defer`.
- Local modules with explicit visibility, conditional imports and C interoperability.
- Arena allocation, byte strings, numeric formatting and descriptor-based I/O.
- Local installation, runnable examples and an optional VS Code grammar.

### Limits

- The only target is Linux x86-64 using the System V AMD64 ABI. The self-hosted
  compiler and float formatting use glibc 2.25 or later.
- The language and ABI are experimental. Rebuild all modules together.
  C declarations are supplied by the programmer. C varargs and function
  pointers are unsupported.
- Allocation and lifetimes are manual. The compiler cannot verify raw casts,
  borrowed storage or object lifetimes. Large local arrays and recursive calls
  can exhaust the machine stack. Use debug checks during development.
- The compiler supports up to 1,024 type entries including builtins and derived
  types, and 1,024 simultaneously visible local symbols including temporary
  slots. A separate limit protects recursive compiler operations. Each source
  file must be smaller than 2,147,483,647 bytes.
- Both compilers emit unoptimized assembly. `-release` omits bounds checks and
  optional unwrap assertions. Invalid float-to-integer conversions still trap.

### Verification

Run `make test` for regression and integration tests. Run `make bootstrap` for
the three-generation comparison and an isolated run of the native compiler.
The [bootstrap guide](selfhost/README.md) lists the output paths.
