#!/bin/sh
# Tagged records are independently defined by C; no assembly symbol rewriting.
set -eu
unset KLIN_UNION_MODE
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-unions.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/library.kln" <<'EOF'
union Value { Empty: void, Pair: { x: i32, y: i32 }, Wide: { x: i64 } }
union Large { Empty: void, Data: { values: [6]i32 } }
union Tiny { Empty: void, Bytes: { a: u8, b: u8, c: u8 } }
struct Envelope { marker: u8, value: Value, tail: i32 }
extern "c" fn c_pair(x: i32, y: i32) -> Value
extern "c" fn c_score(value: Value) -> i64
extern "c" fn c_large(a: i32, b: i32, c: i32, d: i32, e: i32, f: i32) -> Large
extern "c" fn c_rollback(a: i64, b: i64, c: i64, d: i64, e: i64, value: Value, z: i64) -> i64
extern "c" fn c_envelope(value: Envelope) -> Envelope
export fn klin_score(value: Value) -> i64 {
    switch value {
        Empty => return 0
        Pair pair => return i64(pair.x) + 2*i64(pair.y)
        Wide wide => return wide.x
    }
}
export fn klin_only_pair(value: Value) -> i64 {
    switch value {
        Pair pair => return i64(pair.x) + 2*i64(pair.y)
        else => return 0
    }
}
export fn klin_pair(x: i32, y: i32) -> Value { return Value.Pair{x: x, y: y} }
export fn klin_wide(x: i64) -> Value { return Value.Wide{x: x} }
export fn klin_empty() -> Value { return Value.Empty{} }
export fn klin_initialize_empty(value: *Value) { value.* = Value.Empty{} }
export fn klin_large(a: i32, b: i32, c: i32, d: i32, e: i32, f: i32) -> Large {
    return Large.Data{values: [a, b, c, d, e, f]}
}
export fn klin_sum_large(value: Large) -> i32 {
    switch value {
        Empty => return 0
        Data data => {
            total := 0
            for number in data.values[..] { total += number }
            return total
        }
    }
}
export fn klin_rollback(a: i64, b: i64, c: i64, d: i64, e: i64, value: Value, z: i64) -> i64 {
    return a + 2*b + 3*c + 4*d + 5*e + klin_score(value) + 10*z
}
export fn klin_envelope(value: Envelope) -> Envelope {
    return Envelope{marker: value.marker + 1, value: value.value, tail: value.tail + 2}
}
export fn klin_tiny(a: u8, b: u8, c: u8) -> Tiny { return Tiny.Bytes{a: a, b: b, c: c} }
export fn klin_tiny_score(value: Tiny) -> i32 {
    switch value {
        Empty => return 0
        Bytes bytes => return i32(bytes.a) + 2*i32(bytes.b) + 3*i32(bytes.c)
    }
}
export fn klin_calls_c() -> i32 {
    pair := c_pair(3, 4)
    if klin_score(pair) != 11i64 { return 1 }
    if c_score(Value.Wide{x: 4294967303i64}) != 4294967303i64 { return 2 }
    large := c_large(1, 2, 3, 4, 5, 6)
    if klin_sum_large(large) != 21 { return 3 }
    if c_rollback(1, 2, 3, 4, 5, pair, 9) != 156i64 { return 4 }
    envelope := c_envelope(Envelope{marker: 3u8, value: Value.Empty{}, tail: 4})
    if envelope.marker != 4u8 or envelope.tail != 6 or klin_score(envelope.value) != 17i64 { return 5 }
    return 0
}
EOF

awk 'BEGIN {
    print "union WideTag {"
    for (i = 0; i < 260; i++) printf "V%d: void\n", i
    print "}"
    print "union ByteTag {"
    for (i = 0; i < 256; i++) printf "V%d: void\n", i
    print "}"
    print "export fn klin_wide_tag() -> WideTag { return WideTag.V259{} }"
    print "export fn klin_wide_case(value: WideTag) -> i32 { switch value {"
    print "V259 => return 7\nelse => return 3\n} }"
    print "export fn klin_byte_tag() -> ByteTag { return ByteTag.V255{} }"
    print "export fn klin_byte_case(value: ByteTag) -> i32 { switch value {"
    print "V255 => return 8\nelse => return 1\n} }"
}' > "$work/tags.kln"

