# Floating-point values

`f32` and `f64` use IEEE binary32 and binary64 storage. Decimal literals default
to f64; a declared/argument/return type or the left operand can provide f32
context for an unsuffixed literal. Suffixes force a type. Existing values never
change type implicitly. Integer literals retain integer types: write `7.0`,
`7f32` or an explicit cast when a float is needed.

```text
struct Point { x: f32, y: f32 }
fn square(x: f32) -> f32 { return x*x }
fn main() -> i32 {
    p := Point{x:1.5,y:2.0}
    return i32(square(p.x)+square(p.y))
}
```

Decimal exponents and digit separators are supported (`1_000.25e-2`). A
separator must occur between digits. Literal overflow is a compile error;
underflow rounds to a subnormal value or zero. Hexadecimal floats are not
specified. Block comments do not nest.

Arithmetic supports +, -, *, / and the matching compound assignments. Unary
minus flips the sign, including zero and NaN. Comparisons follow IEEE rules:
NaN compares unequal to every value, including itself, and ordered comparisons
against NaN are false. Division by zero produces infinity or NaN. Arithmetic
uses the normal SSE floating-point environment; there is no optimizer or
fast-math mode. Debug and release have the same float behavior.

Numeric casts are explicit. Integer-to-float and f64-to-f32 conversions round
using the floating-point environment (normally nearest, ties to even).
Float-to-integer casts truncate toward zero after checking that the source is
finite and in the destination interval [minimum, maximum+1). Invalid conversions
trap with SIGILL in both debug and release. In particular, unsigned casts reject
negative inputs. Converting to bool treats both zeros as false; NaN is true.

At C boundaries, float scalars use xmm0..xmm7 and return in xmm0. Small records
are recursively classified per eightbyte: INTEGER dominates SSE when fields or
union payloads overlap a class. INTEGER and SSE register pools are independent.
An aggregate moves entirely to the stack when either pool is insufficient;
later arguments may still use remaining registers. Small mixed returns use
rax/rdx and xmm0/xmm1 independently. Values larger than 16 bytes use memory and
the usual hidden result pointer. Fixed arrays, nested structs, tagged unions,
optionals and error results use the same classification.

`tests/float_test.sh` checks both C-to-Klin and Klin-to-C calls in debug/release,
including register exhaustion, memory returns, mixed tagged values, and 2,000
deterministic conversion samples compared with independently compiled C.
