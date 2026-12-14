#!/bin/sh
set -eu
work=$(mktemp -d "${TMPDIR:-/tmp}/klin-stdlib.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
unset KLIN_STDLIB_TEST_PATH

cat > "$work/check.kln" <<'EOF'
import std.arena
import std.str
import std.fmt
import std.io
extern "c" fn strlen(text: *u8) -> u64
extern "c" fn failures(enabled: bool)
extern "c" fn set_mode(mode: i32)
extern "c" fn written_ok() -> bool
extern "c" fn test_path() -> str
extern "c" fn enormous() -> str
fn matches(actual: ?str, expected: str) -> bool {
    if text := actual { return str.equal(text,expected) }
    return false
}
fn strings(a: *arena.Arena) -> i32 {
    if not str.equal("","") or str.equal("a","ab") or str.equal("ab","ac") { return 1 }
    if not str.equal("a\0b","a\0b") or str.equal("a\0b","a\0c") { return 2 }
    if str.compare("abc","abcd") != -1 or str.compare("abd","abc") != 1 { return 3 }
    if str.compare("abc","abc") != 0 or str.compare("","a") != -1 { return 4 }
    if not str.starts_with("hello","he") or str.starts_with("hi","hello") { return 5 }
    if not str.ends_with("hello","lo") or str.ends_with("hi","hello") { return 6 }
    if not str.starts_with("","") or not str.ends_with("","") { return 7 }
    if not matches(str.concat(a,"Klin ","jezik"),"Klin jezik") { return 8 }
    if not matches(str.concat(a,"",""),"") or not matches(str.clone(a,""),"") { return 9 }
    if not matches(str.clone(a,"a\0b"),"a\0b") { return 10 }
    original: [2]u8 = [65,66]
    copy := str.clone(a,original[..])
    original[0] = 90
    if not matches(copy,"AB") { return 11 }
    if pointer := str.cstr(a,"Klin") { if strlen(pointer) != 4 { return 12 } }
    else { return 13 }
    if pointer := str.cstr(a,"") { if pointer.* != 0 { return 14 } }
    else { return 15 }
    if str.cstr(a,enormous()) != nothing or str.concat(a,enormous(),"x") != nothing { return 16 }
    return 0
}
fn formatting(a: *arena.Arena) -> i32 {
    if not matches(fmt.unsigned(a,0),"0") { return 17 }
    if not matches(fmt.unsigned(a,18446744073709551615u64),"18446744073709551615") { return 18 }
    if not matches(fmt.signed(a,-9223372036854775808i64),"-9223372036854775808") { return 19 }
    if not matches(fmt.signed(a,9223372036854775807i64),"9223372036854775807") { return 20 }
    if not matches(fmt.signed(a,-1),"-1") or not matches(fmt.signed(a,0),"0") { return 21 }
    if not matches(fmt.float64(a,1.25),"1.25") or not matches(fmt.float32(a,1.25),"1.25") { return 22 }
    if not matches(fmt.float64(a,-0.0),"-0") or not matches(fmt.float32(a,-0.0),"-0") { return 23 }
    if not matches(fmt.float64(a,1.0/0.0),"inf") { return 24 }
    if not matches(fmt.float32(a,1.0f32/0.0f32),"inf") { return 25 }
    return 0
}
fn input(a: *arena.Arena) -> i32 {
    set_mode(1)
    small: [8]u8
    count := io.read_some(9000,small[..]) else return 26
    if count != 2 or small[0] != 97 or small[1] != 98 { return 27 }
    set_mode(1)
    text := io.read_all(a,9000,100) else return 28
    if not str.equal(text,"ab\0cdef") { return 29 }
    set_mode(2)
    switch io.read_all(a,9000,100) {
        System e => { if e.code != 9 { return 30 } }
        else => return 31
    }
    set_mode(3)
    empty := io.read_all(a,9000,0) else return 32
    if empty.len != 0 { return 33 }
    set_mode(1)
    switch io.read_all(a,9000,0) {
        Limit => {}
        else => return 34
    }
    set_mode(4)
    large := io.read_all(a,9000,10000) else return 35
    if large.len != 9000 or large[255] != 255 or large[8999] != 39 { return 36 }
    set_mode(4)
    exact := io.read_all(a,9000,9000) else return 37
    if exact.len != 9000 { return 38 }
    set_mode(4)
    switch io.read_all(a,9000,8999) {
        Limit => {}
        else => return 39
    }
    return 0
}
fn output() -> i32 {
    set_mode(1)
    io.write_all(9001,"ab\0cdef") else return 40
    if not written_ok() { return 41 }
    set_mode(2)
    switch io.write_all(9001,"x") {
        System e => { if e.code != 9 { return 42 } }
        else => return 43
    }
    set_mode(3)
    switch io.write_all(9001,"x") {
        System e => { if e.code != 5 { return 44 } }
        else => return 45
    }
    io.write_all(9001,"") else return 46
    return 0
}
fn files(a: *arena.Arena) -> i32 {
    file := io.open_write(a,test_path()) else return 47
    defer io.close(&file)
    io.write_all(file.descriptor,"Klin\n") else return 48
    io.close_checked(&file) else return 49
    if file.descriptor != -1 or file.handle != nothing { return 50 }
    io.close_checked(&file) else return 51
    source := io.open_read(a,test_path()) else return 52
    defer io.close(&source)
    text := io.read_all(a,source.descriptor,100) else return 53
    if not str.equal(text,"Klin\n") { return 54 }
    switch io.open_read(a,"bad\0path") {
        InvalidInput => {}
        else => return 55
    }
    switch io.open_read(a,"/this/klin-test-directory-does-not-exist/file") {
        System e => { if e.code != 2 { return 63 } }
        else => return 64
    }
    return 0
}
fn allocation_failure(a: *arena.Arena) -> i32 {
    arena.release(a)
    failures(true)
    defer failures(false)
    if str.clone(a,"x") != nothing or str.concat(a,"x","y") != nothing { return 56 }
    if str.cstr(a,"x") != nothing or fmt.unsigned(a,7) != nothing { return 57 }
    if fmt.signed(a,-7) != nothing or fmt.float32(a,1.0) != nothing { return 58 }
    if fmt.float64(a,1.0) != nothing { return 59 }
    switch io.read_all(a,9000,100) {
        Allocation => {}
        else => return 60
    }
    switch io.open_read(a,"file") {
        Allocation => {}
        else => return 61
    }
    return 0
}
export fn check() -> i32 {
    a := arena.Arena{block_size:64,head:nothing}
    defer arena.release(&a)
    result := strings(&a)
    if result != 0 { return result }
    result = formatting(&a)
    if result != 0 { return result }
    result = input(&a)
    if result != 0 { return result }
    result = output()
    if result != 0 { return result }
    result = files(&a)
    if result != 0 { return result }
    return allocation_failure(&a)
}
EOF

cat > "$work/check.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
typedef struct { unsigned char *pointer; uint64_t length; } Slice;
static bool failing;
static int active,mode,reads,writes;
static size_t position,output_length;
static unsigned char large[9000],output[32];
void *__real_malloc(size_t);
void __real_free(void *);
ssize_t __real_read(int,void *,size_t);
ssize_t __real_write(int,const void *,size_t);
void *__wrap_malloc(size_t size) {
    if(failing) return NULL;
    void *pointer=__real_malloc(size);
    if(pointer) active++;
    return pointer;
}
void __wrap_free(void *pointer) { if(pointer) active--; __real_free(pointer); }
void failures(bool enabled) { failing=enabled; }
void set_mode(int value) {
    mode=value; position=0; reads=0; writes=0; output_length=0;
    for(size_t i=0;i<sizeof(large);i++) large[i]=(unsigned char)i;
}
ssize_t __wrap_read(int fd,void *buffer,size_t size) {
    if(fd!=9000) return __real_read(fd,buffer,size);
    if(mode==2) { errno=EBADF; return -1; }
    if(mode==3 || !size) return 0;
    if(!reads++) { errno=EINTR; return -1; }
    size_t length=mode==4?sizeof(large):7;
    const unsigned char *data=mode==4?large:(const unsigned char *)"ab\0cdef";
    size_t count=length-position;
    if(count>size) count=size;
    if(count>2) count=2;
    memcpy(buffer,data+position,count);
    position+=count;
    return (ssize_t)count;
}
ssize_t __wrap_write(int fd,const void *buffer,size_t size) {
    if(fd!=9001) return __real_write(fd,buffer,size);
    if(mode==2) { errno=EBADF; return -1; }
    if(mode==3) return 0;
    if(!writes++) { errno=EINTR; return -1; }
    size_t count=size>2?2:size;
    if(output_length+count>sizeof(output)) { errno=EIO; return -1; }
    memcpy(output+output_length,buffer,count);
    output_length+=count;
    return (ssize_t)count;
}
bool written_ok(void) { return output_length==7 && memcmp(output,"ab\0cdef",7)==0; }
Slice test_path(void) {
    unsigned char *path=(unsigned char *)getenv("KLIN_STDLIB_TEST_PATH");
    if(!path) abort();
    return (Slice){path,strlen((char *)path)};
}
Slice enormous(void) { static unsigned char byte; return (Slice){&byte,UINT64_MAX}; }
extern int check(void);
int main(void) { int result=check(); return result?result:(active?62:0); }
EOF

for mode in debug release; do
    if [ "$mode" = release ]; then flag=-release; else flag=; fi
    ./klinc --lib $flag -I . "$work/check.kln" -o "$work/check.s"
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic "$work/check.c" "$work/check.s" \
        -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--wrap=read -Wl,--wrap=write -o "$work/check"
    KLIN_STDLIB_TEST_PATH="$work/file" tests/tmp/check_exit 0 "$work/check"
done
echo "all standard library checks passed (binary strings, formatting, partial I/O, EINTR, files, OOM)"
