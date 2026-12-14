# Tagovane unije i switch — lokalna upotreba

Faza 8 dodaje vrednosti sa imenovanim varijantama i proveru iscrpnosti `switch`
grana. Svaka varijanta ima anonimni struct payload ili `void`.

## Deklaracija i upotreba

```text
union Shape {
    Square: { side: i32 }
    Rect: { width: i32, height: i32 }
    Point: void
}

fn area(shape: Shape) -> i32 {
    switch shape {
        Square square => return square.side * square.side
        Rect rectangle => return rectangle.width * rectangle.height
        Point => return 0
    }
}

fn main() -> i32 {
    return area(Shape.Rect{width: 4, height: 2})
}
```

Rezultat je 8. Konstruktor navodi varijantu: `Shape.Rect{...}` ili
`Shape.Point{}`. Polja payload-a koriste ista pravila inicijalizacije kao
struct: imenovana polja, tačni tipovi, bez duplih ili izostavljenih polja.
Prazan `{}` dozvoljen je kada se payload može bezbedno inicijalizovati nulama.
Različite imenovane unije ostaju različiti tipovi i kada imaju ista polja.

Unije se kopiraju po vrednosti i mogu biti elementi nizova/slice-ova, polja,
argumenti i rezultati funkcija. Rekurzija preko pokazivača ili slice-a radi;
rekurzivna struktura koja bi samu sebe sadržala po vrednosti se odbija.

## Iscrpnost i else

Ako se iz funkcije izostavi grana `Point`, greška je:

```text
unhandled cases: Point
```

Ako nedostaje više varijanti, ispisuju se sve, redosledom iz deklaracije.
Provera važi i kada je konkretna vrednost napravljena poznatim konstruktorom:
switch se proverava prema celom tipu. Dodavanje varijante zato pronalazi
postojeća mesta koja je nisu obradila.

| Slučaj | Dijagnostika |
|---|---|
| Izostavljene varijante bez else | `unhandled cases: ...` |
| Ponovljena grana iste varijante | `duplicate case` |
| Ime koje ne pripada uniji | `no such variant` |
| Else uz sve već navedene varijante | `unreachable else` |
| Više else grana | `duplicate else` |
| Izraz koji nema tip unije | `switch requires a union` |

`else => ...` obrađuje preostale varijante i dozvoljen je samo kada one postoje.
Njegov položaj u tekstu ne preuzima prednost nad eksplicitno navedenom granom.
Preostale varijante, a time i kasnije dodate varijante, idu u else; koristi ga
kada takav podrazumevani postupak ima smisla.

## Payload i kontrola toka

`Rect rectangle` uvodi lokalnu kopiju payload-a sa poljima `width` i `height`.
Drugim poljima te unije ne može se pristupiti kroz taj binding. Ime i lokalne
promenljive prestaju da važe na kraju grane; različite grane mogu ponoviti isto
ime. Postojeća zabrana shadowing-a ostaje. `void` varijanta nema vrednost za
binding. Varijanta sa payload-om može da se obradi i bez vezivanja, npr.
`Rect => return 1`.

Izraz posle `switch` izvršava se jednom i njegova vrednost se snima. Promena
binding-a ne menja izvorni payload. Pokazivačka polja i dalje pokazuju na iste
objekte, pa izmene tih objekata ostaju vidljive.

Posle `=>` dozvoljena je jedna naredba ili blok `{ ... }`. Izvršava se tačno
jedna grana, bez fallthrough-a. `break` i `continue` odnose se na okolnu petlju;
switch-u ne treba break za završavanje grane. Switch garantuje povratnu
vrednost samo ako svaka njegova grana garantuje `return`.

## Pokretanje primera

Iz foldera `klin/`:

```sh
make
./klinc examples/shapes.kln -o /tmp/klin-shapes.s
as /tmp/klin-shapes.s -o /tmp/klin-shapes.o
ld /tmp/klin-shapes.o -o /tmp/klin-shapes
/tmp/klin-shapes
echo $?
```

[shapes.kln](../examples/shapes.kln) prolazi kroz niz kvadrata, pravougaonika
i tačaka. Izlazni kod je 17. Primer radi i uz `-release`; provera iscrpnosti
je obavezna u oba režima. Float geometrija čeka podršku za float/SSE tipove.

## Raspored memorije i C

Tag je redni broj varijante od nule, na početku vrednosti. Koristi se `u8`
za do 256 varijanti, zatim `u16` za do 65536, pa `u32`. Iza njega se poravnava
prostor dovoljan za najveći payload. Poravnanje unije uzima u obzir i tag i
sve payload-e; završni padding zaokružuje njenu veličinu.

Na primer, za `union Value { Empty: void, Number: { value: i64 } }` C tip je:

```c
#include <stdint.h>

struct Value {
    uint8_t tag;      /* Empty = 0, Number = 1 */
    union {
        struct { int64_t value; } number;
    } payload;
};
```

Na podržanoj Linux x86-64 platformi veličina je 16, a payload počinje na
offset-u 8. To je struct sa tagom i C union-om, različit od samog C union-a.
Za postojeći C API potreban je tačan odgovarajući potpis ili C omotač.
Svaki C poziv mora dati payload koji odgovara tagu i poštovati pointer/lifetime
ugovore. Tag van opsega zaustavlja switch signalom SIGILL u oba režima,
čak i uz else. To ne proverava ispravnost pokazivačkih polja.

Konstruktori nuliraju neaktivni prostor i padding. C pozivalac može ponovo
sastaviti vraćena polja bez očuvanja padding bajtova; oni nisu deo C vrednosti.
Nulta inicijalizacija unije bira prvu varijantu i dozvoljena je samo kada ta
varijanta nema payload ili se njen payload može inicijalizovati nulama.

`make test` obuhvata jezičke testove i nezavisne C/ABI provere. Novi skup
proverava i ugnježdene unije, male i velike povratne vrednosti, iscrpnost 260
grana, obe širine tagova i neispravne tagove u debug/release režimu.
Opšti `?T` je dodat u [fazi 9](optionals.md), a tipizirane greške u
[fazi 10](typed-errors.md), a [defer](defer.md) u fazi 11.
