# Klin — Language Concept

*A systems language in the C tradition, with the sharp edges filed off.*

**klin** — Serbian for *wedge*. The simplest machine there is: it splits things, and it holds things that would otherwise come apart. Both halves of that are what a compiler does.

- Source files: `.kln`
- Compiler: `klinc`
- Pronounced *kleen*.

---

## 1. Philosophy

**Klin is C with a type checker that actually works for you.**

Five rules, in priority order. When two conflict, the higher number wins.

1. **No hidden work.** No GC, no runtime, no implicit allocation, no exceptions unwinding the stack. If a line costs cycles, you can see it.
2. **The compiler catches what humans miss.** Null, unhandled cases, ignored errors, lost lengths. Not memory safety — that's Rust's fight, and it costs a borrow checker.
3. **One way to do a thing.** No preprocessor, no overloading, no implicit conversions, no constructors.
4. **Readable output.** The generated assembly should be traceable back to source by eye.
5. **Small enough to finish.** Every feature must justify its weight in compiler code.

### The simplicity target

**Under 30 keywords.** Go has 25 and you can learn it in a weekend. That's the number to beat. If the whole language fits in your head, it fits in everyone else's.

Note what Klin's four features actually do: `?T` replaces *read the docs to find out if this returns null*. Unions replace the hand-rolled tag-plus-union that C programmers write anyway. Slices replace *pass a pointer and a length and hope they match*. `T!E` replaces `errno`. Every one takes a thing C programmers already do **by convention** and makes it a rule the compiler enforces.

That's fewer things to remember, not more. More type machinery than C — and simpler than C.

### Non-goals

Write these down. They're what keeps the project finishable.

- **Not memory-safe.** Use-after-free is possible. Arenas are the mitigation, not the borrow checker.
- **No generics in v1.** This is where language projects die. See §9.
- **No async, no threads in v1.** OS threads via the C ABI when you need them.
- **No metaprogramming.** No comptime, no macros. Zig's comptime is brilliant and it is half of Zig.
- **Not a C replacement.** It's a C *neighbor*. It links against C, calls C, and is called by C.

---

## 2. Types

### Scalars

```
i8  i16  i32  i64      signed
u8  u16  u32  u64      unsigned
f32 f64                float
bool                   true / false, 1 byte
void                   no value
```

No `int`. No `long`. No implementation-defined widths. `i32` means 32 bits on every target, forever.

**No implicit conversions. Ever.**

```
a: i32 = 5
b: i64 = a          // error: cannot assign i32 to i64
b: i64 = i64(a)     // ok
```

This costs zero compiler code — you build it by not writing the coercion pass. It removes an entire chapter of C's spec (integer promotion, usual arithmetic conversions) and the bugs that live there.

### Pointers

```
*T          pointer to T — ALWAYS VALID
?*T         pointer that might be nothing
```

A `*T` can never be null. Not by convention — by construction. There is no literal that produces a null `*T`.

### Optionals

```
?T          either a T, or nothing
```

Applies to any type, not just pointers.

```
n := find(tree, 5)      // n: ?*Node
print(n.value)          // ERROR: n is ?*Node

if n := find(tree, 5) {
    print(n.value)      // here n: *Node — guaranteed
} else {
    print("not found")
}
```

Representation: for `?*T`, the null pointer *is* the tag — 8 bytes, zero overhead. For other `?T`, a tag byte plus payload. The type checker forces the check either way. **You get the safety for free on the case that matters most.**

### Slices

```
[]T         pointer + length, travelling together
[N]T        fixed array, N known at compile time
```

```
fn sum(xs: []i32) -> i32 {
    total: i32 = 0
    for x in xs { total += x }
    return total
}

nums: [4]i32 = [1, 2, 3, 4]
sum(nums[..])       // array → slice
sum(nums[1..3])     // subslice: [2, 3]
```

No array decay. No `(ptr, len)` pairs in signatures. No null terminator.

**Bounds checking:** on in debug, off with `-release`. `xs[i]` traps on out-of-range in debug builds. This is the one place Klin spends runtime cycles, and you can turn it off.

### Strings

```
str         alias for []u8 — UTF-8 bytes, with a length
```

Not null-terminated. `"hello"` is a `str` of length 5. Interop with C uses an explicit `cstr(s)` that allocates and appends the zero byte — you can see the cost.

### Structs

```
struct Point {
    x: f32
    y: f32
}

p := Point{ x: 1.0, y: 2.0 }
```

No constructors. No destructors. No inheritance. No methods in v1 — plain functions taking `*T` do the job, and it keeps the checker simple. (Methods are pure sugar; add them in v2 if you miss them.)

Layout is declaration order, C-compatible padding. `extern struct` guarantees exact C ABI layout.

### Tagged unions

The centrepiece.

```
union Shape {
    Circle: { r: f32 }
    Rect:   { w: f32, h: f32 }
    Point:  void
}

s := Shape.Circle{ r: 2.0 }

switch s {
    Circle c => area = 3.14159 * c.r * c.r
    Rect r   => area = r.w * r.h
    Point    => area = 0.0
}
```

