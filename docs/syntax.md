# Klin — Syntax Reference

The examples below illustrate individual constructs. The [complete program](#the-whole-language-in-one-file) at the end runs with the standard library.

---

## Comments

| Syntax | Meaning |
|---|---|
| `// text` | to end of line |
| `/* text */` | block, does not nest |

---

## Literals

| Syntax | Type | Note |
|---|---|---|
| `42` | `i32` | default integer |
| `42i64` | `i64` | suffix to force width |
| `42u8` | `u8` | |
| `0xFF` | `i32` | hex |
| `0b1010` | `i32` | binary |
| `0o755` | `i32` | octal |
| `1_000_000` | `i32` | underscores ignored |
| `3.14` | `f64` | default float |
| `3.14f32` | `f32` | |
| `true` `false` | `bool` | |
| `'a'` | `u8` | single byte |
| `"hello"` | `str` | UTF-8, length 5, **no null terminator** |
| `nothing` | `?T` | the empty optional |

---

## Types

| Syntax | Meaning |
|---|---|
| `i8` `i16` `i32` `i64` | signed integers |
| `u8` `u16` `u32` `u64` | unsigned integers |
| `f32` `f64` | floats |
| `bool` | true/false, 1 byte |
| `void` | no value |
| `str` | alias for `[]u8` |
| `*T` | pointer — **never null** |
| `?T` | optional — a T, or nothing |
| `[]T` | slice — pointer + length |
| `[N]T` | fixed array, N known at compile time |
| `T!E` | a T, or error E |

---

## Variables

| Syntax | Meaning |
|---|---|
| `v := 5` | **make** new variable, type inferred (`i32`) |
| `v: i64 = 5` | make, type stated |
| `v = 6` | **change** existing variable |
| `v: i64` | zero-initialized when the type permits it |
| `_ = f()` | discard a must-use result |

`:=` on a name that exists → error.
`=` on a name that doesn't → error.

---

## Operators

| Group | Operators | Notes |
|---|---|---|
| Arithmetic | `+` `-` `*` `/` `%` | |
| Compare | `==` `!=` `<` `>` `<=` `>=` | |
| Logical | `and` `or` `not` | words, not `&&` `\|\|` `!` |
| Bitwise | `&` `\|` `^` `~` `<<` `>>` | |
| Assign | `=` `+=` `-=` `*=` `/=` `%=` | |
| Address | `&x` | take pointer |
| Deref | `x.*` | **postfix**, not `*x` |
| Field | `x.name` | auto-derefs pointers |
| Index | `x[i]` | bounds-checked in debug |
| Slice | `x[a..b]` | `[..]`, `[a..]`, `[..b]` also valid |
| Cast | `i64(x)` | explicit only, always |

**No `++` or `--`.** Use `i += 1`.

Precedence, tightest first:

```
1.  x.f   x[i]   x.*   f()
2.  -x    ~x     not x    &x
3.  *  /  %
4.  +  -
5.  <<  >>
6.  &  |  ^
7.  <  >  <=  >=
8.  ==  !=
9.  and
10. or
11. orelse
```

---

## Control flow

| Syntax | Meaning |
|---|---|
| `if x > 5 { }` | no parens around condition |
| `if x { } else if y { } else { }` | |
| `if v := opt { }` | narrow `?T` → `T` inside |
| `while x < 10 { }` | |
| `for x in slice { }` | iterate values |
| `for i in 0..n { }` | range, `n` excluded |
| `break` / `continue` | |
| `return x` / `return` | |
| `defer f()` | run at scope exit, reverse order |

Braces are **mandatory**. No `goto`. No `do/while`. No fallthrough.

---

## Functions

```
fn add(a: i32, b: i32) -> i32 {
    return a + b
}

fn greet(name: str) {           // requires import std.io
    _ = io.print(name)
}

pub fn exported() -> i32 { return 0 }    // visible outside the module
```

| Part | Syntax |
|---|---|
| Declare | `fn name(params) -> ret { }` |
| Parameter | `name: Type` |
| No return | omit `->` |
| Call | `f(a, b)` |
| Public | `pub fn` |

No overloading. No default arguments. No varargs. No methods.

---

## Structs

```
struct Point {
    x: f32
    y: f32
}

p := Point{ x: 1.0, y: 2.0 }    // all fields required
q := Point{}                     // all zero when every field allows it
p.x = 3.0

ptr := &p
ptr.x = 4.0                      // auto-deref, no ->
```

| Syntax | Meaning |
|---|---|
| `struct Name { field: Type }` | declare |
| `Name{ field: value }` | make one |
| `Name{}` | all fields zeroed |
| `x.field` | access (works through pointers) |
| `extern struct` | exact C layout |

No constructors, destructors, inheritance, or methods.

---

## Tagged unions

```
union Shape {
    Circle: { r: f32 }
    Rect:   { w: f32, h: f32 }
    Empty:  void
}

s := Shape.Circle{ r: 2.0 }

switch s {
    Circle c => area = 3.14159 * c.r * c.r
    Rect r   => area = r.w * r.h
    Empty    => area = 0.0
}
```

| Syntax | Meaning |
|---|---|
| `union Name { Variant: { fields } }` | declare |
| `Variant: void` | variant with no payload |
| `Name.Variant{ ... }` | make one |
| `switch x { Variant v => ... }` | match; `v` is bound to the payload |
| `Variant => ...` | match, ignore payload |
| `else => ...` | catch-all |

**Every variant must be covered, or you get a compile error.** An `else` when nothing is missing is also an error.

---

## Optionals

```
fn find(t: *Tree, key: i32) -> ?*Node { ... }

n := find(tree, 5)          // n: ?*Node
n.value                     // ERROR

if n := find(tree, 5) {
    n.value                 // OK — n is *Node here
} else {
    // not found
}
```

| Syntax | Meaning |
|---|---|
| `?T` | a T, or nothing |
| `nothing` | the empty value |
| `?i32(42)` | explicitly wrap a present value |
| `if v := opt { }` | narrow to `T` in the body |
| `opt orelse default` | unwrap with a fallback |
| `opt.!` | unwrap, trap if nothing (debug only) |

---

## Errors

```
union IoError {
    NotFound: void
    Denied:   void
    Io:       { code: i32 }
}

fn read(path: str) -> []u8!IoError { return []u8!IoError(IoError.NotFound{}) }
```

| Syntax | Meaning |
|---|---|
| `T!E` | a T, or an error E |
| `try f()` | on error, return it from *this* function |
| `f() else return` | on error, bail |
| `f() else \|e\| { }` | on error, run this with `e` bound |
| `switch f() { ok v => ... }` | handle every case; `ok` is the success arm |

Any `?T` or `T!E` return is **must-use**. Ignoring it is an error. `_ = f()` to say you meant it.

---

## Arrays, slices, strings

```
nums: [4]i32 = [1, 2, 3, 4]

sum(nums[..])       // whole array as a slice
sum(nums[1..3])     // elements 1 and 2
nums.len            // 4

s := "hello"
s.len               // 5
s[0]                // 'h' — a u8
```

| Syntax | Meaning |
|---|---|
| `[N]T` | fixed array |
| `[]T` | slice: pointer + length |
| `[a, b, c]` | array literal |
| `x.len` | length — always available |
| `x.ptr` | raw pointer, for C interop |
| `x[i]` | index |
| `x[a..b]` | subslice |
| `str.cstr(&memory, s)` | allocate a null-terminated copy with `std.str` and `std.arena`, returning `?*u8` |

---

## Modules

```
// geo/point.kln
module geo.point

pub struct Point { x: f32, y: f32 }
pub fn offset(a: Point, b: Point) -> f32 { return b.x - a.x }
fn helper() { }              // private
```

```
// main.kln
module main
import geo.point

fn main() -> i32 {
    p := point.Point{ x: 0.0, y: 0.0 }
    return i32(point.offset(p, p))
}
```

| Syntax | Meaning |
|---|---|
| `module a.b` | declare (first line, one per file) |
| `import a.b` | use; refer to it as `b.` |
| `pub` | visible outside |
| no `pub` | private |

No headers. No `#include`. No forward declarations. Order in a file doesn't matter.

---

## C interop

```
extern "c" fn puts(s: *u8) -> i32
extern "c" fn malloc(n: u64) -> ?*void

extern struct timespec {
    tv_sec:  i64
    tv_nsec: i64
}

export fn callable_from_c(x: i32) -> i32 { return x }
```

| Syntax | Meaning |
|---|---|
| `extern "c" fn ...` | declare a C function |
| `extern struct` | exact C layout |
| `export fn` | make callable from C |

C's `T*` becomes `?*T` — C pointers really can be null, so the type says so.

---

## Compile-time

| Syntax | Meaning |
|---|---|
| `@os` | `.linux`, `.macos`, `.windows` |
| `@arch` | `.x86_64`, `.aarch64` |
| `@debug` | true unless `-release` |

```
if @os == .linux { }        // dead branch is discarded
```

This is all of it. No macros, no comptime, no preprocessor.

---

## Every keyword

**23 total.** The target was under 30.

```
fn        return    if        else      while
for       in        break     continue  switch
struct    union     defer     try       orelse
module    import    pub       extern    export
and       or        not
```

`true`, `false`, `nothing`, `ok`, `void` and the type names (`i32`, `str`, …) are builtins, not keywords — you can't use them as names, but they aren't syntax.

---

## Every symbol

| Symbol | Used for |
|---|---|
| `{ }` | blocks, struct literals |
| `( )` | calls, parameters, grouping |
| `[ ]` | arrays, slices, indexing |
| `:` | type annotation, union variant |
| `:=` | make a variable |
| `=` | change a variable |
| `=>` | switch arm |
| `->` | return type |
| `..` | ranges and slices |
| `.` | field access, module access |
| `.*` | dereference (postfix) |
| `&` | address-of, bitwise and |
| `?` | optional type |
| `!` | error type |
| `_` | discard |
| `\|` | bitwise or, error binding |
| `@` | compile-time builtin |
| `,` | separator |

**No `;`** — newlines end statements.
**No `#`** — there is no preprocessor.
**No `->` for fields** — `.` works through pointers.

---

## The whole language in one file

Save as `main.kln` in the project root. Run `./klinc -I . main.kln -o main.s`
and `cc main.s -o main && ./main`. The program prints `largest area: 12`.

```klin
module main

import std.arena
import std.fmt
import std.io

union Shape {
    Circle: { r: f32 }
    Rect:   { w: f32, h: f32 }
}

fn area(s: Shape) -> f32 {
    switch s {
        Circle c => return 3.14159 * c.r * c.r
        Rect r   => return r.w * r.h
    }
}

fn largest(shapes: []Shape) -> ?Shape {
    if shapes.len == 0 {
        return nothing
    }
    best := shapes[0]
    for s in shapes {
        if area(s) > area(best) {
            best = s
        }
    }
    return ?Shape(best)
}

fn main() -> i32 {
    shapes: [2]Shape = [
        Shape.Circle{ r: 1.0 },
        Shape.Rect{ w: 3.0, h: 4.0 },
    ]

    if s := largest(shapes[..]) {
        memory := arena.Arena{}
        defer arena.release(&memory)
        if text := fmt.float32(&memory, area(s)) {
            io.print("largest area: ") else return 1
            io.print(text) else return 1
            io.print("\n") else return 1
            return 0
        }
    }
    return 1
}
```
