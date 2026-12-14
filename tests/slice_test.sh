#!/bin/sh
# C defines the independent layout and calls real exported Klin symbols.
set -eu
unset KLIN_SLICE_MODE
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-slices.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/library.kln" <<'EOF'
struct Packet { ready: bool, values: []i32, marker: i32 }
extern "c" fn c_first(values: []i32) -> i32
extern "c" fn c_tail(values: []i32) -> []i32
extern "c" fn c_many(a: i64, b: i64, c: i64, d: i64, e: i64, values: []i32, z: i64) -> i64
extern "c" fn c_packet(value: Packet) -> Packet
export fn klin_sum(values: []i32) -> i32 {
    total := 0
    for value in values { total += value }
    return total
}
export fn klin_tail(values: []i32) -> []i32 { return values[1..] }
export fn klin_sub(values: []i32, first: i64, last: u64) -> []i32 { return values[first..last] }
export fn klin_length(values: []i32) -> u64 { return values.len }
export fn klin_empty(values: []i32) -> []i32 { return values[values.len..] }
export fn klin_index(values: []i32, index: u64) -> i32 { return values[index] }
export fn klin_signed_index(values: []i32, index: i64) -> i32 { return values[index] }
export fn klin_text(text: str) -> str { return text }
export fn klin_literal() -> str { return "ž\0Klin" }
export fn klin_many(a: i64, b: i64, c: i64, d: i64, e: i64, values: []i32, z: i64) -> i64 {
    return a + 2*b + 3*c + 4*d + 5*e + i64(values[0]) + 2*i64(values[1]) + 10*z
}
export fn klin_packet(value: Packet) -> Packet {
    return Packet{ready: not value.ready, values: value.values[1..], marker: value.marker + 7}
}
export fn klin_call_c(values: []i32) -> i32 {
    tail := c_tail(values)
    if tail.len != values.len - 1 { return 1 }
    if tail.ptr != &values[1] { return 2 }
    if c_many(1, 2, 3, 4, 5, values, 9) != 169i64 { return 3 }
    packet := c_packet(Packet{ready: true, values: values, marker: 5})
    if packet.ready or packet.marker != 12 or packet.values[0] != values[1] { return 4 }
    return c_first(tail)
}
export fn klin_array_check() -> i32 {
    values := [1, 2, 3]
    return values[1]
}
EOF

cat > "$work/caller.c" <<'EOF'
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { int32_t *ptr; uint64_t len; } IntSlice;
typedef struct { unsigned char *ptr; uint64_t len; } ByteSlice;
typedef struct { bool ready; IntSlice values; int32_t marker; } Packet;
_Static_assert(sizeof(IntSlice) == 16 && offsetof(IntSlice, len) == 8, "slice layout");
_Static_assert(_Alignof(IntSlice) == 8, "slice alignment");
_Static_assert(sizeof(Packet) == 32 && offsetof(Packet, values) == 8 &&
               offsetof(Packet, marker) == 24, "nested slice layout");
extern int32_t klin_sum(IntSlice);
extern IntSlice klin_tail(IntSlice);
extern IntSlice klin_sub(IntSlice, int64_t, uint64_t);
extern uint64_t klin_length(IntSlice);
extern IntSlice klin_empty(IntSlice);
extern int32_t klin_index(IntSlice, uint64_t);
extern int32_t klin_signed_index(IntSlice, int64_t);
extern ByteSlice klin_text(ByteSlice);
extern ByteSlice klin_literal(void);
extern int64_t klin_many(int64_t, int64_t, int64_t, int64_t, int64_t, IntSlice, int64_t);
extern Packet klin_packet(Packet);
extern int32_t klin_call_c(IntSlice);
extern int32_t klin_array_check(void);

int32_t c_first(IntSlice values) { return values.ptr[0]; }
IntSlice c_tail(IntSlice values) { return (IntSlice){values.ptr + 1, values.len - 1}; }
int64_t c_many(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, IntSlice values, int64_t z) {
    return a + 2*b + 3*c + 4*d + 5*e + values.ptr[0] + 2*values.ptr[1] + 10*z;
}
Packet c_packet(Packet value) {
    return (Packet){!value.ready, {value.values.ptr + 1, value.values.len - 1}, value.marker + 7};
}

static int check_views(IntSlice values) {
    if (klin_sum(values) != 39) return 1;
    IntSlice tail = klin_tail(values);
    if (tail.len != 2 || tail.ptr != values.ptr + 1 || tail.ptr[0] != 7) return 2;
    IntSlice middle = klin_sub(values, 1, 2);
    if (middle.len != 1 || middle.ptr != values.ptr + 1) return 3;
    IntSlice empty = klin_empty(values);
    if (empty.len || empty.ptr != values.ptr + 3) return 4;
    if (klin_length((IntSlice){values.ptr, UINT64_C(4294967298)}) != UINT64_C(4294967298)) return 5;
    if (klin_index(values, 2) != 22 || klin_array_check() != 2) return 6;
    if (klin_sum((IntSlice){values.ptr, 0}) != 0) return 7;
    return 0;
}

