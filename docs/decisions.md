# Decisions

This chronological log records how the language changed. Later decisions
supersede earlier ones. For example, D31 adds floating-point support to
the original C calling convention in D18. See the [syntax reference](syntax.md)
and [release notes](../CHANGELOG.md) for the current implementation.

## D1 — Integer division and modulo truncate toward zero (2026-07-19)

`-7 / 2 = -3`, `-7 % 2 = -1`. The remainder takes the **dividend's** sign, and
`(a/b)*b + a%b == a` always holds. This is C99 semantics and exactly what x86
`idiv` computes — one instruction, readable assembly (design rule 4).
Rejected: floor division (Python-style) — needs a multi-instruction sign fixup
after every `idiv`.

## D2 — All binary operators are left-associative (2026-07-19)

`10 - 3 - 2` is `(10 - 3) - 2 = 5`. No exceptions in the current language
(there is no assignment-expression or exponentiation operator to argue about).

## D3 — i32 arithmetic wraps, two's complement (2026-07-19)

`2147483647 + 1 = -2147483648`, defined and documented. Implemented by
computing in 32-bit registers (`%eax`), where wrapping is what the silicon
does — zero cost, no hidden work (design rule 1). C's undefined-behavior
overflow is gone. Rejected: debug-build trap checks (revisit if wanted once
`-release` exists, phase 7); UB (re-imports the bug class Klin exists to kill).

## D4 — Division by zero is a hardware trap (2026-07-19)

`x / 0` faults; the process dies with SIGFPE (observed exit status 136).
Zero cost — the CPU does the trapping. Revisit at phase 7 when the
debug/`-release` split exists (a checked debug divide would be consistent
with the bounds-checking philosophy).

## D5 — Phase 1 lands in two bites (2026-07-19)

Bite 1: `+ - * / %`, unary minus, parentheses — precedence levels 2, 3, 4.
Proof: `2+3*4-1` → 13. Bite 2: `<< >>` and `& | ^ ~` — levels 5, 6.
Comparisons and `and`/`or`/`not` wait for phase 3, when `if` needs them.

## D6 — Shift semantics `<<` `>>` (2026-07-19)

The audit flagged that `>>` on a signed value and an out-of-range shift count
were both undefined by the syntax reference.

1. **`>>` is arithmetic (sign-preserving).** Literals default to `i32` (signed),
   so `>>` sign-extends: `-8 >> 1 == -4`. Codegen uses `sar`, not `shr`. When
   unsigned types arrive, unsigned `>>` will use `shr` — meaning follows the
   operand's type, as in C.
2. **Shift count is masked to 5 bits (`count & 31`).** This is what x86 shift
   instructions do in hardware, so `x << 32` is `x << 0`. Adopted as the
   cheapest honest choice — no runtime check — and documented so it isn't a
   surprise. A future debug/`-release` split could trap in debug if needed.