- Omit a variant → **compile error**, naming what's missing.
- Add a variant later → the compiler walks you to every switch that needs updating.
- `c` and `r` exist only inside their own arm, typed as that variant's payload.

`?T` is literally `union { nothing: void, has: T }` with syntax sugar and a pointer optimization. **One mechanism, two features.**

### Errors

```
T!E         either a T, or an error E
```

```
union IoError {
    NotFound: void
    Denied:   void
    Io:       { code: i32 }
}

fn read(path: str) -> []u8!IoError { ... }
```

Callers have three choices, all explicit:

```
data := try read("x")           // propagate up — caller must also return !IoError
data := read("x") else return   // handle by bailing
switch read("x") {              // handle exhaustively
    ok d      => use(d)
    NotFound  => create()
    Denied    => complain()
    Io e      => log(e.code)
}
```

No `errno`. No sentinel return values. No exceptions, no unwinding, no hidden control flow — `try` is a compare and a jump, and you can see it in the assembly.

### Must-use

```
fn write(f: *File, data: []u8) -> void!IoError

write(f, buf)           // ERROR: result ignored
_ = write(f, buf)       // ok — you said it out loud
```

Any function returning `?T` or `T!E` is must-use automatically. One flag on the type, one check at statement level. It kills the classic *forgot to check whether it failed*.

---

## 3. Control flow

```
if cond { } else if cond { } else { }

while cond { }
for x in slice { }
for i in 0..n { }

break / continue
```

No `goto`. No fallthrough. No `do/while`. Braces mandatory — the `goto fail` bug becomes unrepresentable.

### defer

```
fn load(path: str) -> Data!IoError {
    f := try open(path)
    defer close(f)

    buf := try alloc(1024)
    defer free(buf)

    return parse(buf)      // both defers run, reverse order
}
```

Runs at scope exit — every exit, including `try` propagation. Cleanup lives next to the thing it cleans.

Cheap to implement: the compiler keeps a stack of deferred calls per scope and emits them before each exit edge. **Two afternoons of work, and it's the feature you'll use most.**

---

## 4. Memory

Manual. `alloc` / `free`. No GC, no ownership tracking, no RAII.

But the *idiom* is arenas:

```
a := arena_new(1 << 20)
defer arena_free(a)

node := arena_alloc(a, Node)
// ... thousands more ...
// one free at the end
```

The standard library ships arenas as the primary allocator, with malloc as the fallback. Allocating functions take an allocator parameter explicitly:

```
fn parse(a: *Arena, src: str) -> *Ast
```

**This is Klin's honest answer to memory safety.** Not a proof — a discipline. Batch-shaped programs (compilers, request handlers, frame loops) fit arenas naturally, and inside an arena, use-after-free stops being the thing you lie awake about. It's also exactly how `klinc` itself manages memory (§7).

---

## 5. Modules

No preprocessor. No headers. No include guards. No `#ifdef`.

```
// geo/point.kln
module geo.point

pub struct Point { x: f32, y: f32 }
pub fn dist(a: Point, b: Point) -> f32 { ... }

fn helper() { ... }        // private — no `pub`
```

```
// main.kln
import geo.point

p := point.Point{ x: 0.0, y: 0.0 }
```

One file = one module. Path maps to filesystem. `pub` or private, nothing between.

The compiler reads a module's declarations directly from its source — no separate header, no forward declarations, no ordering rules. Declaration order doesn't matter within a file.

**Conditional compilation** replaces `#ifdef`:

```
if @os == .linux { ... }
```

Evaluated at compile time, dead branch discarded. No text substitution anywhere in the language.

---

## 6. C interop

Non-negotiable — it's what makes the language *usable* rather than a toy. This is the difference between "I built a language" and "I operate a language."

```
extern "c" fn malloc(size: u64) -> ?*void
extern "c" fn write(fd: i32, buf: *void, n: u64) -> i64
```

- `extern struct` → exact C layout
- C's `T*` maps to `?*T` at the boundary (C pointers *can* be null — the type system says so honestly)
- Klin functions marked `export` are callable from C
- Same calling convention (SysV AMD64), same object files, same linker

You inherit every C library on the machine on day one. libc, OpenSSL, SQLite, GDAL — all of it. **You don't write a stdlib from scratch; you write a thin Klin skin over the one that already exists.**

---

## 7. The compiler

`klinc`, written in C. Emits x86-64 assembly text. `as` and `ld` finish the job.

```
main.kln → [klinc] → main.s → [as] → main.o → [ld] → main
```

### Stages

| Stage | Input | Output | Notes |
|---|---|---|---|
| Lexer | chars | tokens | ~400 lines |
| Parser | tokens | AST | Pratt for expressions, recursive descent for statements |
| Resolver | AST | AST + symbols | scopes, module imports, name binding |
| Checker | AST | typed AST | types, exhaustiveness, optionals, must-use |
| Lower | typed AST | IR | desugar `for`→`while`, `try`→branch, insert defers |
| Codegen | IR | `.s` | registers, stack frames, calling convention |

