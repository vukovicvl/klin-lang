#!/bin/sh
# Exercise real external/exported symbols; no assembly alias substitution.
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-c-interop.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/library.kln" <<'EOF'
extern "c" fn abs(value: i32) -> i32
extern struct Pair { x: i32, y: i32 }
extern "c" fn c_double(value: Pair) -> Pair
export fn absolute_sum(first: i32,second: i32) -> i32 { return abs(first)+abs(second) }
export fn flip_and_double(value: Pair) -> Pair { return c_double(Pair{x:value.y,y:value.x}) }
fn private_helper() -> i32 { return 99 }
EOF
./klinc --lib "$work/library.kln" -o "$work/library.s"
as "$work/library.s" -o "$work/library.o"
nm -g --defined-only "$work/library.o" > "$work/symbols"
grep -q ' absolute_sum$' "$work/symbols"
grep -q ' flip_and_double$' "$work/symbols"
if grep -Eq ' (main|_start|private_helper)$' "$work/symbols"; then
    echo 'FAIL C interop: private or entry symbol leaked from library mode'
    exit 1
fi
cat > "$work/caller.c" <<'EOF'
typedef struct { int x, y; } Pair;
extern int absolute_sum(int,int);
extern Pair flip_and_double(Pair);
Pair c_double(Pair value) { return (Pair){2*value.x,2*value.y}; }
int main(void) {
    if (absolute_sum(-3,-4) != 7) return 1;
    Pair value = flip_and_double((Pair){3,4});
    if (value.x != 8 || value.y != 6) return 2;
    return 0;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/library.o" -o "$work/caller"
tests/tmp/check_exit 0 "$work/caller"

cat > "$work/output.kln" <<'EOF'
extern "c" fn putchar(value: i32) -> i32
fn main() -> i32 {
    if putchar(75) < 0 { return 1 }
    if putchar(10) < 0 { return 2 }
    return 0
}
EOF
./klinc "$work/output.kln" -o "$work/output.s"
${CC:-cc} "$work/output.s" -o "$work/output"
tests/tmp/check_exit 0 "$work/output" > "$work/actual"
printf 'K\n' > "$work/expected"
cmp "$work/actual" "$work/expected"

cat > "$work/puts.kln" <<'EOF'
extern "c" fn puts(text: *u8) -> i32
extern "c" fn strlen(text: *u8) -> u64
fn main() -> i32 {
    text: [5]u8 = ['K','l','i','n','\0']
    if strlen(text.ptr) != 4u64 { return 1 }
    if puts(text.ptr) < 0 { return 2 }
    return 0
}
EOF
./klinc "$work/puts.kln" -o "$work/puts.s"
${CC:-cc} "$work/puts.s" -o "$work/puts"
tests/tmp/check_exit 0 "$work/puts" > "$work/actual"
printf 'Klin\n' > "$work/expected"
cmp "$work/actual" "$work/expected"

cat > "$work/integers.kln" <<'EOF'
extern struct Mixed { first: i8, second: u16, wide: i64, tail: u8 }
extern "c" fn c_round(value: Mixed) -> Mixed
extern "c" fn c_integers(a: i8,b: u8,c: i16,d: u16,e: i32,f: u32,g: i64,h: u64) -> i64
extern "c" fn c_i8() -> i8
export fn integer_round(a: i8,b: u8,c: i16,d: u16,e: i32,f: u32,g: i64,h: u64) -> i64 {
    return c_integers(a,b,c,d,e,f,g,h)
}
export fn aggregate_round(value: Mixed) -> Mixed { return c_round(value) }
export fn narrow_signed() -> i64 { return i64(c_i8()) }
EOF
./klinc --lib "$work/integers.kln" -o "$work/integers.s"
cat > "$work/integers.c" <<'EOF'
#include <stdint.h>
#include <stddef.h>
typedef struct { int8_t first; uint16_t second; int64_t wide; uint8_t tail; } Mixed;
_Static_assert(offsetof(Mixed, second) == 2 && offsetof(Mixed, wide) == 8, "integer padding");
_Static_assert(offsetof(Mixed, tail) == 16 && sizeof(Mixed) == 24, "integer tail padding");
extern int64_t integer_round(int8_t,uint8_t,int16_t,uint16_t,int32_t,uint32_t,int64_t,uint64_t);
extern Mixed aggregate_round(Mixed);
extern int64_t narrow_signed(void);
int64_t c_integers(int8_t a,uint8_t b,int16_t c,uint16_t d,int32_t e,uint32_t f,int64_t g,uint64_t h) {
    if (a != INT8_MIN || b != UINT8_MAX || c != INT16_MIN || d != UINT16_MAX) return -1;
    if (e != -7 || f != UINT32_MAX || g != INT64_MIN || h != UINT64_MAX) return -2;
    return INT64_C(4294967303);
}
Mixed c_round(Mixed value) { value.wide += 1; return value; }
int8_t c_i8(void) { return INT8_MIN; }
int main(void) {
    if (integer_round(INT8_MIN,UINT8_MAX,INT16_MIN,UINT16_MAX,-7,UINT32_MAX,INT64_MIN,UINT64_MAX) != INT64_C(4294967303)) return 1;
    Mixed value = aggregate_round((Mixed){-1,65535,INT64_C(4294967296),255});
    if (value.first != -1 || value.second != 65535 || value.wide != INT64_C(4294967297) || value.tail != 255) return 2;
    if (narrow_signed() != INT8_MIN) return 3;
    return 0;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/integers.c" "$work/integers.s" -o "$work/integers"
tests/tmp/check_exit 0 "$work/integers"

cat > "$work/nullable.kln" <<'EOF'
extern struct Nullable { pointer: ?*i64, tag: i32 }
extern "c" fn c_lookup(found: bool,value: *i64) -> ?*i64
extern "c" fn c_upper() -> ?*void
export fn optional_read(value: ?*i64) -> i64 {
    if pointer := value { return pointer.* }
    return -1i64
}
export fn optional_echo(value: ?*i64) -> ?*i64 { return value }
export fn lookup_read(found: bool,value: *i64) -> i64 {
    if pointer := c_lookup(found,value) { return pointer.* }
    return -1i64
}
export fn upper_present() -> bool {
    if pointer := c_upper() { return true }
    return false
}
export fn record_read(value: Nullable) -> i64 {
    if pointer := value.pointer { return pointer.*+i64(value.tag) }
    return i64(value.tag)
}
EOF
./klinc --lib "$work/nullable.kln" -o "$work/nullable.s"
cat > "$work/nullable.c" <<'EOF'
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct { int64_t *pointer; int tag; } Nullable;
_Static_assert(sizeof(Nullable) == 16 && offsetof(Nullable, tag) == 8, "nullable pointer ABI");
extern int64_t optional_read(int64_t *);
extern int64_t *optional_echo(int64_t *);
extern int64_t lookup_read(bool,int64_t *);
extern bool upper_present(void);
extern int64_t record_read(Nullable);
int64_t *c_lookup(bool found,int64_t *value) { return found ? value : NULL; }
/* Opaque, never dereferenced: catches a presence test that loses high bits. */
void *c_upper(void) { return (void *)(uintptr_t)UINT64_C(4294967296); }
int main(void) {
    int64_t value = INT64_C(4294967303);
    if (optional_read(NULL) != -1 || optional_read(&value) != value) return 1;
    if (optional_echo(NULL) != NULL || optional_echo(&value) != &value) return 2;
    if (lookup_read(false,&value) != -1 || lookup_read(true,&value) != value) return 3;
    if (!upper_present()) return 4;
    if (record_read((Nullable){NULL,7}) != 7 || record_read((Nullable){&value,7}) != value+7) return 5;
    return 0;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/nullable.c" "$work/nullable.s" -o "$work/nullable"
tests/tmp/check_exit 0 "$work/nullable"

cat > "$work/allocation.kln" <<'EOF'
extern "c" fn malloc(size: u64) -> ?*void
extern "c" fn free(pointer: ?*void)
fn main() -> i32 {
    failed := malloc(18446744073709551615u64)
    if pointer := failed { free(failed)
        return 1 }
    free(failed)
    memory := malloc(8)
    if pointer := memory {
        value := *u64(pointer)
        value.* = 18446744073709551615u64
        result := value.* == 18446744073709551615u64
        free(memory)
        if result { return 0 }
        return 2
    }
    return 3
}
EOF
./klinc "$work/allocation.kln" -o "$work/allocation.s"
${CC:-cc} "$work/allocation.s" -o "$work/allocation"
tests/tmp/check_exit 0 "$work/allocation"

printf '1\n' > "$work/not_a_library.kln"
if ./klinc --lib "$work/not_a_library.kln" -o "$work/invalid.s" 2> "$work/error"; then
    echo 'FAIL C interop: library mode accepted top-level executable statements'
    exit 1
fi
grep -q 'library mode requires declarations' "$work/error"
printf 'extern "c" fn abs(value: i32) -> i32\n' > "$work/declarations.kln"
./klinc --lib "$work/declarations.kln" -o "$work/declarations.s"
as "$work/declarations.s" -o "$work/declarations.o"
if nm -g --defined-only "$work/declarations.o" 2>/dev/null | grep -Eq ' (main|_start)$'; then
    echo 'FAIL C interop: declaration-only library emitted an entry point'
    exit 1
fi
echo 'all C interop checks passed (extern/export, integer ABI, NULL, malloc/free, stdout)'