Binding powers (tightest first): `* / %` 30, `+ -` 20, `<< >>` 15,
`& | ^` 10 (all three one level — Klin's choice; C splits them). `~` is unary,
bound like unary minus (tighter than any binary op).

## D7 — Conditions are `bool`, and `bool` is a real type (2026-07-25)

`if`/`while`/`for` conditions must have type `bool`. `if x` where `x` is `i32`
is a compile error; write `if x != 0`. This is the direct consequence of "no
implicit conversions, ever" (design §1) — there is no int→truth coercion.
So `bool` becomes a real type this phase: `true`/`false` literals (builtins,
value 1/0), and the comparison operators produce it. At runtime a `bool` is
0 or 1 in a register (1 byte per the spec; stored in an 8-byte slot like
everything else for now). A future type checker (phase 8) enforces bool-ness
of conditions; in phase 3 the parser knows a comparison/`and`/`or`/`not`/literal
yields bool and everything else yields i32, and rejects a non-bool condition.

## D8 — Comparisons and logical operators (2026-07-25)

Six comparisons `< > <= >= == !=` (yield `bool`), and `and` `or` `not` (words,
not symbols — lexed as identifiers then recognised via a keyword table, the
first keywords in the language). `not` is unary, bound like unary `-`/`~`.
`and`/`or` **short-circuit** (D-choice): `a and b` skips `b` when `a` is false,
`a or b` skips `b` when `a` is true — implemented as a conditional jump, so the
skip is visible in the assembly (no hidden work). This means logical `and`/`or`
get their own AST nodes and label-based codegen, distinct from bitwise `& |`.
Comparison chaining `a < b < c` is naturally rejected: it parses `(a<b) < c`,
a `bool < i32`, which the bool/i32 rule refuses.

Binding powers extend downward (tightest first, below bitwise `& | ^` = 10):
`< > <= >=` = 8, `== !=` = 6, `and` = 4, `or` = 2. `not` is unary (31).

## D9 — Lexical block scoping (2026-07-25)

A variable declared inside `{ }` (an `if`/`while`/`for` body) is released when
the block closes — its name and slot both go. Implemented by saving `nsyms` on
block entry and restoring it on exit, which the phase-2 symbol table was already
shaped for. Slots freed this way MAY be reused by later blocks (a peak-slot
counter tracks the max frame size). No shadowing of an outer name by an inner
`:=` for now — an inner redeclaration of a visible name is still an error
(revisit if shadowing proves wanted).

## D10 — `break` and `continue` (2026-07-25)

Included this phase. `break` jumps to the loop's end label, `continue` to its
head/step label. They are compile errors outside a loop (the codegen keeps a
stack of the enclosing loop's labels; empty stack → error). Two new keywords.

## D11 — Phase 3 lands in four bites (2026-07-25)

1. `bool` + `true`/`false` + comparisons + `and`/`or`/`not` — the condition
   machinery. Proof: comparison results as exit codes.
2. `if` / `else` + lexical block scope (D9).
3. `while` + `break`/`continue` (D10).
4. `for i in 0..n` — half-open range, `n` excluded (syntax ref), `i` scoped to
   the loop.

Then fizzbuzz. Since there is no output until phase 6, its proof is
exit-code-encoded: run the classic 1..N and accumulate a checksum into a
variable, exit its low 8 bits.

## D12 — i32 boundaries and division overflow (2026-12-13)

The unary-minus form `-2147483648` is the minimum i32 value. The lexer may
retain magnitude 2147483648 for this form, but that magnitude is not a valid
positive i32 expression. Thus `2147483648` and `-(2147483648)` are errors;
`(-2147483648)` is valid. Whitespace between the minus and digits is allowed.
Larger magnitudes are always rejected. Further unary negation wraps per D3.

D3 also applies to division: `INT_MIN / -1` wraps to INT_MIN, and
`INT_MIN % -1` is zero. Sign-extending i32 operands and dividing in 64 bits
avoids x86's 32-bit quotient overflow; the low 32 bits are the i32 result.
Division or remainder by zero still traps per D4. This specifies previously
uncovered boundaries without adding a new arithmetic mode.

## D13 — Range evaluation and temporary phase-3 statement results (2026-12-13)

`for i in start..end` evaluates start and end once, in that order, before the
loop. Both must be i32. The range is half-open and ascending; start >= end
performs zero iterations. Its i32 iterator lives only inside the loop and
obeys D9's no-shadowing rule. `continue` performs the increment before testing
the bound again; `break` skips it. The exclusive maximum i32 bound is safe:
the final increment reaches the bound without overflowing it.

Before functions, expression and assignment statements retain their existing
exit-code behavior. Control statements (`if`, loops) yield zero when they
finish; blocks are not expressions. Once `fn main` is present its explicit
return determines the program's exit code. Bare-statement sources remain
supported for legacy compiler tests.

## D14 — Scalar functions and program entry (2026-12-13)

All function signatures are collected before bodies are checked, so forward
calls and mutual recursion work without prototypes. Parameters and returns
currently support i32 and bool, plus void returns. Argument types, counts,
assignment types, and return types must match exactly. A void call can be used
as a statement, but not as a variable value or an operand.

Arguments are evaluated left to right. The SysV AMD64 convention passes the
first six scalar arguments in registers and further ones on the stack. Every
call site is aligned to 16 bytes, including calls inside other arguments or
binary expressions. All parameters have local stack homes and can be assigned.

Function-based programs require `fn main() -> i32` with no parameters. They
cannot contain top-level executable statements. Legacy bare-statement test
sources remain accepted separately, without rewriting established tests.
Non-void functions must demonstrably return on every path; at present this is
checked conservatively through returns and if/else branches, not loop proofs.

Typed i32/bool locals support explicit initialization and zero initialization.
Other scalar widths, floats, pointers, and aggregates remain future work.

## D15 — Addressable values and valid zero initialization (2026-12-13)

`&x` requires an addressable value: a variable, dereference, or an addressable
field/array element. Temporaries cannot be addressed. `p.*` requires a non-null
pointer with a non-void pointee. Pointer assignment and equality require the
same pointer type; integer conversions and pointer arithmetic are not implicit.

Zero initialization is permitted only if zero is a valid value of the whole
type. It cannot manufacture a null `*T`, directly or inside a struct or array.
Such values require explicit initialization. This resolves the interaction
between non-null pointers and the zero-initialization syntax; it is not a
lifetime proof. Dangling pointers remain possible under the manual-memory model.

## D16 — Aggregate layout, copies, and fixed-array bounds (2026-12-13)

Struct fields retain declaration order, with alignment before each field and
tail padding to the largest member alignment. Available field widths are
i32 (4 bytes), bool (1 byte), and pointer (8 bytes), plus nested aggregates.
Recursive pointers are permitted; recursive by-value types are rejected.
Named structs have distinct identities. There is no implicit aggregate equality.

Array elements are contiguous. Their type includes the length: `[2]i32` and
`[3]i32` are different types. Empty array literals require an expected array
type. A zero-length array has size zero; stack storage still supplies it an
address. Arrays never decay to pointers; `.ptr` is explicit. `.len` is i32
for the currently supported length range and still evaluates its base expression.

Array indices are i32. Negative indices and indices >= length trap using
`ud2` (SIGILL). All indexing currently uses debug bounds checks; the planned
`-release` mode is not implemented yet. Structs and arrays copy by value.
Compound assignments evaluate the destination address exactly once.

## D17 — Integer aggregate calls and results (2026-12-13)

The current i32/bool/pointer aggregates follow the INTEGER/MEMORY parts of the
[AMD64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/low-level-sys-info.tex):
up to two eightbytes use available integer registers; an aggregate that cannot
fit wholly in the remaining registers moves to the stack. Larger aggregates
use memory. Memory results take a hidden destination pointer in RDI and return
that pointer in RAX. Small results use RAX/RDX. Floating-point classification
is deferred until those types exist.

Each argument's value is captured from left to right, before subsequent
arguments can mutate its source. Aggregates and captured arguments use fixed
stack storage, never implicit heap allocation. Partial register chunks copy
only the object's actual bytes. C/assembly tests independently check calls in
both directions, layout, register exhaustion, memory results, and bool width.

The linked-list traversal test receives a C-created non-null sentinel chain
and an explicit count. Nullable list endings and a standalone Klin allocator
remain dependent on later optional/C-interop/library phases; zero initialization
does not create a null link to bypass D15.

## D18 — C declarations, exported symbols, and linking (2026-12-13)

`extern "c" fn` declares a fixed C prototype without a body. Calls use
`name@PLT`; the prototype must match the actual C function. `extern struct`
uses the existing C-compatible field layout. `export fn` exposes a global ELF
function symbol; unexported functions remain private to their object.

`--lib` emits assembly without a program entry point and permits sources
without a Klin main. It supports libraries, declaration-only sources, and
normal linking into a C program. It rejects top-level executable statements.
`_start` is reserved for the compiler's standalone entry.

Standalone programs declaring C functions emit a C main wrapper (or reuse an
exported main) and link with
the C driver (`cc program.s -o program`). The driver supplies libc, startup,
and the platform's dynamic linker. Returning through the C runtime preserves
stdio flushing and C process cleanup. Pure Klin programs retain the previous
`as`/`ld` entry path. The test runner reads a generated assembly marker to
select the appropriate linker.

The first libc checks use [puts](https://man7.org/linux/man-pages/man3/puts.3.html),
[strlen](https://man7.org/linux/man-pages/man3/strlen.3.html), and
[malloc/free](https://man7.org/linux/man-pages/man3/malloc.3.html).
C string buffers contain an explicit terminator. Klin strings are not
introduced or silently terminated by this phase. Fixed prototypes with
integer-class ABI types are supported; floating-point/SSE, varargs, function
pointers, and C++ linkage remain unsupported. C headers are not parsed.

## D19 — Fixed-width integers and explicit casts (2026-12-13)

All signed and unsigned 8/16/32/64-bit integer types have their specified size
and alignment. Operations require matching integer types; comparisons preserve
signedness. Arithmetic wraps to the operand width. Signed division truncates
toward zero; minimum / -1 wraps to minimum and minimum % -1 is zero, including
i64. Division by zero still traps. Shift counts are i32, masked to width - 1;
signed right shift preserves sign and unsigned right shift fills with zero.
There are no C-style integer promotions.

Decimal literals support width suffixes. Unsuffixed literals default to i32
unless an expected integer type is known from a declaration, argument, return,
or right-operand position. This types the literal directly and does not convert
an existing value. Suffixed literals keep their stated type and out-of-range
literals are rejected. `i64(value)` and similar numeric casts are explicit;
narrowing keeps low bits, widening uses source signedness, and bool casts
test for nonzero. Pointer/integer casts are rejected.

Character literals are u8, with the basic escapes `\0`, `\n`, `\r`, `\t`,
`\\`, and `\'`. Broader literal formats and floats remain later work.

## D20 — Nullable C pointer boundaries (2026-12-13)

The prerequisite subset `?*T` uses one pointer-sized value: zero means nothing,
and nonzero means a `*T`. A direct C pointer return must be declared optional.
Parameters may state a non-null contract where the API requires one, or `?*T`
where NULL is accepted, such as free.

`if pointer := optional { ... }` tests the full pointer width and introduces
the non-null payload only in its taken branch. D9's no-shadowing rule still
applies. `orelse` (below `or` in precedence) lazily supplies a non-null fallback;
`.!` unwraps or traps with SIGILL in the current debug-only mode. Optional
results must be used; `_ = expression` explicitly discards one. `nothing`
requires an expected optional pointer type. There is no integer truth coercion.

Optional wrapping uses an explicit type cast, e.g. `?*Node(&node)`. Pointer
reinterpretation uses the same Type(value) notation, e.g. `*i64(raw)` after a
successful check of `?*void`. An optional cannot be cast directly to a non-null
pointer. Raw pointer casts do not validate object size, alignment, initialization,
or lifetime; respecting those contracts remains the programmer's responsibility.
This is still the manual-memory model, not a memory-safety guarantee.

This subset enables malloc and nullable linked lists now. General `?T` for
non-pointer payloads remains dependent on the later tagged-union work.

## D21 — Slice descriptors, views, and bounds (2026-12-13)

`[]T` is a 16-byte aggregate, aligned to 8: a non-null element pointer at
offset 0 and a u64 element count at offset 8. `str` is the same type as
`[]u8`, not a distinct nominal type. The existing INTEGER-class aggregate
ABI passes a slice in two integer registers, or wholly on the stack when
registers are exhausted; results use RAX/RDX. C can use a struct containing
`T *ptr; uint64_t len;` with a matching prototype.

`array[..]` explicitly creates a view; arrays do not decay. `[a..b]`, `[a..]`,
`[..b]`, and `[..]` also work on slices. Endpoints are exclusive and empty
views at the end are valid. Copies copy the descriptor and share elements.
`.ptr` and `.len` cannot be assigned. Slice `.len` is u64; fixed-array `.len`
retains its existing i32 type. No implicit conversion of existing values is
introduced. Slices require an initializer, including when embedded in another
type, so zero initialization cannot manufacture a null non-optional pointer.

Indices and slice endpoints accept integer types of any width, without C
integer promotions. Debug mode checks negative signed values, indices less
than length, and `0 <= start <= end <= length`, using full 64-bit values.
Failure traps with SIGILL. `-release` omits those checks for both arrays and
slices. It preserves evaluation of the base and explicit bounds, once each,
from left to right; the base's pointer and length are captured before bounds
can mutate the source descriptor. Unchecked invalid access has no guarantee.
The same release flag omits the debug-only optional unwrap assertion, per
syntax.md. Checked optional bindings and orelse keep their runtime branches.

Views do not allocate or copy elements, and do not extend their lifetime.
Returning a view into expired stack storage or freeing its backing allocation
still violates the manual-memory contract. `[]void` has no elements to index
and is rejected; `[]u8` is the byte-buffer type.

## D22 — String bytes and value iteration (2026-12-13)

String literals produce str descriptors with UTF-8 source bytes and byte
lengths, after decoding basic byte escapes. Indexing and slicing count bytes,
not Unicode characters. An embedded \0 is part of the payload; no implicit
terminator is emitted. Empty literals still have a non-null storage address,
but their placeholder storage byte is not part of their zero-length payload.

Because str aliases mutable []u8 and v1 has no const type, each literal site
has separate writable static storage. Re-evaluating that site reuses its bytes;
assigning or passing a str copies only its descriptor. There is no implicit
heap allocation, concatenation, Unicode normalization, or lifetime extension.
Returning a literal is valid because its bytes have static lifetime. A C API
requiring a zero terminator still needs an explicit buffer or allocating copy;
the allocator-aware standard-library helper belongs to phase 13.

`for value in slice` captures the descriptor and count once and reads each
element as a value copy when its iteration starts. Changing the binding does
not assign the source element; mutations to future elements remain visible.
The binding has the element type and exists only inside the loop. Existing
no-shadowing rules apply. Lowering uses the existing while/step representation,
so break, continue, nested loops, and return retain their established meaning.

Integer ranges retain exclusive endpoints and evaluate their bound once.
Their endpoints now support matching integer types beyond i32. A bare
unsuffixed start literal can take the end's integer type, making
`for index in 0..text.len` use u64 without converting an existing i32.

## D23 — Tagged union values and layout (2026-12-13)

Each named union has distinct type identity and one or more uniquely named
variants. A variant has an anonymous record payload or void, matching the
forms in syntax.md. Record fields follow the existing struct rules, including
named initialization and non-null pointer requirements. Constructors use
`Name.Variant{ ... }`, including `Name.Empty{}` for void. Direct field access
on the union is rejected; matching selects the payload type.

Tags are declaration-order ordinals starting at zero. The smallest unsigned
tag type that holds every ordinal is used: u8 through 256 variants, then
u16 through 65536, otherwise u32. The tag starts at offset zero. Payload
storage begins at the next boundary of the largest payload alignment, fits
the largest payload, and receives tail padding to the union alignment.
The union alignment is the maximum of tag and payload alignment. Constructors
zero inactive storage and padding, then write the tag and active payload.
This is a tagged record layout, not a C untagged union.

Assignment, arrays, fields, and calls copy the complete value. The existing
integer-class aggregate ABI also applies to unions of the currently available
types. C interoperability requires the matching tag-plus-union C struct.
Recursive pointers and slices are permitted; by-value cycles are rejected.

Zero initialization selects the first variant. It is valid only when that
variant has void or a zero-initializable record payload; inactive pointer
variants do not prevent a valid empty first variant. Explicit construction
of a pointer-bearing active payload still requires initialized pointers.

## D24 — Exhaustive switches and arm scope (2026-12-13)

`switch` is a statement whose subject must have a union type. It captures
the complete subject value once. Each arm names a declared variant, may bind
its record payload, and has a single statement or braced block after `=>`.
Void variants have no value to bind. The payload binding is a local value
copy, with the exact anonymous record type of that variant. Its name and
locals are visible only in that arm; existing no-shadowing rules apply.
Different arms can reuse the same binding name. Pointer fields still share
their pointees under the manual-memory model.

Coverage is the set of this switch's explicitly named variants. Missing
variants are reported together in declaration order as `unhandled cases: ...`.
Unknown names report `no such variant`; repeated names report `duplicate case`.
An else arm covers the remaining declared variants, regardless of its textual
position. Multiple else arms are rejected, and else with no missing variants
reports `unreachable else`. Coverage state belongs to each switch, so nested
switches on the same union cannot affect each other's checks. Checking does
not assume the tag of a constant constructor or use a fixed-width coverage mask.

Dispatch chooses one arm and never falls through. Break and continue retain
their meaning for the enclosing loop; a switch itself is not a loop.
An exhaustive switch guarantees return only when every arm guarantees return.
The runtime rejects an out-of-range discriminant with SIGILL, including in
release mode and when else is present; else covers valid remaining variants.
Array/slice bounds and debug optional assertions keep their separate release
behavior. General optionals and error unions remain the next two phases.

## D25 — General optional values and narrowing (2026-12-13)

`?T` is the interned two-variant union `nothing: void, has: T`. General
optionals reuse union layout, copying, ABI, exhaustiveness, and return checks.
The tag is one byte, followed by alignment padding and the payload. `?*T`
retains its existing eight-byte null-pointer representation and now exposes
the same two variants to switch. Zero initialization always means nothing,
even when T itself contains non-null pointers. Nested optionals retain distinct
outer and inner states; `??*T` needs an outer tag to distinguish has(nothing).

Wrapping is explicit Type(value), for example `?i32(7)`, `?Point(Point{...})`,
or `?str(\"text\")`. The value must have exactly the payload type. Existing
values are never implicitly wrapped or unwrapped. An identity optional cast
copies its input; `?T(nothing)` constructs absence. Literals receive payload
context for integer widths and fixed-array elements. Wrapping an inner optional
explicitly constructs a present outer optional, including an absent inner one.

`if value := optional` binds a payload value copy only in the taken branch.
Zero, false, and empty payloads are still present. `orelse` evaluates its fallback
only for nothing, with exactly the payload type. `.!` checks presence in debug
and projects the payload; -release omits the absence assertion. Checked bindings,
orelse, presence comparisons with nothing, and switch still inspect the tag.
Invalid non-pointer optional tags trap when inspected, including in release.

Switch uses the same coverage checker for has/nothing, including pointer
optionals. Optional payload bindings can be scalars or aggregates. A void
payload has no bindable value; `?void(work())` represents successful completion
and still evaluates work. Every optional result is must-use unless captured,
handled, returned, or explicitly discarded. The existing no-shadowing rule and
manual pointer/lifetime contracts remain in force.

## D26 — Typed error results, propagation, and handlers (2026-12-14)

`T!E` requires a named error union E and is itself the union of `ok: T` and
E's variants. Success has ordinal zero; each error ordinal is E's ordinal
plus one. Layout and integer-class ABI use the existing union rules. Type
identity is interned by the exact T/E pair. Forward-declared error unions
are resolved before cloning their variants. `[]u8!E` is a result containing
a slice; parentheses allow nested type grouping such as `?(i32!E)`.

Success construction is `ok(value)` in an expected T!E context, or explicit
`T!E(value)`. `ok()` constructs successful void. Error construction is
explicit `T!E(E.Variant{...})`; existing values are never implicitly wrapped.
When T is itself E, explicit ok selects success and the typed cast selects
error construction. Switch binds ok's exact T, and each error's record type,
using the existing exhaustive checker. Every error result is must-use.

`try expression` requires an error result and a containing function returning
the same nominal E. On success it produces T. On failure it immediately returns
the corresponding error in the containing function's result layout, including
when the caller has a different success type or hidden memory return. The
source is evaluated and captured once; propagation copies the error payload
with adjusted offsets rather than copying an incompatible result container.

`expression else return`, else break/continue, and `else |error| { ... }`
handle an error locally. The bound error has type E and exists only in that
handler. Non-void handlers must transfer control on every path so no missing
success value can reach a use; void handlers may finish normally. Handlers
execute only for errors. Break/continue retain their enclosing-loop target.
Invalid result discriminants trap when inspected in both debug and release.
Cleanup on all these edges is the following defer phase.

## D27 — Lexical defer and cleanup edges (2026-12-14)

`defer call()` schedules a function call for exit from its current lexical
scope. Calls run in reverse declaration order. The expression and arguments
are evaluated at exit, so they observe values at cleanup time; names resolve
at the defer statement. Registration itself performs no call or runtime
allocation. A deferred call returning an optional or error result must be
handled in an explicit wrapper rather than silently violating must-use.

Scope fallthrough, return, break, continue, handler exits, and try propagation
emit exactly the cleanups reached on that path. Loop jumps clean only the
scopes inside their target loop. A single-statement switch arm has its own
cleanup scope. Defers after an early exit or inside a skipped branch do not
run. Return values are captured before cleanup, including scalar, aggregate,
optional, error, and hidden-memory results. Deferred argument expressions may
propagate explicitly with try; already-run later defers are not repeated.

Loop jumps discard temporary expression pushes only back to that loop's
entry depth, preserving temporaries owned by enclosing expressions. Re-emitted
deferred expressions get fresh loop labels. These rules also apply to an
else-continue/break handler nested in an expression. Cleanup is ordinary
generated control flow, not exception unwinding; process traps do not run it.
Scratch storage used by deferred argument scopes stays reserved until scope
exit. Optional/result constructors evaluate their payload before initializing
their destination, so scoped operand temporaries cannot overwrite a live tag.

## D28 — Local modules and public lookup (2026-12-14)

Each source file is one module. Imported files declare their canonical dotted
name, matching the import path. The entry file may omit a module header for
existing single-file sources. Imports may appear among top-level declarations;
all are resolved before type/function checking. The final path component is
the local namespace alias. Duplicate aliases and cyclic imports are errors.
Repeated transitive imports load one module and retain one nominal type identity.

`geo.point` maps to geo/point.kln. Explicit -I roots are searched first, then
the entry's project root (inferred from its declared path, or its directory).
There is no network/package lookup. Pub exposes functions, structs, and unions
to an importing module; declarations are private by default. Qualified lookup
does not rename source tokens or make names unqualified. An alias cannot be
shadowed by a local variable; builtin str remains usable as a type alongside
the std.str namespace. Private types cannot be named across a module boundary.

Declarations carry module identity. Startup main belongs only to the entry
module. Export remains the separate C-symbol mechanism; duplicate exported
symbols are rejected across modules. Library compilation supports imports.
Each Span carries its original source buffer, so imported-file diagnostics
print the correct path, line, text and caret. Token storage grows in the arena
instead of imposing the old 4096-token limit on a multi-file project.

## D29 — Configuration builtins and conditional declarations (2026-12-14)

@debug is bool and follows -release. @os and @arch are distinct platform-value
types; this backend reports .linux and .x86_64. The other named values in the
syntax reference remain usable for excluded platform branches, not as a claim
of new code-generation targets. Configuration conditions support typed equality,
inequality, bool literals, not, and/or. OS and architecture values cannot mix.

An if whose condition is wholly known and depends on configuration selects
its branch before checking that branch's declarations/statements. Else-if chains
continue that configuration selection. Ordinary if true remains an ordinary
checked if; this is conditional-compilation semantics, not an optimization pass
or general comptime. Conditions depending on runtime values remain runtime ifs.
Lexical scopes of selected function blocks remain intact.

Module-level configuration blocks select declarations and imports before
dependency loading. Excluded imports are not opened. Source spans retain their
original lines. Each file must independently balance braces, including excluded
text, so one file cannot accidentally complete another file's malformed body.

## D30 — Numeric bases, separators and block comments (2026-12-14)

Integer literals accept 0x, 0b and 0o prefixes, with the same explicit width
suffixes and range checks as decimal literals. An underscore must separate
two digits in the selected base. Prefixes require at least one digit, and an
invalid numeric digit cannot silently become a second token. Block comments
do not nest; embedded newlines still terminate statements and update spans.

## D31 — Float operations, casts and SysV SSE (2026-12-14)

f32/f64 are IEEE binary32/binary64. Unsuffixed decimal float literals default
to f64 and accept contextual f32, like integer literals accept integer context.
Suffixes force a type; existing values have no implicit conversion. Arithmetic
and comparisons follow SSE/IEEE behavior, including unordered NaNs and signed
zero. Integer-only operators reject floats. Decimal exponents are supported.

Float-to-integer casts check finite input and the destination interval
[minimum, maximum+1), then truncate toward zero. Invalid conversions trap in
both modes. Float-to-bool treats either zero as false, NaN as true. Other
numeric casts use the normal floating-point rounding environment.

All SysV eightbytes are classified recursively. INTEGER dominates SSE; register
pools and return sequences are independent. Aggregate assignment rolls back
entirely if either argument register pool is exhausted. Large values retain
MEMORY passing. Float values inside the compiler's expression evaluation use
raw bits in rax, moving to SSE registers for operations and ABI boundaries.

## D32 — Explicit standard arena (2026-12-14)

std.arena uses libc malloc/free with linked blocks and a caller-owned Arena.
The zero-initialized Arena is ready to use, with a default 4096-byte block.
alloc accepts an explicit byte size and power-of-two alignment from 1 to 16.
Its 32-byte header area preserves malloc's 16-byte data alignment on this target.
Invalid alignment, size overflow and allocation failure return nothing. A zero
request reserves one backing byte but bytes returns a zero-length descriptor.
Storage remains stable until release, which frees every block and resets head;
release may be repeated and the Arena may be reused. No reset invalidates
individual allocations implicitly. Slice construction uses a private C-layout
descriptor with pointer/u64 length; no new language builtins are introduced.

## D33 — Minimal libc-backed library and real tool (2026-12-14)

std.str wraps byte comparisons/copies and explicitly allocated C strings.
std.fmt uses simple decimal integer division and libc strfromf/strfromd for
round-trip precision, with an explicit arena for every output string. This
avoids adding C varargs to the language. The target library is glibc 2.25+.

std.io wraps POSIX descriptor reads/writes and fixed-signature fopen/fileno/
fclose for file ownership. It exposes typed errors, retries EINTR, completes
partial writes and preserves errno. Paths containing zero bytes are rejected.
close_checked reports errors; void close is explicit best-effort defer cleanup.
read_all has an explicit size limit and consumes one probe byte on excess input.
Growing buffers live in the supplied arena until release.

tools/klin_stats.kln is the phase-13 proof: a complete stdin CLI using arenas,
typed I/O errors, formatting and defer. Tests cover normal/empty/binary input
and descriptor failures, alongside independent libc fault-injection fixtures.

## D34 — Self-host foundation and lexer parity (2026-12-14)

The selfhost/ port uses ordinary Klin modules and the standard library. Scalar
kind identifiers remain the same as the C compiler and are named by simple
functions, since v1 has no enum or global-constant declaration. Nullable fields
are explicit optionals; token storage grows in an arena. A two-element array
and ordinary pointer reinterpretation determine record stride without adding a
sizeof builtin. The lexer probe is test tooling, not a finished compiler.

The independent oracle includes the C lexer in a test executable and compares
every token field, decoded bytes, source coordinates and error/caret output
with the Klin lexer. Coverage includes the full source corpus, growth beyond
4096 tokens, malformed numerics and NUL rejection. This revealed a C diagnostic
offset bug: float exponent/fraction digit errors now point at the digit position
instead of the beginning of the numeric literal.

## D35 — Self-host type and ABI core (2026-12-14)

The Klin port keeps the C compiler's primitive identities and interning rules.
It explicitly models optional references, compiler scopes and AST metadata in
one shared module to avoid import cycles. Arena factories determine record
stride with ordinary two-element arrays and initialize every object before use.
Record/union/array layouts, nullable-pointer optimization and error-result tag
construction follow the same algorithms as the C compiler. ABI classification
and independent INTEGER/SSE register allocation are also ported.

Independent C oracle probes compare the resulting metadata and register/stack
locations in debug/release, including recursive pointers, forbidden by-value
cycles, overflow, type limits, zero arrays, nested optionals and result unions.
These probes establish component parity; parser/backend and actual bootstrap
are still required before claiming self-host completion.

## D36 — Self-host declaration and body parser parity (2026-12-14)

The declaration/type parser and the mutually recursive expression/statement
parser are now Klin code. Module loading is a separate upcoming layer. Parser
oracles compare complete AST structure, source coordinates, frame slots,
call-argument captures, return snapshots, string identifiers and cleanup chains
in debug, release and library modes. A full corpus comparison also checks
diagnostic messages and carets. This is component validation, not bootstrap.

The C parameter collector now initializes both register-index array entries,
including entries unused by the ABI, so debug inspection does not read
uninitialized metadata. The Klin representation initializes every record.
Contextual float parsing takes the token's source span, preserving imported
literal text when the loader later combines several source buffers.

## D37 — Loader parity and typed output buffer (2026-12-14)

The Klin loader preserves token ownership and each file's source span, caches
modules and rejects cycles. It selects top-level configuration before opening
imports, and keeps explicit -I roots ahead of the inferred entry root. CLI and
file access use fixed libc signatures. Sources above the i32 span/index limit
are explicitly rejected rather than overflowing source coordinates.

Assembly output uses a growing arena buffer and a typed argument union, with
ordinary {} placeholders. Literal assembly percent signs require no escaping.
All output remains in memory until parsing/code generation succeeds. Probe
tests compare complete project ASTs and exact output bytes with independent C.

Porting exposed a release-mode float-cast bug: the bounds-check helper had
also suppressed mandatory numeric conversion checks. An unconditional assertion
helper now guards finite/range checks in both modes, while index checks retain
their existing debug-only policy. Existing float trap cases run in both modes.

## D38 — Completed self-host bootstrap and publication checkpoint (2026-12-14)

The full AST backend and compiler entry/output path are Klin code. The only C
bridge is main(argc,argv) forwarding to klin_main. Native compilation performs
lexing, loading, checking and assembly emission without calling a C engine.
Output is buffered until compilation succeeds; output errors are reported.

make bootstrap verifies byte-identical stage1, stage2 and stage3 assembly for
both debug and release compiler builds. The native debug stage2 runs the full
suite in an isolated workspace with make -o klinc. Source enumeration follows
command-line symlink roots and rejects an empty corpus, preventing a bootstrap
sandbox from silently skipping parity tests. C remains the independent oracle
and initial bootstrap; it is still buildable with cc src/*.c -o klinc.

A successful bootstrap checks reproducibility for the covered inputs.
The language still relies on manual memory management.
