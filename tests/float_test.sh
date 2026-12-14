#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-float.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

cat > "$work/check.kln" <<'EOF'
extern struct FF { x: f32, y: f32 }
extern struct DD { x: f64, y: f64 }
extern struct ID { n: i32, x: f64 }
extern struct DI { x: f64, n: i32 }
extern struct FFI { x: f32, y: f32, n: i32 }
extern struct Three { values: [3]f32 }
extern struct Large { x: f64, y: f64, z: f64 }
union Choice { Float: { value: f64 }, Small: { value: f32 } }
union Mixed { Float: { value: f64 }, Integer: { value: u64 } }
union Error { Bad: { value: f64 } }
extern "c" fn c_scalar(a: f64, b: i32, c: f32) -> f64
extern "c" fn c_ff(value: FF) -> FF
extern "c" fn c_dd(value: DD) -> DD
extern "c" fn c_id(value: ID) -> DI
extern "c" fn c_ffi(value: FFI) -> FFI
extern "c" fn c_three(value: Three) -> Three
extern "c" fn c_large(value: Large, tail: f64) -> Large
extern "c" fn c_nine(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,h:f64,i:f64) -> f64
extern "c" fn c_vector_rollback(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,p:DD,z:f64) -> f64
extern "c" fn c_mixed_rollback(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,h:f64,p:ID,z:i32) -> f64
extern "c" fn c_integer_rollback(a:i32,b:i32,c:i32,d:i32,e:i32,f:i32,p:DI,z:f64) -> f64
extern "c" fn c_optional(value: ?f64) -> ?f64
extern "c" fn c_choice(value: Choice) -> Choice
extern "c" fn c_result(value: f64!Error) -> f64!Error
export fn k_u64_f32(value: u64) -> f32 { return f32(value) }
export fn k_u64_f64(value: u64) -> f64 { return f64(value) }
export fn k_i64_f32(value: i64) -> f32 { return f32(value) }
export fn k_i64_f64(value: i64) -> f64 { return f64(value) }
export fn k_f64_u64(value: f64) -> u64 { return u64(value) }
export fn k_f64_i64(value: f64) -> i64 { return i64(value) }
export fn k_mixed(value: Mixed) -> Mixed { return value }
export fn k_scalar(a: f64, b: i32, c: f32) -> f64 { return a+f64(b)*2.0+f64(c)*3.0 }
export fn k_ff(value: FF) -> FF { return FF{x:value.y,y:value.x} }
export fn k_dd(value: DD) -> DD { return DD{x:value.y,y:value.x} }
export fn k_id(value: ID) -> DI { return DI{x:value.x+0.5,n:value.n+1} }
export fn k_di(value: DI) -> ID { return ID{n:value.n+1,x:value.x+0.5} }
export fn k_ffi(value: FFI) -> FFI { return FFI{x:value.y,y:value.x,n:value.n+1} }
export fn k_three(value: Three) -> Three {
    return Three{values:[value.values[2],value.values[1],value.values[0]]}
}
export fn k_large(value: Large, tail: f64) -> Large {
    return Large{x:value.z+tail,y:value.y+tail,z:value.x+tail}
}
export fn k_nine(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,h:f64,i:f64) -> f64 {
    return a+2.0*b+3.0*c+4.0*d+5.0*e+6.0*f+7.0*g+8.0*h+9.0*i
}
export fn k_vector_rollback(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,p:DD,z:f64) -> f64 {
    return a+b+c+d+e+f+g+p.x*2.0+p.y*3.0+z*4.0
}
export fn k_mixed_rollback(a:f64,b:f64,c:f64,d:f64,e:f64,f:f64,g:f64,h:f64,p:ID,z:i32) -> f64 {
    return a+b+c+d+e+f+g+h+f64(p.n)*2.0+p.x*3.0+f64(z)*4.0
}
export fn k_integer_rollback(a:i32,b:i32,c:i32,d:i32,e:i32,f:i32,p:DI,z:f64) -> f64 {
    return f64(a+b+c+d+e+f)+p.x*2.0+f64(p.n)*3.0+z*4.0
}
export fn k_optional(value: ?f64) -> ?f64 {
    if x := value { return ?f64(x+1.0) }
    return nothing
}
export fn k_choice(value: Choice) -> Choice {
    switch value {
        Float v => return Choice.Float{value:v.value+1.0}
        Small v => return Choice.Small{value:v.value+2.0}
    }
}
export fn k_result(value: f64!Error) -> f64!Error {
    x := try value
    return ok(x+1.0)
}
export fn k_check() -> i32 {
    if c_scalar(1.5,2,0.5) != 7.0 { return 1 }
    ff := c_ff(FF{x:1.25,y:2.5})
    if ff.x != 2.5 or ff.y != 1.25 { return 2 }
    dd := c_dd(DD{x:3.25,y:4.5})
    if dd.x != 4.5 or dd.y != 3.25 { return 3 }
    di := c_id(ID{n:4,x:2.5})
    if di.n != 5 or di.x != 3.0 { return 4 }
    ffi := c_ffi(FFI{x:1.25,y:2.5,n:6})
    if ffi.x != 2.5 or ffi.y != 1.25 or ffi.n != 7 { return 5 }
    three := c_three(Three{values:[1.0,2.0,3.0]})
    if three.values[0] != 3.0 or three.values[2] != 1.0 { return 6 }
    large := c_large(Large{x:1.0,y:2.0,z:3.0},0.5)
    if large.x != 3.5 or large.y != 2.5 or large.z != 1.5 { return 7 }
    if c_nine(1.0,2.0,3.0,4.0,5.0,6.0,7.0,8.0,9.0) != 285.0 { return 8 }
    if c_vector_rollback(1.0,2.0,3.0,4.0,5.0,6.0,7.0,DD{x:8.0,y:9.0},10.0) != 111.0 { return 9 }
    if c_mixed_rollback(1.0,2.0,3.0,4.0,5.0,6.0,7.0,8.0,ID{n:9,x:10.0},11) != 128.0 { return 10 }
    if c_integer_rollback(1,2,3,4,5,6,DI{x:7.0,n:8},9.0) != 95.0 { return 11 }
    if (c_optional(?f64(6.0)) orelse 0.0) != 7.0 { return 12 }
    if c_optional(nothing) != nothing { return 13 }
    choice := c_choice(Choice.Float{value:6.0})
    switch choice {
        Float v => { if v.value != 7.0 { return 14 } }
        Small => return 15
    }
    switch c_result(f64!Error(3.0)) {
        ok v => { if v != 4.0 { return 16 } }
        Bad => return 17
    }
    switch c_result(f64!Error(Error.Bad{value:9.0})) {
        ok => return 18
        Bad v => { if v.value != 9.0 { return 19 } }
    }
    return 0
}
EOF