static int check_packets(IntSlice values) {
    if (klin_many(1, 2, 3, 4, 5, values, 9) != 169) return 8;
    Packet packet = klin_packet((Packet){true, values, 5});
    if (packet.ready || packet.marker != 12 || packet.values.len != 2 ||
        packet.values.ptr != values.ptr + 1) return 9;
    if (klin_call_c(values) != 7) return 10;
    return 0;
}

static int check_strings(void) {
    unsigned char bytes[] = {'A', 0, 'B'};
    ByteSlice echoed = klin_text((ByteSlice){bytes, 3});
    if (echoed.ptr != bytes || echoed.len != 3) return 11;
    ByteSlice literal = klin_literal();
    static const unsigned char expected[] = {197, 190, 0, 'K', 'l', 'i', 'n'};
    if (literal.len != sizeof(expected) || memcmp(literal.ptr, expected, sizeof(expected))) return 12;
    literal.ptr[3] = 'k';
    if (klin_literal().ptr[3] != 'k') return 13;
    return 0;
}

int main(void) {
    int32_t data[] = {10, 7, 22};
    IntSlice values = {data, 3};
    const char *mode = getenv("KLIN_SLICE_MODE");
    if (mode) {
        switch (mode[0]) {
            case 'i': return klin_index(values, UINT64_C(4294967296));
            case 'n': return klin_signed_index((IntSlice){data, UINT64_MAX}, -2);
            case 's': return (int)klin_sub((IntSlice){data, UINT64_MAX}, -1, 0).len;
            case 'b': {
                IntSlice outside = klin_sub((IntSlice){data, 1}, 0, 3);
                return outside.len == 3 && outside.ptr[2] == 22 ? 0 : 14;
            }
            case 'r': return klin_index((IntSlice){data, 1}, 2) == 22 ? 0 : 15;
            default: return 16;
        }
    }
    int status = check_views(values);
    if (status) return status;
    status = check_packets(values);
    if (status) return status;
    return check_strings();
}
EOF

for mode in debug release; do
    if [ "$mode" = release ]; then
        ./klinc --lib -release "$work/library.kln" -o "$work/$mode.s"
    else
        ./klinc --lib "$work/library.kln" -o "$work/$mode.s"
    fi
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic \
        "$work/caller.c" "$work/$mode.s" -o "$work/$mode"
    tests/tmp/check_exit 0 "$work/$mode"
done
for argument in i n s b r; do
    KLIN_SLICE_MODE=$argument tests/tmp/check_exit signal:SIGILL "$work/debug"
done
KLIN_SLICE_MODE=b tests/tmp/check_exit 0 "$work/release"
KLIN_SLICE_MODE=r tests/tmp/check_exit 0 "$work/release"
grep -q 'ud2' "$work/debug.s"
if grep -q 'ud2' "$work/release.s"; then
    echo 'FAIL slices: release assembly retained bounds traps'
    exit 1
fi

cat > "$work/literal.kln" <<'EOF'
export fn text() -> str { return "abc" }
EOF
./klinc --lib "$work/literal.kln" -o "$work/literal.s"
if [ "$(grep -c '^    .byte ' "$work/literal.s")" -ne 3 ] ||
   grep -q '^    .byte 0$' "$work/literal.s"; then
    echo 'FAIL strings: literal was implicitly null-terminated'
    exit 1
fi

cat > "$work/unwrap.kln" <<'EOF'
export fn checked(pointer: ?*i32) -> *i32 { return pointer.! }
EOF
./klinc --lib "$work/unwrap.kln" -o "$work/unwrap-debug.s"
./klinc -release --lib "$work/unwrap.kln" -o "$work/unwrap-release.s"
grep -q 'ud2' "$work/unwrap-debug.s"
if grep -q 'ud2' "$work/unwrap-release.s"; then
    echo 'FAIL release: optional unwrap retained its debug assertion'
    exit 1
fi

printf '4\n' > "$work/expected-count"
printf ' \tKlin counts\nfour words \r' > "$work/input"
printf '3\n' > "$work/expected-large"
awk 'BEGIN { for (i = 0; i < 4095; i++) printf "a"; printf "bc def\tghi\n" }' > "$work/large-input"
printf '0\n' > "$work/expected-empty"
printf 'Pozdrav iz Klina.\n' > "$work/expected-string"
for mode in debug release; do
    flags=
    if [ "$mode" = release ]; then flags=-release; fi
    ./klinc $flags examples/word_count.kln -o "$work/words-$mode.s"
    ${CC:-cc} "$work/words-$mode.s" -o "$work/words-$mode"
    tests/tmp/check_exit 0 "$work/words-$mode" < "$work/input" > "$work/actual"
    cmp "$work/expected-count" "$work/actual"
    tests/tmp/check_exit 0 "$work/words-$mode" < "$work/large-input" > "$work/actual"
    cmp "$work/expected-large" "$work/actual"
    tests/tmp/check_exit 0 "$work/words-$mode" < /dev/null > "$work/actual"
    cmp "$work/expected-empty" "$work/actual"
    ./klinc $flags examples/strings_c.kln -o "$work/strings-$mode.s"
    ${CC:-cc} "$work/strings-$mode.s" -o "$work/strings-$mode"
    tests/tmp/check_exit 0 "$work/strings-$mode" > "$work/actual"
    cmp "$work/expected-string" "$work/actual"
done
echo 'all slice checks passed (C layout/ABI, u64 lengths, UTF-8, debug/release bounds)'
