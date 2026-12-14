# Klin i C — lokalna upotreba

Klin podržava `extern "c" fn`, `extern struct` i `export fn` za celobrojne,
float, bool i pokazivačke tipove, uključujući strukture i nizove od tih tipova.
Kompajler i dalje proizvodi assembly; C toolchain završava povezivanje.

## Program koji koristi libc

Iz foldera `klin/`:

```sh
make
./klinc examples/hello_c.kln -o /tmp/klin-hello.s
cc /tmp/klin-hello.s -o /tmp/klin-hello
/tmp/klin-hello
```

Ispis je `Klin`, sa novim redom, a izlazni kod je 0. Primer poziva stvarne
`puts` i `strlen` iz libc. Bafer je `[5]u8` sa eksplicitnim završnim nul-bajtom.
Faza 7 dodaje `str` i string literale bez tog terminatora; pogledaj
[slice/string uputstvo](slices-str.md) i `examples/strings_c.kln` za ispis po dužini.

Programi sa C funkcijskim deklaracijama povezuju se komandom `cc`, koja dodaje
libc, startup i odgovarajući dynamic linker. Pure Klin primeri i dalje rade
preko `as` i `ld`. Dodatne C biblioteke dodaju se standardnim linker argumentima.

## Klin biblioteka koju poziva C

```sh
./klinc --lib examples/c_export.kln -o /tmp/klin-library.s
cc examples/c_caller.c /tmp/klin-library.s -o /tmp/klin-caller
/tmp/klin-caller
```

Izlazni kod je 0. C poziva izvezenu `klin_sum_abs`, a ona poziva libc `abs`.
`--lib` ne emituje `_start` ili startup `main`, pa biblioteci nije potreban
Klin main. Samo funkcije označene sa `export` postaju javni simboli.

Primer deklaracija:

```text
extern "c" fn strlen(text: *u8) -> u64

extern struct timespec {
    tv_sec: i64
    tv_nsec: i64
}

export fn twice(value: i64) -> i64 {
    return value * 2
}
```

Potpis mora odgovarati C biblioteci: kompajler ne čita C headere. Na ciljnoj
Linux x86-64 platformi `size_t` se vezuje kao `u64`. `f32` i `f64` koriste SSE
registre, uključujući strukture sa mešanim float/integer poljima. C varargs
nisu deo v1 jezika. Detalji su u [float uputstvu](floats.md).

## Alokacija i opcioni pokazivači

```text
extern "c" fn malloc(size: u64) -> ?*void
extern "c" fn free(pointer: ?*void)

fn main() -> i32 {
    memory := malloc(8)
    if raw := memory {
        value := *i64(raw)
        value.* = 7i64
        result := i32(value.*)
        free(memory)
        return result
    }
    return 1
}
```

Rezultat `malloc` ne može da se dereferencira pre provere. `raw` postoji samo
u uspešnoj grani i ima tip `*void`; eksplicitni cast daje `*i64`. Memorija se
inicijalizuje pre čitanja. `free` prima originalni opcioni pokazivač; prihvata
i `nothing`. Potpun primer [heap_c.kln](../examples/heap_c.kln) proverava
64-bitnu vrednost i vraća kod 7 kada uspe.

Opcione vrednosti moraju biti upotrebljene. `_ = function()` je eksplicitno
odbacivanje rezultata. Ne uvodi automatsko oslobađanje memorije.
`pointer orelse fallback` i `pointer.!` podržani su za opcione pokazivače;
opšti `?T` je sada podržan i opisan u [uputstvu](optionals.md). Cast iz opcionog u nenulti pokazivač
zahteva prethodno razmotavanje. Cast-ovi sirovih pokazivača ne proveravaju
veličinu objekta, poravnanje, inicijalizaciju ili lifetime.

## Provere i granice

`make test` pokreće jezičke testove, arena testove, nezavisne scalar/aggregate
ABI provere i testove stvarnih C simbola. Proveravaju se pozivi u oba smera,
širine i signedness, argumenti na stack-u, velike povratne vrednosti, NULL,
malloc uspeh/neuspeh, `free(nothing)` i tačan stdout ispis.

Podržana platforma je Linux x86-64 sa SysV AMD64 ABI-jem. Moduli i SSE
klasifikacija su podržani. Dostupna je [standardna biblioteka](stdlib.md). Varargs i
function pointeri nisu deo v1 specifikacije. Slice/str deskriptori prolaze kao C struct sa
pokazivačem i u64 dužinom, uz zasebne ABI provere. Povezivanje ostaje lokalno.
Faza 8 dodaje [tagovane unije](tagged-unions.md): za C je potreban odgovarajući
struct sa tagom i union payload-om, uz zasebne provere poziva u oba smera.