cat > "$work/check.c" <<'EOF'
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct { float x,y; } FF;
typedef struct { double x,y; } DD;
typedef struct { int n; double x; } ID;
typedef struct { double x; int n; } DI;
typedef struct { float x,y; int n; } FFI;
typedef struct { float values[3]; } Three;
typedef struct { double x,y,z; } Large;
typedef struct { uint8_t tag; double value; } Optional;
typedef struct { uint8_t tag; union { double wide; float small; } value; } Choice;
typedef struct { uint8_t tag; double value; } Result;
typedef struct { uint8_t tag; union { double wide; uint64_t integer; } value; } Mixed;
_Static_assert(sizeof(FF)==8 && sizeof(DD)==16 && sizeof(FFI)==12, "SSE aggregates");
_Static_assert(offsetof(ID,x)==8 && offsetof(DI,n)==8, "mixed aggregates");
_Static_assert(sizeof(Choice)==16 && offsetof(Choice,value)==8, "tagged SSE union");
extern double k_scalar(double,int,float);
extern FF k_ff(FF);
extern DD k_dd(DD);
extern DI k_id(ID);
extern ID k_di(DI);
extern FFI k_ffi(FFI);
extern Three k_three(Three);
extern Large k_large(Large,double);
extern double k_nine(double,double,double,double,double,double,double,double,double);
extern double k_vector_rollback(double,double,double,double,double,double,double,DD,double);
extern double k_mixed_rollback(double,double,double,double,double,double,double,double,ID,int);
extern double k_integer_rollback(int,int,int,int,int,int,DI,double);
extern Optional k_optional(Optional);
extern Choice k_choice(Choice);
extern Result k_result(Result);
extern int k_check(void);
extern float k_u64_f32(uint64_t);
extern double k_u64_f64(uint64_t);
extern float k_i64_f32(int64_t);
extern double k_i64_f64(int64_t);
extern uint64_t k_f64_u64(double);
extern int64_t k_f64_i64(double);
extern Mixed k_mixed(Mixed);
double c_scalar(double a,int b,float c) { return a+b*2.0+c*3.0; }
FF c_ff(FF v) { return (FF){v.y,v.x}; }
DD c_dd(DD v) { return (DD){v.y,v.x}; }
DI c_id(ID v) { return (DI){v.x+0.5,v.n+1}; }
FFI c_ffi(FFI v) { return (FFI){v.y,v.x,v.n+1}; }
Three c_three(Three v) { return (Three){{v.values[2],v.values[1],v.values[0]}}; }
Large c_large(Large v,double t) { return (Large){v.z+t,v.y+t,v.x+t}; }
double c_nine(double a,double b,double c,double d,double e,double f,double g,double h,double i) {
    return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h+9*i;
}
double c_vector_rollback(double a,double b,double c,double d,double e,double f,double g,DD p,double z) {
    return a+b+c+d+e+f+g+2*p.x+3*p.y+4*z;
}
double c_mixed_rollback(double a,double b,double c,double d,double e,double f,double g,double h,ID p,int z) {
    return a+b+c+d+e+f+g+h+2*p.n+3*p.x+4*z;
}
double c_integer_rollback(int a,int b,int c,int d,int e,int f,DI p,double z) {
    return a+b+c+d+e+f+2*p.x+3*p.n+4*z;
}
Optional c_optional(Optional v) { if(v.tag) v.value+=1; return v; }
Choice c_choice(Choice v) { if(v.tag==0) v.value.wide+=1; else v.value.small+=2; return v; }
Result c_result(Result v) { if(v.tag==0) v.value+=1; return v; }
static int conversion_checks(void) {
    uint64_t state=UINT64_C(0x12a5bcdef0123456);
    for(int i=0;i<2000;i++) {
        state=state*UINT64_C(6364136223846793005)+1;
        int64_t signed_value;
        memcpy(&signed_value,&state,sizeof(state));
        if(k_u64_f32(state)!=(float)state || k_u64_f64(state)!=(double)state) return 40;
        if(k_i64_f32(signed_value)!=(float)signed_value || k_i64_f64(signed_value)!=(double)signed_value) return 41;
        double positive=(double)(state>>12)*4096.0;
        if(k_f64_u64(positive)!=(uint64_t)positive) return 42;
        double negative=-(double)(state>>13)*4096.0;
        if(k_f64_i64(negative)!=(int64_t)negative) return 43;
    }
    return 0;
}
int main(void) {
    if(k_scalar(1.5,2,0.5f)!=7) return 20;
    FF ff=k_ff((FF){1.25f,2.5f});
    if(ff.x!=2.5f || ff.y!=1.25f) return 21;
    DD dd=k_dd((DD){3.25,4.5});
    if(dd.x!=4.5 || dd.y!=3.25) return 22;
    DI di=k_id((ID){4,2.5});
    if(di.n!=5 || di.x!=3) return 23;
    ID id=k_di((DI){2.5,4});
    if(id.n!=5 || id.x!=3) return 24;
    FFI ffi=k_ffi((FFI){1.25f,2.5f,6});
    if(ffi.x!=2.5f || ffi.y!=1.25f || ffi.n!=7) return 25;
    Three three=k_three((Three){{1,2,3}});
    if(three.values[0]!=3 || three.values[2]!=1) return 26;
    Large large=k_large((Large){1,2,3},0.5);
    if(large.x!=3.5 || large.y!=2.5 || large.z!=1.5) return 27;
    if(k_nine(1,2,3,4,5,6,7,8,9)!=285) return 28;
    if(k_vector_rollback(1,2,3,4,5,6,7,(DD){8,9},10)!=111) return 29;
    if(k_mixed_rollback(1,2,3,4,5,6,7,8,(ID){9,10},11)!=128) return 30;
    if(k_integer_rollback(1,2,3,4,5,6,(DI){7,8},9)!=95) return 31;
    Optional opt=k_optional((Optional){1,6});
    if(opt.tag!=1 || opt.value!=7 || k_optional((Optional){0,0}).tag) return 32;
    Choice choice=k_choice((Choice){0,{.wide=6}});
    if(choice.tag || choice.value.wide!=7) return 33;
    choice=k_choice((Choice){1,{.small=6}});
    if(choice.tag!=1 || choice.value.small!=8) return 34;
    Result result=k_result((Result){0,6});
    if(result.tag || result.value!=7) return 35;
    result=k_result((Result){1,9});
    if(result.tag!=1 || result.value!=9) return 36;
    Mixed mixed=k_mixed((Mixed){1,{.integer=UINT64_C(0xffff123456789abc)}});
    if(mixed.tag!=1 || mixed.value.integer!=UINT64_C(0xffff123456789abc)) return 37;
    mixed=k_mixed((Mixed){0,{.wide=7.25}});
    if(mixed.tag || mixed.value.wide!=7.25) return 38;
    int conversions=conversion_checks();
    if(conversions) return conversions;
    return k_check();
}
EOF

for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc --lib $flag "$work/check.kln" -o "$work/check.s"
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/check.c" "$work/check.s" -o "$work/check"
    tests/tmp/check_exit 0 "$work/check"
    for source in tests/cases/*float_cast*trap.kln; do
        ./klinc $flag "$source" -o "$work/trap.s"
        as "$work/trap.s" -o "$work/trap.o"
        ld "$work/trap.o" -o "$work/trap"
        tests/tmp/check_exit signal:SIGILL "$work/trap"
    done
done
echo "all float checks passed (C/SSE ABI, mixed aggregates, rollback, stack arguments, tagged results)"