cat > "$work/caller.c" <<'EOF'
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef union { struct { int32_t x, y; } pair; struct { int64_t x; } wide; } ValuePayload;
typedef struct { uint8_t tag; ValuePayload payload; } Value;
typedef struct { uint8_t tag; union { struct { int32_t values[6]; } data; } payload; } Large;
typedef struct { uint8_t tag; union { struct { uint8_t a, b, c; } bytes; } payload; } Tiny;
typedef struct { uint8_t marker; Value value; int32_t tail; } Envelope;
typedef struct { uint16_t tag; } WideTag;
typedef struct { uint8_t tag; } ByteTag;
_Static_assert(sizeof(Value) == 16 && offsetof(Value, payload) == 8, "mixed alignment union");
_Static_assert(sizeof(Large) == 28 && offsetof(Large, payload) == 4, "memory union");
_Static_assert(sizeof(Tiny) == 4 && offsetof(Tiny, payload) == 1, "byte union");
_Static_assert(sizeof(Envelope) == 32 && offsetof(Envelope, value) == 8 &&
               offsetof(Envelope, tail) == 24, "nested union");
extern int64_t klin_score(Value);
extern int64_t klin_only_pair(Value);
extern Value klin_pair(int32_t, int32_t);
extern Value klin_wide(int64_t);
extern Value klin_empty(void);
extern void klin_initialize_empty(Value *);
extern Large klin_large(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t);
extern int32_t klin_sum_large(Large);
extern int64_t klin_rollback(int64_t, int64_t, int64_t, int64_t, int64_t, Value, int64_t);
extern Envelope klin_envelope(Envelope);
extern Tiny klin_tiny(uint8_t, uint8_t, uint8_t);
extern int32_t klin_tiny_score(Tiny);
extern int32_t klin_calls_c(void);
extern WideTag klin_wide_tag(void);
extern int32_t klin_wide_case(WideTag);
extern ByteTag klin_byte_tag(void);
extern int32_t klin_byte_case(ByteTag);

Value c_pair(int32_t x, int32_t y) {
    Value value = {0};
    value.tag = 1;
    value.payload.pair.x = x;
    value.payload.pair.y = y;
    return value;
}
int64_t c_score(Value value) {
    if (value.tag == 1) return value.payload.pair.x + 2*(int64_t)value.payload.pair.y;
    if (value.tag == 2) return value.payload.wide.x;
    return 0;
}
Large c_large(int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f) {
    return (Large){1, {.data = {{a, b, c, d, e, f}}}};
}
int64_t c_rollback(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, Value value, int64_t z) {
    return a + 2*b + 3*c + 4*d + 5*e + c_score(value) + 10*z;
}
Envelope c_envelope(Envelope value) {
    return (Envelope){(uint8_t)(value.marker + 1), c_pair(5, 6), value.tail + 2};
}

static int check_values(void) {
    Value pair = klin_pair(3, 4);
    if (pair.tag != 1 || pair.payload.pair.x != 3 || pair.payload.pair.y != 4) return 1;
    if (klin_score(c_pair(-3, 4)) != 5) return 2;
    Value wide = klin_wide(INT64_C(4294967303));
    if (wide.tag != 2 || wide.payload.wide.x != INT64_C(4294967303) ||
        klin_score(wide) != INT64_C(4294967303)) return 3;
    Value empty = klin_empty();
    Value initialized;
    klin_initialize_empty(&initialized);
    /* C may reconstruct returned fields without preserving padding bytes. */
    const unsigned char *bytes = (const unsigned char *)&initialized;
    for (size_t i = 0; i < sizeof(empty); i++) if (bytes[i] != 0) return 4;
    if (empty.tag != 0 || klin_score(empty) != 0 || klin_only_pair(wide) != 0) return 5;
    if (klin_rollback(1, 2, 3, 4, 5, pair, 9) != 156) return 6;
    return 0;
}

