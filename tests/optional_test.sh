#!/bin/sh
set -eu
unset KLIN_OPTIONAL_MODE
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-optionals.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
cat > "$work/library.kln" <<'EOF'
extern "c" fn c_optional(present: bool, value: i32) -> ?i32
extern "c" fn c_optional_text() -> ?str
export fn klin_number(present: bool, value: i32) -> ?i32 {
    if present { return ?i32(value) }
    return nothing
}
export fn klin_narrow(maybe: ?i32) -> i32 {
    if value := maybe { return value }
    return -1
}
export fn klin_fallback(maybe: ?i32) -> i32 { return maybe orelse 9 }
export fn klin_switch(maybe: ?i32) -> i32 {
    switch maybe {
        nothing => return -1
        has value => return value
    }
}
export fn klin_bool(maybe: ?bool) -> i32 {
    if value := maybe { if value { return 1 }
        return 2
    }
    return 3
}
export fn klin_text(present: bool) -> ?str {
    if present { return ?str("Klin") }
    return nothing
}
export fn klin_text_len(maybe: ?str) -> u64 {
    if text := maybe { return text.len }
    return 99u64
}
export fn klin_large(present: bool) -> ?[6]i32 {
    if present { return ?[6]i32([1, 2, 3, 4, 5, 6]) }
    return nothing
}
export fn klin_large_sum(maybe: ?[6]i32) -> i32 {
    if values := maybe {
        total := 0
        for value in values[..] { total += value }
        return total
    }
    return -1
}
export fn klin_nested() -> ??i32 { return ??i32(?i32(nothing)) }
export fn klin_nested_pointer() -> ??*i32 { return ??*i32(?*i32(nothing)) }
fn work() { }
export fn klin_void() -> ?void { return ?void(work()) }
export fn klin_pointer(maybe: ?*i32) -> ?*i32 { return maybe }
export fn klin_many(a: i64, b: i64, c: i64, d: i64, e: i64, maybe: ?i64, z: i64) -> i64 {
    return a + 2*b + 3*c + 4*d + 5*e + (maybe orelse 0i64) + 10*z
}
export fn klin_call_c() -> i32 {
    if value := c_optional(true, 7) {
        if value != 7 { return 1 }
    } else { return 2 }
    if text := c_optional_text() { return i32(text.len) }
    return 3
}
EOF
cat > "$work/caller.c" <<'EOF'
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint8_t tag; int32_t value; } O32;
typedef struct { uint8_t tag; int64_t value; } O64;
typedef struct { uint8_t tag; bool value; } OBool;
typedef struct { unsigned char *ptr; uint64_t len; } Text;
typedef struct { uint8_t tag; Text value; } OText;
typedef struct { uint8_t tag; int32_t value[6]; } OLarge;
typedef struct { uint8_t tag; O32 value; } ONested;
typedef struct { uint8_t tag; int32_t *value; } ONestedPointer;
typedef struct { uint8_t tag; } OVoid;
_Static_assert(sizeof(O32) == 8 && offsetof(O32, value) == 4, "optional i32");
_Static_assert(sizeof(O64) == 16 && offsetof(O64, value) == 8, "optional i64");
_Static_assert(sizeof(OBool) == 2 && sizeof(OVoid) == 1, "small optionals");
_Static_assert(sizeof(OText) == 24 && offsetof(OText, value) == 8, "optional str");
_Static_assert(sizeof(OLarge) == 28 && sizeof(ONested) == 12, "nested/array optionals");
_Static_assert(sizeof(ONestedPointer) == 16, "outer optional pointer has a tag");
extern O32 klin_number(bool, int32_t);
extern int32_t klin_narrow(O32);
extern int32_t klin_fallback(O32);
extern int32_t klin_switch(O32);
extern int32_t klin_bool(OBool);
extern OText klin_text(bool);
extern uint64_t klin_text_len(OText);
extern OLarge klin_large(bool);
extern int32_t klin_large_sum(OLarge);
extern ONested klin_nested(void);
extern ONestedPointer klin_nested_pointer(void);
extern OVoid klin_void(void);
extern int32_t *klin_pointer(int32_t *);
extern int64_t klin_many(int64_t,int64_t,int64_t,int64_t,int64_t,O64,int64_t);
extern int32_t klin_call_c(void);
O32 c_optional(bool present, int32_t value) { return (O32){present ? 1 : 0, value}; }
OText c_optional_text(void) {
    static unsigned char text[] = {'a', 0, 'b'};
    return (OText){1, {text, 3}};
}
static int check_scalars(void) {
    O32 absent = klin_number(false, 7);
    O32 present = klin_number(true, 0);
    if (absent.tag || present.tag != 1 || present.value != 0) return 1;
    if (klin_narrow(absent) != -1 || klin_narrow(present) != 0 ||
        klin_narrow((O32){1, -7}) != -7) return 2;
    if (klin_fallback(absent) != 9 || klin_fallback(present) != 0 ||
        klin_switch((O32){1, 7}) != 7 || klin_switch(absent) != -1) return 3;
    if (klin_bool((OBool){1, false}) != 2 || klin_bool((OBool){0, false}) != 3) return 4;
    if (klin_many(1, 2, 3, 4, 5, (O64){1, 7}, 9) != 152) return 5;
    int32_t value = 9;
    if (klin_pointer(&value) != &value || klin_pointer(NULL) != NULL) return 6;
    return 0;
}
static int check_aggregates(void) {
    OText text = klin_text(true);
    if (text.tag != 1 || text.value.len != 4 || memcmp(text.value.ptr, "Klin", 4)) return 7;
    if (klin_text_len(text) != 4 || klin_text_len(klin_text(false)) != 99) return 8;
    OLarge large = klin_large(true);
    if (large.tag != 1 || klin_large_sum(large) != 21 || klin_large_sum(klin_large(false)) != -1) return 9;
    ONested nested = klin_nested();
    ONestedPointer pointer = klin_nested_pointer();
    if (nested.tag != 1 || nested.value.tag || pointer.tag != 1 || pointer.value != NULL) return 10;
    if (klin_void().tag != 1 || klin_call_c() != 3) return 11;
    return 0;
}
int main(void) {
    const char *mode = getenv("KLIN_OPTIONAL_MODE");
    if (mode) {
        if (*mode == 'i') return klin_narrow((O32){2, 7});
        if (*mode == 'o') return klin_fallback((O32){2, 7});
        return klin_switch((O32){2, 7});
    }
    int status = check_scalars();
    return status ? status : check_aggregates();
}
EOF
for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags --lib "$work/library.kln" -o "$work/$mode.s"
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/$mode.s" -o "$work/$mode"
    tests/tmp/check_exit 0 "$work/$mode"
    for invalid in i o s; do
        KLIN_OPTIONAL_MODE=$invalid tests/tmp/check_exit signal:SIGILL "$work/$mode"
    done
    ./klinc $flags examples/find_max.kln -o "$work/max-$mode.s"
    as "$work/max-$mode.s" -o "$work/max-$mode.o"
    ld "$work/max-$mode.o" -o "$work/max-$mode"
    tests/tmp/check_exit 9 "$work/max-$mode"
done
cat > "$work/unwrap.kln" <<'EOF'
export fn checked(value: ?i32) -> i32 { return value.! }
EOF
./klinc --lib "$work/unwrap.kln" -o "$work/debug-unwrap.s"
./klinc --lib -release "$work/unwrap.kln" -o "$work/release-unwrap.s"
grep -q 'ud2' "$work/debug-unwrap.s"
if grep -q 'ud2' "$work/release-unwrap.s"; then
    echo 'FAIL optionals: release retained unwrap assertion'
    exit 1
fi
echo 'all optional checks passed (C ABI, scalar/aggregate/nested values, NULL optimization, invalid tags)'
