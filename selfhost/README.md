# Self-hosted Klin compiler

The compiler implementation is Klin: lexing, parsing/checking, type layout,
INTEGER/SSE ABI, modules, configuration branches, lowering and x86-64 assembly
generation. The C compiler in src/ supplies the initial bootstrap. entry.c is
only the argc/argv entry bridge; the native compiler never calls a C compiler
engine to compile a program.

From the repository root:

    make test
    make bootstrap

Bootstrap compares stage1, stage2 and stage3 assembly byte for byte in debug
and release modes. It runs the full test suite using the native debug stage2
compiler in an isolated workspace. Outputs stay under ignored tests/tmp/bootstrap/.

    tests/tmp/bootstrap/debug-stage2 -I . tools/klin_stats.kln -o /tmp/stats.s
    cc /tmp/stats.s -o /tmp/stats
    /tmp/stats < std/io.kln

The CLI supports -I root, -o output.s, --lib and -release. Output files are
opened after successful parsing and code generation. The C bootstrap remains
buildable with cc src/*.c -o klinc; runtime dependencies are libc only.

Component probes compare tokens, type layouts, signatures, ASTs, frame/cleanup
metadata, module graphs and assembly with independent C oracle processes.
These C oracles are test tooling. Exact output checks and the native compiler's
full regression suite also run under make test / make bootstrap.

The target is Linux x86-64, SysV AMD64, with glibc 2.25+ for float formatting.
Manual memory rules and the current 1024-type/local-symbol limits still apply.
See the [release notes](../CHANGELOG.md) for platform and memory limits.
