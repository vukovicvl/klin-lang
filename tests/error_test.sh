#!/bin/sh
set -eu
unset KLIN_ERROR_MODE
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-errors.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
cat > "$work/library.kln" <<'EOF'
union Failure { Missing: void, Code: { value: i32 } }
extern "c" fn c_find(present: bool) -> i32!Failure
export fn klin_small(present: bool, value: i32) -> i32!Failure {
    if present { return ok(value) }
    return i32!Failure(Failure.Code{value: 9})
}
export fn klin_wide(present: bool) -> i64!Failure {
    value := try klin_small(present, 7)
    return ok(i64(value) + 4294967296)
}
export fn klin_try_arg(result: i32!Failure) -> i64!Failure {
    value := try result
    return ok(i64(value))
}
export fn klin_text(present: bool) -> str!Failure {
    value := try klin_small(present, 7)
    return ok("Klin")
}
export fn klin_large(present: bool) -> [6]i32!Failure {
    value := try klin_small(present, 7)
    return ok([value, 2, 3, 4, 5, 6])
}
export fn klin_handle(result: i32!Failure) -> i32 {
    value := result else return -1
    return value
}
export fn klin_consume(result: i64!Failure) -> i64 {
    switch result {
        ok value => return value
        Missing => return -1i64
        Code error => return i64(error.value)
    }
}
export fn klin_many(a: i64, b: i64, c: i64, d: i64, e: i64, result: i64!Failure, z: i64) -> i64 {
    return a + 2*b + 3*c + 4*d + 5*e + klin_consume(result) + 10*z
}
export fn klin_void() -> void!Failure { return ok() }
export fn klin_call_c() -> i32 {
    first := c_find(true) else return 1
    if first != 7 { return 2 }
    second := c_find(false) else |error| {
        switch error {
            Missing => return 3
            Code code => return code.value
        }
    }
    return second
}
EOF
awk 'BEGIN {
    print "union Many {"
    for(i=0;i<256;i++) printf "E%d: void\n",i
    print "}"
    print "export fn klin_tag() -> i32!Many { return i32!Many(Many.E255{}) }"
    print "export fn klin_tag_wide() -> i64!Many { value := try klin_tag()\nreturn ok(i64(value))\n}"
    print "export fn klin_tag_case(value: i32!Many) -> i32 { switch value {"
    print "ok number => return number\nE255 => return 255\nelse => return 0\n} }"
}' > "$work/wide.kln"
cat > "$work/caller.c" <<'EOF'
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint8_t tag; union { int32_t ok; int32_t code; } value; } R32;
typedef struct { uint8_t tag; union { int64_t ok; int32_t code; } value; } R64;
typedef struct { unsigned char *ptr; uint64_t len; } Text;
typedef struct { uint8_t tag; union { Text ok; int32_t code; } value; } RText;
typedef struct { uint8_t tag; union { int32_t ok[6]; int32_t code; } value; } RLarge;
typedef struct { uint16_t tag; int32_t value; } RTag;
typedef struct { uint16_t tag; int64_t value; } RTagWide;
_Static_assert(sizeof(R32)==8 && offsetof(R32,value)==4, "small result");
_Static_assert(sizeof(R64)==16 && offsetof(R64,value)==8, "wide result");
_Static_assert(sizeof(RText)==24 && sizeof(RLarge)==28, "memory result");
_Static_assert(sizeof(RTag)==8 && offsetof(RTag,value)==4, "widened result tag");
extern R32 klin_small(bool,int32_t);
extern R64 klin_wide(bool);
extern R64 klin_try_arg(R32);
extern RText klin_text(bool);
extern RLarge klin_large(bool);
extern int32_t klin_handle(R32);
extern int64_t klin_consume(R64);
extern int64_t klin_many(int64_t,int64_t,int64_t,int64_t,int64_t,R64,int64_t);
extern R32 klin_void(void);
extern int32_t klin_call_c(void);
extern RTag klin_tag(void);
extern RTagWide klin_tag_wide(void);
extern int32_t klin_tag_case(RTag);
R32 c_find(bool present) { return (R32){present ? 0 : 2, {.ok=present ? 7 : 9}}; }
static int check_registers(void) {
    R32 small=klin_small(true,-7), error=klin_small(false,7);
    if(small.tag || small.value.ok!=-7 || error.tag!=2 || error.value.code!=9) return 1;
    R64 wide=klin_wide(true), wide_error=klin_wide(false);
    if(wide.tag || wide.value.ok!=INT64_C(4294967303) || wide_error.tag!=2 || wide_error.value.code!=9) return 2;
    if(klin_handle(small)!=-7 || klin_handle(error)!=-1 || klin_consume(wide_error)!=9) return 3;
    if(klin_many(1,2,3,4,5,(R64){0,{.ok=7}},9)!=152) return 4;
    if(klin_void().tag || klin_call_c()!=9) return 5;
    return 0;
}
static int check_memory(void) {
    RText text=klin_text(true), error=klin_text(false);
    if(text.tag || text.value.ok.len!=4 || memcmp(text.value.ok.ptr,"Klin",4)) return 6;
    if(error.tag!=2 || error.value.code!=9) return 7;
    RLarge large=klin_large(true), failure=klin_large(false);
    if(large.tag || large.value.ok[0]!=7 || large.value.ok[5]!=6 || failure.tag!=2 || failure.value.code!=9) return 8;
    RTag tag=klin_tag();
    RTagWide wide=klin_tag_wide();
    if(tag.tag!=256 || wide.tag!=256 || klin_tag_case(tag)!=255) return 9;
    return 0;
}
int main(void) {
    const char *mode=getenv("KLIN_ERROR_MODE");
    if(mode) {
        if(*mode=='t') { (void)klin_try_arg((R32){3,{.ok=0}}); return 0; }
        if(*mode=='h') return klin_handle((R32){3,{.ok=0}});
        if(*mode=='s') return (int)klin_consume((R64){3,{.ok=0}});
        return klin_tag_case((RTag){65535,0});
    }
    int status=check_registers();
    return status ? status : check_memory();
}
EOF
printf 'Klin\n' > "$work/input"
for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags tests/cases/0661_array_handler_lifetime.kln -o "$work/array.s"
    as "$work/array.s" -o "$work/array.o"
    ld "$work/array.o" -o "$work/array"
    tests/tmp/check_exit 42 "$work/array"
    ./klinc $flags --lib "$work/library.kln" -o "$work/$mode.s"
    ./klinc $flags --lib "$work/wide.kln" -o "$work/wide-$mode.s"
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/$mode.s" "$work/wide-$mode.s" -o "$work/$mode"
    tests/tmp/check_exit 0 "$work/$mode"
    for invalid in t h s w; do
        KLIN_ERROR_MODE=$invalid tests/tmp/check_exit signal:SIGILL "$work/$mode"
    done
    ./klinc $flags examples/checked_read.kln -o "$work/read-$mode.s"
    ${CC:-cc} "$work/read-$mode.s" -o "$work/read-$mode"
    tests/tmp/check_exit 5 "$work/read-$mode" < "$work/input"
    tests/tmp/check_exit 0 "$work/read-$mode" < /dev/null
    tests/tmp/check_exit 1 "$work/read-$mode" <&-
done
echo 'all error checks passed (C ABI, try propagation, memory results, tag widening, checked I/O)'
