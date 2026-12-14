# Klin

**A small, self-hosted systems language for Linux x86-64.**

Klin compiles `.kln` files to readable assembly. It pairs manual memory management
and the C calling convention with explicit optional values, slices, exhaustive
switches and typed errors. The compiler is written in Klin. A C11 implementation
builds the first copy from source.

**v0.1.0 · Experimental preview** · [Syntax](docs/syntax.md) · [Standard library](docs/stdlib.md) · [Release notes](CHANGELOG.md)

## Run your first program

Save the following as `hello.kln` in the project root.

```klin
import std.io

fn main() -> i32 {
    io.print("Klin\n") else return 1
    return 0
}
```

Build the compiler and run the program. It prints `Klin`.

```sh
make
./klinc -I . hello.kln -o hello.s
cc hello.s -o hello
./hello
```

The compiler needs a C11 compiler and libc. You can also build it with
`cc src/*.c -o klinc`. The commands here use GNU make, GNU binutils and a
Linux x86-64 system with glibc 2.25 or later for the library's float formatting.
The tests also use a POSIX shell, GNU coreutils, find, grep, sed, awk and diff.

## What the compiler checks

- A pointer `*T` must be initialized. A nullable pointer has type `?*T`.
  A checked binding makes the value available inside the successful branch.
- A slice `[]T` carries its length. Array and slice indexing is checked in debug builds.
- A `switch` must cover all variants of a tagged union. Adding a variant
  points you to any switch that still needs a case.
- A function returning `T!E` or `?T` requires its caller to use the result.
  In the example above, a failed write exits with status 1.
- Values keep their numeric widths until explicitly converted. See
  [arithmetic and layout decisions](docs/decisions.md) and [floating point](docs/floats.md).

Memory lifetimes remain the programmer's responsibility. A slice borrows its
backing storage. It becomes invalid when that storage is released. The
`-release` flag removes index, slice and optional unwrap checks. Both modes
generate unoptimized code.

## Try the examples

| Program | What to look for |
| --- | --- |
| [Dot product](examples/dot_product.kln) | An optional result for vectors of unequal length, `f32` arithmetic and arena cleanup |
| [Largest value](examples/find_max.kln) | A checked binding for a possibly empty slice |
| [Shapes](examples/shapes.kln) | An exhaustive switch over a tagged union |
| [Read a chunk](examples/checked_read.kln) | Typed errors around a libc call |
| [Text statistics](tools/klin_stats.kln) | A command-line program using four library modules |

```sh
./klinc -I . examples/dot_product.kln -o dot.s
cc dot.s -o dot
./dot
```

The dot product is `3.5`. Programs that declare C functions, including through
imports, use `cc` for linking. Their assembly includes `# link: libc`.
For a standalone program with no C declarations, use the assembler and linker
directly. This example returns 55 as its process exit code.

```sh
./klinc examples/fib.kln -o fib.s
as fib.s -o fib.o
ld fib.o -o fib
./fib
echo $?
```

To call Klin from C, use `export fn` and compile with `--lib`. The
[example C caller](examples/c_caller.c) checks the result and exits with 0.

```sh
./klinc --lib examples/c_export.kln -o library.s
cc examples/c_caller.c library.s -o caller
./caller
```

## Install locally

`make install` installs the C bootstrap compiler under `$HOME/.local/bin` and
the standard library under `$HOME/.local/share/klin/std`. Set `PREFIX` to
choose a different location. Use `-I` with the directory that contains `std/`.

```sh
make install
"$HOME/.local/bin/klinc" -I "$HOME/.local/share/klin" hello.kln -o hello.s
```

For editor support, see the [VS Code syntax extension](editors/vscode/README.md).

## Verify the compiler

```sh
make test
make bootstrap
```

The [test suite](tests/run.sh) checks executable results, required diagnostics
and runtime signals. It also exercises C interoperability, library failures
and compiler components. The [bootstrap](scripts/bootstrap.sh) compares three
generations of assembly byte for byte in both debug and release modes. It then
runs the full suite using the native debug compiler in an isolated directory.

The resulting [self-hosted compiler](selfhost/README.md) accepts the same options.

```sh
tests/tmp/bootstrap/debug-stage2 -I . tools/klin_stats.kln -o stats.s
cc stats.s -o stats
printf 'three short words\n' | ./stats
```

## Scope and license

The current target is Linux x86-64 with the System V AMD64 ABI. The language
and its ABI may change during the preview. See the [design](docs/design.md)
for the original goals and the [release notes](CHANGELOG.md) for current limits.

Klin is Serbian for *wedge* and is pronounced *kleen*.
The compiler and standard library use the [MIT license](LICENSE).
The [documentation license](LICENSE-DOCS) covers `docs/` under CC BY 4.0.