### Rules for the compiler itself

- **Arena-allocate everything.** Every token, every AST node, one arena, freed at exit. A compiler is a batch process — it is *allowed* to leak by design. This deletes most of the pain C would otherwise charge you.
- **No dependencies.** libc only. It should build with `cc src/*.c -o klinc`.
- **Errors carry a line, a column, and a caret.** Do this from day one; retrofitting spans is miserable.
- **Test file = source + expected exit code.** A shell script running 200 of those is a real test suite.

### The exhaustiveness check, concretely

The rule that makes the whole design work, as it lives in the checker:

```
check_switch(s):
    t = typeof(s.subject)
    if t is not union: error "switch requires a union"

    declared = t.variants           // {Circle, Rect, Point}
    covered  = {}

    for arm in s.arms:
        if arm.name not in declared:  error "no such variant"
        if arm.name in covered:       error "duplicate case"
        covered.add(arm.name)

        scope.push()
        if arm.binding: scope.bind(arm.binding, payload_type(t, arm.name))
        check_block(arm.body)
        scope.pop()

    missing = declared - covered
    if missing and no else_arm:  error "unhandled cases: " + missing
    if not missing and else_arm: error "unreachable else"
```

That's the whole feature. **Set subtraction.** And `if n := opt {}` compiles to a two-arm switch, so this same function powers optionals too.

---

## 8. Roadmap

Each phase ends with something that **runs**. No phase is design work.

| Phase | Goal | Proof it works |
|---|---|---|
| **0** | `2 + 3` → binary returning 5 | `./a.out; echo $?` → `5` |
| **1** | Full integer expressions, precedence | `2+3*4-1` → 13 |
| **2** | Variables, assignment, scopes | locals on the stack |
| **3** | `if`, `while`, `for` | fizzbuzz |
| **4** | Functions, calls, SysV convention | recursive fib |
| **5** | Pointers, structs, `[N]T` | linked list |
| **6** | **C interop** — `extern "c"` | call `puts` |
| **7** | Slices, `str` | word count |
| **8** | **Tagged unions + exhaustiveness** | the checker above |
| **9** | `?T` + narrowing | falls out of phase 8 |
| **10** | `T!E`, `try`, must-use | error-returning file I/O |
| **11** | `defer` | RAII-free cleanup |
| **12** | Modules, multi-file | split the stdlib out |
| **13** | Minimal stdlib: arena, io, str, fmt | write a real tool in Klin |
| **14** | **Self-host** | `klinc` compiles `klinc` |

**Phase 0 is this week.** Phases 0–6 are the education; 7–13 are the language; 14 is graduation.

Realistic clock, part-time, given you already write systems code: **phase 6 in a couple of months, phase 13 in a year, phase 14 in two.** Zig took Andrew Kelley about four years to self-host with help. This is not a small thing you're proposing. It is a *finishable* thing.

---

## 9. Where this dies (read this twice)

Every hobby language dies in one of five places. Named, they're avoidable.

1. **Bikeshedding syntax before phase 0.** Three weeks arguing with yourself about semicolons, nothing executes, interest gone. **Ship `2+3` first.** Syntax is the cheapest thing to change later — it's one pass.

2. **Generics.** You will want `Vec(T)` around phase 7 and it will feel essential. It isn't. Generics mean monomorphization, or type erasure, or templates — each one is a *rewrite* of the checker and the codegen. **Ship v1 without.** Use `[]u8` and casts. Add generics in v2, when the language already works and you know exactly what you need. This one kills more projects than the other four combined. It is also the single biggest threat to the under-30-keyword promise.

3. **Optimization.** You'll compare output to `gcc -O2`, feel bad, and start writing an SSA pass. Don't. Slow correct code is a language; fast broken code is nothing. If you need speed later, retarget to **QBE** — ~1% of LLVM's complexity, most of the benefit, and it'll take a weekend once the IR exists.

4. **The stdlib swamp.** You cannot write libc, OpenSSL, and a regex engine alone. **Don't.** Phase 6 exists precisely so you never have to — you wrap C. A thin honest wrapper over `sqlite3.h` is worth more than a year of writing your own anything.

5. **No users, including you.** A language nobody runs is a compiler exercise. Around phase 13, **write something real in Klin** — a CLI tool you actually use, weekly. That's the difference between knowing it and operating it. It's also the only honest source of design feedback: you'll find out in a week which of your three beautiful features are annoying in practice.

---

## 10. The honest summary

Klin is **C with four fixes**: no null, tagged unions, slices, errors in the type. Everything else is C's model, unchanged, plus modules instead of the preprocessor.

That's a coherent language. It's the same answer Zig, Odin, and C3 reached — which is evidence it's the *right* answer, not evidence you shouldn't build it. Those three exist because their authors wanted a language *they* controlled. That reason is legitimate, and it's yours.

You will not out-engineer Zig. You will have something you understand completely, that does exactly what you decided, that nobody can change under you. For a language you intend to **operate** rather than admire, that last part is worth more than any feature list.

Start with `2 + 3`.