static int check_aggregates(void) {
    Large large = klin_large(1, 2, 3, 4, 5, 6);
    if (large.tag != 1 || klin_sum_large(large) != 21) return 7;
    for (int i = 0; i < 6; i++) if (large.payload.data.values[i] != i + 1) return 8;
    Envelope envelope = klin_envelope((Envelope){3, c_pair(3, 4), 4});
    if (envelope.marker != 4 || envelope.tail != 6 || c_score(envelope.value) != 11) return 9;
    Tiny tiny = klin_tiny(1, 2, 3);
    if (tiny.tag != 1 || tiny.payload.bytes.a != 1 || tiny.payload.bytes.b != 2 ||
        tiny.payload.bytes.c != 3 || klin_tiny_score(tiny) != 14) return 10;
    return klin_calls_c();
}

static int check_tags(void) {
    if (klin_wide_tag().tag != 259 || klin_wide_case((WideTag){259}) != 7 ||
        klin_wide_case((WideTag){256}) != 3) return 11;
    if (klin_byte_tag().tag != 255 || klin_byte_case((ByteTag){255}) != 8 ||
        klin_byte_case((ByteTag){0}) != 1) return 12;
    return 0;
}

int main(void) {
    const char *mode = getenv("KLIN_UNION_MODE");
    if (mode) {
        Value invalid = {0};
        invalid.tag = 255;
        if (*mode == 't') return (int)klin_score(invalid);
        if (*mode == 'e') return (int)klin_only_pair(invalid);
        return klin_wide_case((WideTag){65535});
    }
    int status = check_values();
    if (status) return status;
    status = check_aggregates();
    return status ? status : check_tags();
}
EOF

for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags --lib "$work/library.kln" -o "$work/$mode.s"
    ./klinc $flags --lib "$work/tags.kln" -o "$work/tags-$mode.s"
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" \
        "$work/$mode.s" "$work/tags-$mode.s" -o "$work/$mode"
    tests/tmp/check_exit 0 "$work/$mode"
    for invalid in t e w; do
        KLIN_UNION_MODE=$invalid tests/tmp/check_exit signal:SIGILL "$work/$mode"
    done
done

for missing in -1 258; do
    awk -v missing="$missing" 'BEGIN {
        print "union Many {"
        for (i = 0; i < 260; i++) printf "V%d: void\n", i
        print "}"
        print "fn main() -> i32 { value := Many.V259{}\nswitch value {"
        for (i = 0; i < 260; i++) if (i != missing) printf "V%d => return %d\n", i, i == 259 ? 7 : 0
        print "} }"
    }' > "$work/coverage.kln"
    if [ "$missing" -eq -1 ]; then
        ./klinc "$work/coverage.kln" -o "$work/coverage.s"
        as "$work/coverage.s" -o "$work/coverage.o"
        ld "$work/coverage.o" -o "$work/coverage"
        tests/tmp/check_exit 7 "$work/coverage"
    else
        if ./klinc "$work/coverage.kln" -o "$work/missing.s" 2> "$work/error"; then
            echo 'FAIL union coverage: missing high ordinal accepted'
            exit 1
        fi
        grep -qF 'unhandled cases: V258' "$work/error"
    fi
done
for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags examples/shapes.kln -o "$work/shapes-$mode.s"
    as "$work/shapes-$mode.s" -o "$work/shapes-$mode.o"
    ld "$work/shapes-$mode.o" -o "$work/shapes-$mode"
    tests/tmp/check_exit 17 "$work/shapes-$mode"
done
echo 'all union checks passed (C ABI, nested/large values, tag widths, 260-case coverage, invalid tags)'
