#!/bin/sh
# Check the ABI against independent C and assembly, in both directions.
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-abi.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/sum.kln" <<'EOF'
fn sum(a: i32,b: i32,c: i32,d: i32,e: i32,f: i32,g: i32,h: i32,i: i32) -> i32 {
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + 9*i
}
fn main() -> i32 { return 0 }
EOF
./klinc "$work/sum.kln" -o "$work/sum.s"
# Export a test-only alias; language-level export belongs to the interop phase.
sed 's/_start/klin_unused_start/g' "$work/sum.s" > "$work/export.s"
printf '\n.globl klin_sum9\n.set klin_sum9, .Lfunction0\n' >> "$work/export.s"
as "$work/export.s" -o "$work/export.o"
cat > "$work/caller.c" <<'EOF'
extern int klin_sum9(int, int, int, int, int, int, int, int, int);
int main(void) {
    if (klin_sum9(1,2,3,4,5,6,7,8,9) != 285) return 1;
    if (klin_sum9(-1,-2,-3,-4,-5,-6,-7,-8,-9) != -285) return 2;
    if (klin_sum9(1,-2,3,-4,5,-6,7,-8,9) != 45) return 3;
    return 0;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic "$work/caller.c" "$work/export.o" -o "$work/caller"
tests/tmp/check_exit 0 "$work/caller"

cat > "$work/calls.kln" <<'EOF'
fn sum(a: i32,b: i32,c: i32,d: i32,e: i32,f: i32,g: i32,h: i32,i: i32) -> i32 { return 0 }
fn main() -> i32 {
    positive := sum(1,2,3,4,5,6,7,8,9)
    negative := sum(-1,-2,-3,-4,-5,-6,-7,-8,-9)
    nested := 1 + sum(1,2,3,4,5,6,7,8,9) - 1
    if positive != 285 or negative != -285 or nested != 285 { return 1 }
    return 0
}
EOF
./klinc "$work/calls.kln" -o "$work/calls.s"
sed 's/call \.Lfunction0$/call abi_probe/' "$work/calls.s" > "$work/probed.s"
as "$work/probed.s" -o "$work/probed.o"
cat > "$work/callee.c" <<'EOF'
int c_sum(int a,int b,int c,int d,int e,int f,int g,int h,int i) {
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + 9*i;
}
EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -ffreestanding -fno-stack-protector -c "$work/callee.c" -o "$work/callee.o"
cat > "$work/probe.s" <<'EOF'
.globl abi_probe
abi_probe:
    mov %rsp, %rax
    and $15, %eax
    cmp $8, %eax
    jne .Lbad_alignment
    jmp c_sum
.Lbad_alignment:
    mov $1234567, %eax
    ret
.section .note.GNU-stack,"",@progbits
EOF
as "$work/probe.s" -o "$work/probe.o"
ld "$work/probed.o" "$work/probe.o" "$work/callee.o" -o "$work/probed"
tests/tmp/check_exit 0 "$work/probed"
echo 'all ABI checks passed (C to Klin, Klin to C, stack arguments and alignment)'
