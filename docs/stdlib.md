# Minimal standard library

The library is Klin source in std/. Pass the repository root with -I when
compiling a project elsewhere. The supported target is Linux x86-64 with glibc.
Float formatting uses glibc strfromd/strfromf (2.25 or later); no extra libraries,
C varargs, language builtins or hidden runtime are required.

## Memory

Create a local arena.Arena{} and defer arena.release(&a). Its default block size
is 4096 bytes; Arena{head:nothing,block_size:65536} chooses a different size.

| Function | Result |
|---|---|
| arena.alloc(a, size, alignment) | ?*void, alignment 1/2/4/8/16 |
| arena.bytes(a, size) | ?[]u8, stable storage including empty slices |
| arena.release(a) | frees all blocks; repeated calls and reuse are supported |

Allocations are uninitialized. Invalid sizes/alignments and OOM return nothing.
All allocating library functions take *arena.Arena first. Slices and pointers
remain valid until that arena is released. This discipline does not enforce
memory safety; retaining a slice beyond its backing storage is still invalid.

## Strings

Import std.str; the module alias coexists with the builtin str type.

| Function | Behavior |
|---|---|
| str.equal / str.compare | byte equality / lexical ordering (-1, 0, 1) |
| str.starts_with / str.ends_with | view comparisons, no allocation |
| str.clone(a, text) | ?str, independent byte copy |
| str.concat(a, first, second) | ?str, checked combined length |
| str.cstr(a, text) | ?*u8, copy plus explicit zero terminator |

Strings retain embedded zeros and UTF-8 bytes. cstr appends a zero; it does not
reject zeros already present. io.open_read/open_write reject embedded zeros in
paths to prevent silent path truncation by libc.

## Formatting

fmt.unsigned(a,u64), fmt.signed(a,i64), fmt.float32(a,f32) and
fmt.float64(a,f64) return ?str. Integer formatting covers the full type range,
including signed minimum. Float formatting wraps fixed-signature libc functions
with 9/17 significant digits, using the C locale/rounding environment. Results
include infinity, NaN and signed zero. Failure returns nothing.

## Input and output

io.Error is a tagged union: System{code:i32}, Allocation, InvalidInput, Limit.
System.code preserves Linux errno. All error results must be handled.

| Function | Result and ownership |
|---|---|
| io.read_some(fd, buffer) | u64!Error, one successful read, zero at EOF |
| io.write_all(fd, text) | void!Error, retries partial writes |
| io.print(text) | void!Error, writes to stdout |
| io.read_all(a, fd, limit) | str!Error, reads through EOF up to a limit |
| io.open_read(a, path) / io.open_write(a, path) | File!Error, owned file handle |
| io.close_checked(file) | void!Error, closes once and clears the handle |
| io.close(file) | void, best-effort cleanup suitable for defer |

read_some/write_all retry EINTR. Other failures preserve errno; a zero-byte
write with data remaining becomes an I/O error. Standard descriptors 0/1/2 are
borrowed. Opened File.descriptor may be used with these functions; ownership
stays with the File. Do not copy an owned File or independently close its
descriptor. Calls operate through descriptors; do not mix them with buffered
C I/O on the same handle. open_write creates/truncates the file.

Use close_checked explicitly when a close error matters, and defer close as
fallback cleanup. close deliberately discards the result, since deferred calls
cannot propagate errors. Closing a cleared File is harmless. Normal OS signal
behavior is preserved, including SIGPIPE.

read_all grows arena buffers geometrically; earlier buffers remain allocated
until release. Reaching the limit probes one additional byte to distinguish EOF
from truncation. Excess input returns Limit after consuming that probe byte.
Allocation failure and I/O errors propagate without returning partial success.

## A real tool

Compile the text statistics tool:

    ./klinc -I . tools/klin_stats.kln -o /tmp/klin-stats.s
    cc /tmp/klin-stats.s -o /tmp/klin-stats
    /tmp/klin-stats < std/io.kln

It reports byte count, newline count and words separated by ASCII whitespace.
Input is limited to 16 MiB. Empty input and embedded zero bytes are supported;
errors go to stderr with exit status 1. The entire tool and library are local.

make test checks the arena, binary strings, formatting limits, actual files,
short reads/writes, EINTR, errno preservation, OOM, growth and the CLI in both
debug and release modes.
